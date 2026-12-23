#pragma once

// Redis module public API (C++17-compatible; coroutine helpers need C++20).
// Independent of LazyOrm and of the SQL module.

#include <oven/Error.h>
#include <oven/Features.h>
#include <oven/OvenContext.h>
#include <oven/redis/Reply.h>

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <oven/Await.h>

namespace oven {
namespace redis {

/// A Redis command as an argument vector, e.g. {"SET", "key", "value"}.
/// Arguments are binary-safe (no format-string interpretation).
using Command = std::vector<std::string>;

using ReplyCallback = std::function<void(Reply)>;
using ErrorCallback = std::function<void(const Error &)>;
using MessageCallback =
    std::function<void(const std::string &channel, const std::string &message)>;

/// Largest supported argument count of a single command.
constexpr std::size_t kMaxCommandArguments = 64;

class Transaction;
class Subscriber;

namespace detail {
class TransactionState;
class SubscriberState;
struct TransactionFactory;
}  // namespace detail

#if OVEN_HAS_COROUTINES
class CommandAwaiter;
#endif

/// Handle to a named Redis instance of an Oven runtime. Cheap to copy;
/// resolved against the active configuration on each call.
///
/// Error model: failures before acceptance (invalid context, shutdown,
/// unknown instance, empty/oversized command) throw oven::Error. Once a call
/// returns normally exactly one of the two callbacks runs, on an upstream
/// I/O thread. Redis error replies, timeouts and broken connections go to
/// the error callback (codes RedisError, Timeout, ConnectionError).
class Client
{
  public:
    Client(OvenContext context, std::string name);

    const std::string &name() const noexcept
    {
        return mName;
    }

    void execute(Command command, ReplyCallback onReply, ErrorCallback onError) const;

    /// Blocking variant; throws oven::Error on failure. Must not be called
    /// from an Oven callback (Error(CallFromCallback)).
    Reply executeSync(Command command) const;

#if OVEN_HAS_COROUTINES
    /// `Reply r = co_await client.executeCoro({"GET", "k"});` — throws on error.
    CommandAwaiter executeCoro(Command command) const;
#endif

    /// Opens a MULTI/EXEC transaction on a dedicated connection.
    void beginTransaction(std::function<void(Transaction)> onReady,
                          ErrorCallback onError) const;

    /// Creates a Pub/Sub subscriber on a dedicated connection. Subscribers
    /// are closed automatically by Oven::shutdown().
    Subscriber subscriber() const;

  private:
    OvenContext mContext;
    std::string mName;
};

/// MULTI/EXEC transaction. Commands are queued; execute() runs EXEC and
/// delivers the array of replies. Holds one accepted operation until
/// executed or destroyed, so shutdown waits for it. Copies share state.
class Transaction
{
  public:
    Transaction() = default;

    bool valid() const noexcept
    {
        return static_cast<bool>(mState);
    }

    /// Queues a command; `onQueued` receives the QUEUED status reply.
    void queue(Command command, ReplyCallback onQueued, ErrorCallback onError) const;

    /// Runs EXEC; `onReply` receives the array of command replies.
    void execute(ReplyCallback onReply, ErrorCallback onError) const;

  private:
    friend class Client;
    friend struct detail::TransactionFactory;
    explicit Transaction(std::shared_ptr<detail::TransactionState> state)
        : mState(std::move(state))
    {
    }

    std::shared_ptr<detail::TransactionState> mState;
};

/// Pub/Sub subscriber. Message callbacks run on an upstream I/O thread and
/// are not delivered once the Oven started shutting down. Copies share the
/// subscription; it ends with close(), when the last copy is destroyed, or
/// at Oven shutdown.
class Subscriber
{
  public:
    Subscriber() = default;

    bool valid() const noexcept
    {
        return static_cast<bool>(mState);
    }

    void subscribe(const std::string &channel, MessageCallback callback) const;
    /// Pattern subscription; the callback's `channel` is the matching channel.
    void psubscribe(const std::string &pattern, MessageCallback callback) const;
    void unsubscribe(const std::string &channel) const;
    void punsubscribe(const std::string &pattern) const;
    void close() const;

  private:
    friend class Client;
    explicit Subscriber(std::shared_ptr<detail::SubscriberState> state)
        : mState(std::move(state))
    {
    }

    std::shared_ptr<detail::SubscriberState> mState;
};

#if OVEN_HAS_COROUTINES
namespace detail {
struct CancelledReply
{
    void operator()(Reply &, std::exception_ptr &error) const
    {
        error = std::make_exception_ptr(Error(
            ErrorCode::OperationAborted, "the co_await was cancelled; the command itself keeps running"));
    }
};
}  // namespace detail

/// Errors are thrown at the co_await expression. See <oven/Await.h> for the
/// coroutine ownership and cancellation contract.
class [[nodiscard]] CommandAwaiter : public oven::detail::AwaiterBase<Reply, detail::CancelledReply>
{
  public:
    CommandAwaiter(Client client, Command command)
        : mClient(std::move(client)), mCommand(std::move(command))
    {
    }

    CommandAwaiter &&cancelWith(AwaitCancellation cancellation) &&
    {
        setCancellation(std::move(cancellation));
        return std::move(*this);
    }

    bool await_suspend(std::coroutine_handle<> handle)
    {
        return suspendOn(handle, [this](const std::shared_ptr<State> &state) {
            mClient.execute(
                std::move(mCommand),
                [state](Reply reply) { state->complete(std::move(reply)); },
                [state](const Error &error) { state->completeError(std::make_exception_ptr(error)); });
        });
    }

  private:
    Client mClient;
    Command mCommand;
};

inline CommandAwaiter Client::executeCoro(Command command) const
{
    return CommandAwaiter(*this, std::move(command));
}
#endif

}  // namespace redis
}  // namespace oven
