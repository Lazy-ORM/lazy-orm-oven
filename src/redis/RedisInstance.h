#pragma once

#include <oven/Config.h>
#include <oven/redis/RedisClient.h>

#include <memory>
#include <mutex>

namespace drogon {
namespace nosql {
class RedisClient;
class RedisSubscriber;
class RedisResult;
class RedisException;
}  // namespace nosql
}  // namespace drogon

namespace oven {
namespace detail {
class Graveyard;
class RuntimeState;
}  // namespace detail

namespace redis {
namespace detail {

/// One named Redis instance: Oven's adapter around exactly one upstream
/// drogon::nosql::RedisClient (connections, reconnection, timeouts and its
/// event loops all stay upstream).
class RedisInstance
{
  public:
    static std::shared_ptr<RedisInstance> create(const RedisConfig &config,
                                                 std::shared_ptr<oven::detail::Graveyard> graveyard);
    ~RedisInstance();

    RedisInstance(const RedisInstance &) = delete;
    RedisInstance &operator=(const RedisInstance &) = delete;

    const RedisConfig &config() const noexcept
    {
        return mConfig;
    }
    drogon::nosql::RedisClient &client() const noexcept
    {
        return *mClient;
    }
    bool sameConnection(const RedisConfig &other) const noexcept;
    void close() noexcept;

  private:
    RedisInstance(RedisConfig config,
                  std::shared_ptr<drogon::nosql::RedisClient> client,
                  std::shared_ptr<oven::detail::Graveyard> graveyard);

    RedisConfig mConfig;
    std::shared_ptr<drogon::nosql::RedisClient> mClient;
    std::shared_ptr<oven::detail::Graveyard> mGraveyard;
};

/// Converts an upstream reply (valid only inside its callback) into an
/// owning oven::redis::Reply.
Reply toReply(const drogon::nosql::RedisResult &result);

/// Maps an upstream Redis exception to oven::Error.
Error toError(const drogon::nosql::RedisException &error);

/// Sends `command` (argv, binary-safe) through any upstream client or
/// upstream transaction. Throws Error(InvalidQuery) for an empty or
/// oversized command before anything is sent.
void validateCommand(const Command &command);
void send(drogon::nosql::RedisClient &target,
          const Command &command,
          std::function<void(const drogon::nosql::RedisResult &)> onResult,
          std::function<void(const drogon::nosql::RedisException &)> onError);

/// Shared state of an oven::redis::Subscriber.
class SubscriberState
{
  public:
    SubscriberState(std::shared_ptr<drogon::nosql::RedisSubscriber> upstream,
                    std::shared_ptr<RedisInstance> instance,
                    std::weak_ptr<oven::detail::RuntimeState> runtime);
    ~SubscriberState();

    void subscribe(const std::string &channel, MessageCallback callback, bool pattern);
    void unsubscribe(const std::string &channel, bool pattern);

    /// Stops delivery and releases the upstream subscriber. Idempotent.
    void close() noexcept;

  private:
    std::shared_ptr<drogon::nosql::RedisSubscriber> upstream();

    std::mutex mMutex;
    std::shared_ptr<drogon::nosql::RedisSubscriber> mUpstream;
    std::shared_ptr<RedisInstance> mInstance;
    std::weak_ptr<oven::detail::RuntimeState> mRuntime;
};

}  // namespace detail
}  // namespace redis
}  // namespace oven
