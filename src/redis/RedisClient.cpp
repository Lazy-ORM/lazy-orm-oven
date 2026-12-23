#include <oven/redis/RedisClient.h>

#include "core/CallbackScope.h"
#include "core/Operation.h"
#include "core/RuntimeState.h"
#include "redis/RedisInstance.h"
#include "redis/RedisManager.h"

#include <drogon/nosql/RedisClient.h>
#include <drogon/nosql/RedisException.h>
#include <drogon/nosql/RedisResult.h>
#include <drogon/nosql/RedisSubscriber.h>

#include <future>
#include <mutex>

namespace oven {
namespace redis {

namespace detail {

/// One accepted Redis operation; exactly one of the callbacks runs.
class RedisOperation
{
  public:
    RedisOperation(oven::detail::ExecutionLease lease,
                   std::shared_ptr<void> keepAlive,
                   ReplyCallback onReply,
                   ErrorCallback onError) noexcept
        : mCore(std::move(lease), std::move(keepAlive)),
          mOnReply(std::move(onReply)),
          mOnError(std::move(onError))
    {
    }

    ~RedisOperation()
    {
        fail(Error(ErrorCode::OperationAborted,
                   "the Redis command was dropped without a reply"));
    }

    void succeed(Reply reply) noexcept
    {
        mCore.complete([this, &reply] {
            auto onReply = std::move(mOnReply);
            mOnError = nullptr;
            if (onReply)
                onReply(std::move(reply));
        });
    }

    void fail(const Error &error) noexcept
    {
        mCore.complete([this, &error] {
            auto onError = std::move(mOnError);
            mOnReply = nullptr;
            if (onError)
                onError(error);
        });
    }

    /// Upstream callbacks bound to this operation.
    static std::function<void(const drogon::nosql::RedisResult &)> resultHandler(
        std::shared_ptr<RedisOperation> operation)
    {
        return [operation](const drogon::nosql::RedisResult &result) {
            Reply reply;
            try
            {
                reply = toReply(result);
            }
            catch (const drogon::nosql::RedisException &e)
            {
                operation->fail(toError(e));
                return;
            }
            catch (const std::exception &e)
            {
                operation->fail(Error(ErrorCode::Internal, e.what()));
                return;
            }
            operation->succeed(std::move(reply));
        };
    }

    static std::function<void(const drogon::nosql::RedisException &)> errorHandler(
        std::shared_ptr<RedisOperation> operation)
    {
        return [operation](const drogon::nosql::RedisException &e) { operation->fail(toError(e)); };
    }

  private:
    oven::detail::OperationCore mCore;
    ReplyCallback mOnReply;
    ErrorCallback mOnError;
};

/// Shared state of an oven::redis::Transaction. Holds one execution lease
/// from creation until EXEC completes (or the last handle is dropped).
class TransactionState
{
  public:
    TransactionState(std::shared_ptr<drogon::nosql::RedisTransaction> upstream,
                     std::shared_ptr<RedisInstance> instance,
                     oven::detail::ExecutionLease lease) noexcept
        : upstream(std::move(upstream)), instance(std::move(instance)), mLease(std::move(lease))
    {
    }

    std::shared_ptr<oven::detail::RuntimeState> runtime() const
    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (!mLease)
            throw Error(ErrorCode::InvalidContext, "the Redis transaction has already been executed");
        return mRuntimeKeepAlive;
    }

    void finish() noexcept
    {
        oven::detail::ExecutionLease lease;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            lease = std::move(mLease);
            mRuntimeKeepAlive.reset();
        }
    }

    void bindRuntime(std::shared_ptr<oven::detail::RuntimeState> runtime) noexcept
    {
        mRuntimeKeepAlive = std::move(runtime);
    }

    std::shared_ptr<drogon::nosql::RedisTransaction> upstream;
    std::shared_ptr<RedisInstance> instance;

