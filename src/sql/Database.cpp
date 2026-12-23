#include <oven/sql/Database.h>
#include <oven/sql/Transaction.h>

#include "core/CallbackScope.h"
#include "core/Operation.h"
#include "core/RuntimeState.h"
#include "sql/DatabaseManager.h"
#include "sql/ExecutionEngine.h"
#include "sql/SqlDatabase.h"
#include "sql/TransactionState.h"

#include <drogon/orm/DbClient.h>

#include <future>

namespace oven {
namespace sql {

std::optional<ErrorCode> failureCode(const LazyOrm::Result &result)
{
    if (result.queryState() != LazyOrm::QueryFailed)
        return std::nullopt;
    const std::string message = result.errorMessage();
    if (message.size() < 3 || message.front() != '[')
        return std::nullopt;
    const auto close = message.find(']');
    if (close == std::string::npos)
        return std::nullopt;
    const std::string name = message.substr(1, close - 1);
    for (int i = 0; i <= static_cast<int>(ErrorCode::Internal); ++i)
    {
        const auto code = static_cast<ErrorCode>(i);
        if (name == toString(code))
            return code;
    }
    return std::nullopt;
}

Database::Database(OvenContext context, std::string name)
    : mContext(std::move(context)), mName(std::move(name))
{
}

Dbms Database::dbms() const
{
    auto runtime = oven::detail::ContextAccess::runtime(mContext);
    return detail::DatabaseManager::lookup(*runtime->topology(), mName)->dbms();
}

void Database::execute(Statement statement, ResultCallback callback) const
{
    auto lease = oven::detail::ContextAccess::admit(mContext);
    auto database = detail::DatabaseManager::lookup(*lease.runtime()->topology(), mName);
    detail::ExecutionEngine::validate(statement, database->dbms());

    auto &client = database->client();
    const Dbms dbms = database->dbms();
    auto operation = std::make_shared<detail::SqlOperation>(
        std::move(lease), std::move(database), nullptr, std::move(callback));
    detail::ExecutionEngine::execute(client, dbms, std::move(statement), std::move(operation));
}

LazyOrm::Result Database::executeSync(Statement statement) const
{
    oven::detail::rejectInsideCallback("oven::sql::Database::executeSync");
    auto promise = std::make_shared<std::promise<LazyOrm::Result>>();
    auto future = promise->get_future();
    execute(std::move(statement),
            [promise](LazyOrm::Result result) { promise->set_value(std::move(result)); });
    return future.get();
}

namespace {

/// Delivers the outcome of beginTransaction() exactly once.
class TransactionStart
{
  public:
    TransactionStart(oven::detail::ExecutionLease lease,
                     std::shared_ptr<detail::SqlDatabase> database,
                     std::string name,
                     TransactionCallback onReady,
                     ErrorCallback onError)
        : mCore(std::move(lease), database),
          mDatabase(std::move(database)),
          mName(std::move(name)),
          mOnReady(std::move(onReady)),
          mOnError(std::move(onError))
    {
    }

    ~TransactionStart()
    {
        fail(Error(ErrorCode::OperationAborted, "the transaction request was dropped"));
    }

    void ready(const std::shared_ptr<drogon::orm::Transaction> &upstream,
               std::shared_ptr<oven::detail::RuntimeState> runtime) noexcept
    {
        if (!upstream)
        {
            fail(Error(ErrorCode::Timeout, "no connection became available for the transaction"));
            return;
        }
        std::shared_ptr<detail::TransactionState> state;
        try
        {
            state = std::make_shared<detail::TransactionState>();
            state->upstream = upstream;
            state->database = mDatabase;
            state->runtime = runtime;
            state->name = mName;
            // Our own lease is still held, so a nested one is always valid.
            state->completion = std::make_shared<detail::TransactionCompletion>(
                oven::detail::ExecutionLease::nested(runtime), mDatabase);
            upstream->setCommitCallback(
                [completion = state->completion](bool committed) { completion->finish(committed); });
        }
        catch (...)
        {
            fail(Error(ErrorCode::Internal, "could not set up the transaction"));
            return;
        }
        mCore.complete([this, &state] {
            auto onReady = std::move(mOnReady);
            mOnError = nullptr;
            if (onReady)
                onReady(detail::TransactionFactory::make(std::move(state)));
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
    std::shared_ptr<detail::SqlDatabase> mDatabase;
    std::string mName;
    TransactionCallback mOnReady;
    ErrorCallback mOnError;
};

}  // namespace

void Database::beginTransaction(TransactionCallback onReady, ErrorCallback onError) const
{
    auto runtime = oven::detail::ContextAccess::runtime(mContext);
    auto lease = oven::detail::ExecutionLease::acquire(runtime);
    auto database = detail::DatabaseManager::lookup(*runtime->topology(), mName);
    auto &client = database->client();
    auto start = std::make_shared<TransactionStart>(
        std::move(lease), std::move(database), mName, std::move(onReady), std::move(onError));
    std::weak_ptr<oven::detail::RuntimeState> weakRuntime = runtime;
    try
    {
        client.newTransactionAsync(
            [start, weakRuntime](const std::shared_ptr<drogon::orm::Transaction> &upstream) {
                // The start operation's lease keeps the runtime alive.
                start->ready(upstream, weakRuntime.lock());
            });
    }
    catch (const std::exception &e)
    {
        start->fail(Error(ErrorCode::DatabaseError, e.what()));
    }
}

}  // namespace sql
}  // namespace oven
