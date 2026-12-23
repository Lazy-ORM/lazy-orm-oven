#include <oven/sql/Transaction.h>

#include "core/RuntimeState.h"
#include "sql/ExecutionEngine.h"
#include "sql/SqlDatabase.h"
#include "sql/TransactionState.h"

#if OVEN_HAS_LAZYORM
#include "lazy/LazyQueryInspector.h"
#endif

#include <drogon/orm/DbClient.h>

namespace oven {
namespace sql {

namespace detail {

TransactionCompletion::TransactionCompletion(oven::detail::ExecutionLease lease,
                                             std::shared_ptr<SqlDatabase> database) noexcept
    : mCore(std::move(lease), std::move(database))
{
}

TransactionCompletion::~TransactionCompletion()
{
    // Rollback path (or a commit that never ran): not committed.
    finish(false);
}

void TransactionCompletion::setCallback(std::function<void(bool)> callback)
{
    std::lock_guard<std::mutex> lock(mMutex);
    mCallback = std::move(callback);
}

void TransactionCompletion::finish(bool committed) noexcept
{
    mCore.complete([this, committed] {
        std::function<void(bool)> callback;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            callback = std::move(mCallback);
        }
        if (callback)
            callback(committed);
    });
}

namespace {

std::shared_ptr<TransactionState> requireState(const std::shared_ptr<TransactionState> &state)
{
    if (!state || !state->upstream)
        throw Error(ErrorCode::InvalidContext, "the transaction handle is empty or already committed");
    return state;
}

void run(const std::shared_ptr<TransactionState> &state, Statement statement, ResultCallback callback)
{
    auto runtime = state->runtime.lock();
    if (!runtime)
        throw Error(ErrorCode::InvalidContext, "the Oven runtime of this transaction is gone");
    ExecutionEngine::validate(statement, state->database->dbms());
    // The transaction holds an admitted lease, so statements are allowed
    // even while the runtime drains (they are how the transaction finishes).
    auto operation = std::make_shared<SqlOperation>(
        oven::detail::ExecutionLease::nested(std::move(runtime)), state, nullptr, std::move(callback));
    ExecutionEngine::execute(*state->upstream, state->database->dbms(), std::move(statement),
                             std::move(operation));
}

}  // namespace
}  // namespace detail

const std::string &Transaction::database() const
{
    return detail::requireState(mState)->name;
}

void Transaction::execute(Statement statement, ResultCallback callback) const
{
    detail::run(detail::requireState(mState), std::move(statement), std::move(callback));
}

void Transaction::execute(const LazyOrm::AbstractLazy &query, ResultCallback callback) const
{
    auto state = detail::requireState(mState);
#if OVEN_HAS_LAZYORM
    auto runtime = state->runtime.lock();
    if (!runtime)
        throw Error(ErrorCode::InvalidContext, "the Oven runtime of this transaction is gone");
    auto prepared = lazy::detail::prepare(query, *runtime->topology());
    if (prepared.route.database != state->name)
        throw Error(ErrorCode::CrossDatabaseQuery,
                    "the query routes to database '" + prepared.route.database +
                        "' but the transaction runs on '" + state->name + "'");
    detail::run(state, std::move(prepared.statement), std::move(callback));
#else
    (void)query;
    (void)callback;
    throw Error(ErrorCode::DriverUnavailable, "this build has no LazyOrm integration");
#endif
}

void Transaction::commit(std::function<void(bool)> onFinished)
{
    auto state = detail::requireState(mState);
    if (onFinished)
        state->completion->setCallback(std::move(onFinished));
    // Upstream commits once the last reference to its transaction is gone
    // (after all queued statements). Release ours.
    mState.reset();
}

void Transaction::rollback() const
{
    detail::requireState(mState)->upstream->rollback();
}

}  // namespace sql
}  // namespace oven
