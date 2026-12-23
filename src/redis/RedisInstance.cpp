#include "redis/RedisInstance.h"

#include "core/CallbackScope.h"
#include "core/Graveyard.h"
#include "core/RuntimeState.h"

#include <drogon/nosql/RedisClient.h>
#include <drogon/nosql/RedisException.h>
#include <drogon/nosql/RedisResult.h>
#include <drogon/nosql/RedisSubscriber.h>
#include <trantor/net/InetAddress.h>
#include <trantor/utils/Logger.h>

#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>

#include <array>
#include <cstring>
#include <utility>

namespace oven {
namespace redis {
namespace detail {

namespace {

/// Resolves `host` to an IP literal. Upstream expects an InetAddress.
trantor::InetAddress resolve(const std::string &host, std::uint16_t port)
{
    in_addr v4{};
    if (inet_pton(AF_INET, host.c_str(), &v4) == 1)
        return trantor::InetAddress(host, port, false);
    in6_addr v6{};
    if (inet_pton(AF_INET6, host.c_str(), &v6) == 1)
        return trantor::InetAddress(host, port, true);

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo *found = nullptr;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &found) != 0 || !found)
        throw Error(ErrorCode::InvalidConfiguration, "cannot resolve Redis host '" + host + "'");
    char text[INET6_ADDRSTRLEN] = {};
    const bool ipv6 = found->ai_family == AF_INET6;
    const void *address = ipv6 ? static_cast<const void *>(
                                     &reinterpret_cast<sockaddr_in6 *>(found->ai_addr)->sin6_addr)
                               : static_cast<const void *>(
                                     &reinterpret_cast<sockaddr_in *>(found->ai_addr)->sin_addr);
    inet_ntop(found->ai_family, address, text, sizeof text);
    freeaddrinfo(found);
    return trantor::InetAddress(text, port, ipv6);
}

// --- binary-safe argv dispatch over the upstream printf-style API ----------
//
// Upstream only offers execCommandAsync(cb, ecb, format, ...). Each argument
// is passed as "%b" (pointer, length), so no argument is ever interpreted as
// a format string. C varargs need a compile-time count, so one dispatcher
// per argument count is generated.

using ResultCallback = drogon::nosql::RedisResultCallback;
using ExceptionCallback = drogon::nosql::RedisExceptionCallback;

template <std::size_t J>
auto argument(const Command &command)
{
    if constexpr (J % 2 == 0)
        return static_cast<const char *>(command[J / 2].data());
    else
        return static_cast<std::size_t>(command[J / 2].size());
}

template <std::size_t... J>
void dispatch(drogon::nosql::RedisClient &target,
              ResultCallback &&onResult,
              ExceptionCallback &&onError,
              const std::string &format,
              const Command &command,
              std::index_sequence<J...>)
{
    target.execCommandAsync(std::move(onResult), std::move(onError), format,
                            argument<J>(command)...);
}

template <std::size_t N>
void dispatchN(drogon::nosql::RedisClient &target,
               ResultCallback &&onResult,
               ExceptionCallback &&onError,
               const std::string &format,
               const Command &command)
{
    dispatch(target, std::move(onResult), std::move(onError), format, command,
             std::make_index_sequence<2 * N>{});
}

using Dispatcher = void (*)(drogon::nosql::RedisClient &,
                            ResultCallback &&,
                            ExceptionCallback &&,
                            const std::string &,
                            const Command &);

template <std::size_t... N>
constexpr std::array<Dispatcher, sizeof...(N)> makeDispatchers(std::index_sequence<N...>)
{
    return {&dispatchN<N>...};
}

constexpr auto kDispatchers = makeDispatchers(std::make_index_sequence<kMaxCommandArguments + 1>{});

}  // namespace

std::shared_ptr<RedisInstance> RedisInstance::create(const RedisConfig &config,
                                                     std::shared_ptr<oven::detail::Graveyard> graveyard)
{
    auto address = resolve(config.host, config.port);
    auto client = drogon::nosql::RedisClient::newRedisClient(
        address, config.connections, config.password, config.database, config.username);
    if (!client)
        throw Error(ErrorCode::InvalidConfiguration,
                    "redis '" + config.name + "': the upstream client could not be created");
    if (config.commandTimeoutSeconds > 0.0)
        client->setTimeout(config.commandTimeoutSeconds);
    return std::shared_ptr<RedisInstance>(
        new RedisInstance(config, std::move(client), std::move(graveyard)));
}

RedisInstance::RedisInstance(RedisConfig config,
                             std::shared_ptr<drogon::nosql::RedisClient> client,
                             std::shared_ptr<oven::detail::Graveyard> graveyard)
    : mConfig(std::move(config)), mClient(std::move(client)), mGraveyard(std::move(graveyard))
{
}

RedisInstance::~RedisInstance()
{
    if (mGraveyard)
        mGraveyard->retire(std::move(mClient));
}

bool RedisInstance::sameConnection(const RedisConfig &other) const noexcept
{
    const auto &a = mConfig;
    const auto &b = other;
    return a.host == b.host && a.port == b.port && a.username == b.username &&
           a.password == b.password && a.database == b.database &&
           a.connections == b.connections && a.commandTimeoutSeconds == b.commandTimeoutSeconds;
}

void RedisInstance::close() noexcept
{
    if (mClient)
        mClient->closeAll();
}

Reply toReply(const drogon::nosql::RedisResult &result)
{
    using drogon::nosql::RedisResultType;
    switch (result.type())
    {
        case RedisResultType::kInteger: return Reply::integer(result.asInteger());
        case RedisResultType::kString: return Reply::string(result.asString());
        case RedisResultType::kStatus: return Reply::status(result.asString());
        case RedisResultType::kError: return Reply::error(result.asString());
        case RedisResultType::kNil: return Reply::nil();
        case RedisResultType::kArray:
        {
            std::vector<Reply> elements;
            for (const auto &element : result.asArray())
                elements.push_back(toReply(element));
            return Reply::array(std::move(elements));
        }
    }
    return Reply::nil();
}

Error toError(const drogon::nosql::RedisException &error)
{
    using drogon::nosql::RedisErrorCode;
    switch (error.code())
    {
        case RedisErrorCode::kTimeout: return Error(ErrorCode::Timeout, error.what());
        case RedisErrorCode::kConnectionBroken:
        case RedisErrorCode::kNoConnectionAvailable:
            return Error(ErrorCode::ConnectionError, error.what());
        default: return Error(ErrorCode::RedisError, error.what());
    }
}

void validateCommand(const Command &command)
{
    if (command.empty())
        throw Error(ErrorCode::InvalidQuery, "a Redis command needs at least one argument");
    if (command.size() > kMaxCommandArguments)
        throw Error(ErrorCode::InvalidQuery,
                    "a Redis command may have at most " + std::to_string(kMaxCommandArguments) +
                        " arguments");
}

void send(drogon::nosql::RedisClient &target,
          const Command &command,
          std::function<void(const drogon::nosql::RedisResult &)> onResult,
          std::function<void(const drogon::nosql::RedisException &)> onError)
{
    std::string format;
    format.reserve(command.size() * 3);
    for (std::size_t i = 0; i < command.size(); ++i)
        format += i == 0 ? "%b" : " %b";
    kDispatchers[command.size()](target, std::move(onResult), std::move(onError), format, command);
}

// --- Subscriber -----------------------------------------------------------------

SubscriberState::SubscriberState(std::shared_ptr<drogon::nosql::RedisSubscriber> upstream,
                                 std::shared_ptr<RedisInstance> instance,
                                 std::weak_ptr<oven::detail::RuntimeState> runtime)
    : mUpstream(std::move(upstream)), mInstance(std::move(instance)), mRuntime(std::move(runtime))
{
}

SubscriberState::~SubscriberState()
{
    close();
}

std::shared_ptr<drogon::nosql::RedisSubscriber> SubscriberState::upstream()
{
    std::lock_guard<std::mutex> lock(mMutex);
    if (!mUpstream)
        throw Error(ErrorCode::InvalidContext, "the Redis subscriber is closed");
    return mUpstream;
}

void SubscriberState::subscribe(const std::string &channel, MessageCallback callback, bool pattern)
{
    auto subscriber = upstream();
    auto shared = std::make_shared<MessageCallback>(std::move(callback));
    drogon::nosql::RedisMessageCallback deliver =
        [runtimeWeak = mRuntime, shared](const std::string &channelName, const std::string &message) {
            // Each message is a short accepted operation: it is dropped once
            // shutdown started, and shutdown waits for a running delivery.
            auto runtime = runtimeWeak.lock();
            if (!runtime || !runtime->gate().tryEnter())
                return;
            {
                oven::detail::CallbackScope scope(runtime.get());
                try
                {
                    (*shared)(channelName, message);
                }
                catch (const std::exception &e)
                {
                    LOG_ERROR << "lazy-orm-oven: exception escaped a Redis message callback: "
                              << e.what();
                }
                catch (...)
                {
                    LOG_ERROR << "lazy-orm-oven: exception escaped a Redis message callback";
                }
            }
            runtime->gate().leave();
        };
    if (pattern)
        subscriber->psubscribe(channel, std::move(deliver));
    else
        subscriber->subscribe(channel, std::move(deliver));
}

void SubscriberState::unsubscribe(const std::string &channel, bool pattern)
{
    auto subscriber = upstream();
    if (pattern)
        subscriber->punsubscribe(channel);
    else
        subscriber->unsubscribe(channel);
}

void SubscriberState::close() noexcept
{
    std::shared_ptr<drogon::nosql::RedisSubscriber> subscriber;
    std::shared_ptr<RedisInstance> instance;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        subscriber.swap(mUpstream);
        instance.swap(mInstance);
    }
    // Upstream disconnects asynchronously on its own loop; the instance is
    // released afterwards (graveyard if this is an event-loop thread).
    subscriber.reset();
    instance.reset();
}

}  // namespace detail
}  // namespace redis
}  // namespace oven