  private:
    mutable std::mutex mMutex;
    oven::detail::ExecutionLease mLease;
    std::shared_ptr<oven::detail::RuntimeState> mRuntimeKeepAlive;
};

struct TransactionFactory
{
    static Transaction make(std::shared_ptr<TransactionState> state)
    {
        return Transaction(std::move(state));
    }
};

namespace {

/// Delivers the outcome of beginTransaction() exactly once.
class TransactionStart
{
  public:
    TransactionStart(oven::detail::ExecutionLease lease,
                     std::shared_ptr<RedisInstance> instance,
                     std::function<void(Transaction)> onReady,
                     ErrorCallback onError) noexcept
        : mCore(std::move(lease), instance),
          mInstance(std::move(instance)),
          mOnReady(std::move(onReady)),
          mOnError(std::move(onError))
    {
    }

    ~TransactionStart()
    {
        fail(Error(ErrorCode::OperationAborted, "the Redis transaction request was dropped"));
    }

    void ready(const std::shared_ptr<drogon::nosql::RedisTransaction> &upstream,
               std::shared_ptr<oven::detail::RuntimeState> runtime) noexcept
    {
        if (!upstream || !runtime)
        {
            fail(Error(ErrorCode::ConnectionError, "could not open a Redis transaction"));
            return;
        }
        std::shared_ptr<TransactionState> state;
        try
        {
            state = std::make_shared<TransactionState>(upstream, mInstance,
                                                       oven::detail::ExecutionLease::nested(runtime));
            state->bindRuntime(std::move(runtime));
        }
        catch (...)
        {
            fail(Error(ErrorCode::Internal, "could not set up the Redis transaction"));
            return;
        }
        mCore.complete([this, &state] {
            auto onReady = std::move(mOnReady);
            mOnError = nullptr;
            if (onReady)
                onReady(TransactionFactory::make(std::move(state)));
        });
    }

    void fail(const Error &error) noexcept
    {
        mCore.complete([this, &error] {
            auto onError = std::move(mOnError);
            mOnReady = nullptr;
            if (onError)
                onError(error);
        });
    }

  private:
    oven::detail::OperationCore mCore;
    std::shared_ptr<RedisInstance> mInstance;
    std::function<void(Transaction)> mOnReady;
    ErrorCallback mOnError;
};

void sendGuarded(drogon::nosql::RedisClient &target,
                 const Command &command,
                 const std::shared_ptr<RedisOperation> &operation) noexcept
{
    try
    {
        send(target, command, RedisOperation::resultHandler(operation),
             RedisOperation::errorHandler(operation));
    }
    catch (const drogon::nosql::RedisException &e)
    {
        operation->fail(toError(e));
    }
    catch (const std::exception &e)
    {
        operation->fail(Error(ErrorCode::RedisError, e.what()));
    }
}

}  // namespace
}  // namespace detail

Client::Client(OvenContext context, std::string name)
    : mContext(std::move(context)), mName(std::move(name))
{
}

void Client::execute(Command command, ReplyCallback onReply, ErrorCallback onError) const
{
    detail::validateCommand(command);
    auto lease = oven::detail::ContextAccess::admit(mContext);
    auto instance = detail::RedisManager::lookup(*lease.runtime()->topology(), mName);
    auto &client = instance->client();
    auto operation = std::make_shared<detail::RedisOperation>(
        std::move(lease), std::move(instance), std::move(onReply), std::move(onError));
    detail::sendGuarded(client, command, operation);
}

Reply Client::executeSync(Command command) const
{
    oven::detail::rejectInsideCallback("oven::redis::Client::executeSync");
    auto promise = std::make_shared<std::promise<Reply>>();
    auto future = promise->get_future();
    execute(
        std::move(command), [promise](Reply reply) { promise->set_value(std::move(reply)); },
        [promise](const Error &error) { promise->set_exception(std::make_exception_ptr(error)); });
    return future.get();
}

void Client::beginTransaction(std::function<void(Transaction)> onReady, ErrorCallback onError) const
{
    auto runtime = oven::detail::ContextAccess::runtime(mContext);
    auto lease = oven::detail::ExecutionLease::acquire(runtime);
    auto instance = detail::RedisManager::lookup(*runtime->topology(), mName);
    auto &client = instance->client();
    auto start = std::make_shared<detail::TransactionStart>(std::move(lease), std::move(instance),
                                                            std::move(onReady), std::move(onError));
    std::weak_ptr<oven::detail::RuntimeState> weakRuntime = runtime;
    try
    {
        client.newTransactionAsync(
            [start, weakRuntime](const std::shared_ptr<drogon::nosql::RedisTransaction> &upstream) {
                start->ready(upstream, weakRuntime.lock());
            });
    }
    catch (const std::exception &e)
    {
        start->fail(Error(ErrorCode::RedisError, e.what()));
    }
}

Subscriber Client::subscriber() const
{
    auto runtime = oven::detail::ContextAccess::runtime(mContext);
    // Holding a lease keeps teardown from running while we register.
    auto lease = oven::detail::ExecutionLease::acquire(runtime);
    auto instance = detail::RedisManager::lookup(*runtime->topology(), mName);
    auto upstream = instance->client().newSubscriber();
    auto state = std::make_shared<detail::SubscriberState>(std::move(upstream), std::move(instance),
                                                           runtime);
    runtime->registerSubscriber(state);
    return Subscriber(std::move(state));
}

// --- Transaction ------------------------------------------------------------------

void Transaction::queue(Command command, ReplyCallback onQueued, ErrorCallback onError) const
{
    if (!mState)
        throw Error(ErrorCode::InvalidContext, "empty Redis transaction handle");
    detail::validateCommand(command);
    auto operation = std::make_shared<detail::RedisOperation>(
        oven::detail::ExecutionLease::nested(mState->runtime()), mState, std::move(onQueued),
        std::move(onError));
    detail::sendGuarded(*mState->upstream, command, operation);
}

void Transaction::execute(ReplyCallback onReply, ErrorCallback onError) const
{
    if (!mState)
        throw Error(ErrorCode::InvalidContext, "empty Redis transaction handle");
    auto state = mState;
    auto operation = std::make_shared<detail::RedisOperation>(
        oven::detail::ExecutionLease::nested(state->runtime()), state, std::move(onReply),
        std::move(onError));
    try
    {
        state->upstream->execute(
            [operation, state](const drogon::nosql::RedisResult &result) {
                state->finish();
                detail::RedisOperation::resultHandler(operation)(result);
            },
            [operation, state](const drogon::nosql::RedisException &e) {
                state->finish();
                operation->fail(detail::toError(e));
            });
    }
    catch (const std::exception &e)
    {
        state->finish();
        operation->fail(Error(ErrorCode::RedisError, e.what()));
    }
}

// --- Subscriber -------------------------------------------------------------------

void Subscriber::subscribe(const std::string &channel, MessageCallback callback) const
{
    if (!mState)
        throw Error(ErrorCode::InvalidContext, "empty Redis subscriber handle");
    mState->subscribe(channel, std::move(callback), false);
}

void Subscriber::psubscribe(const std::string &pattern, MessageCallback callback) const
{
    if (!mState)
        throw Error(ErrorCode::InvalidContext, "empty Redis subscriber handle");
    mState->subscribe(pattern, std::move(callback), true);
}

void Subscriber::unsubscribe(const std::string &channel) const
{
    if (!mState)
        throw Error(ErrorCode::InvalidContext, "empty Redis subscriber handle");
    mState->unsubscribe(channel, false);
}

void Subscriber::punsubscribe(const std::string &pattern) const
{
    if (!mState)
        throw Error(ErrorCode::InvalidContext, "empty Redis subscriber handle");
    mState->unsubscribe(pattern, true);
}

void Subscriber::close() const
{
    if (mState)
        mState->close();
}

}  // namespace redis
}  // namespace oven
