#pragma once

// Direct LazyOrm integration. lazy-orm-cpp embeds one QueryBinding in every
// query object; LazyOrm's public run() forwards to it. The LazyOrm query
// classes are only forward-declared here, so this header does not pull the
// query builder into Oven's public interface (and vice versa).

#include <oven/Error.h>
#include <oven/Features.h>
#include <oven/OvenContext.h>
#include <oven/sql/ResultAwait.h>

#include "Result.h"

#include <functional>
#include <memory>
#include <utility>

namespace LazyOrm {
class AbstractLazy;
class JoinAbstract;
}  // namespace LazyOrm

namespace oven {

namespace detail {
struct ExecutionSlot;
}

using QueryCallback = std::function<void(LazyOrm::Result)>;

#if OVEN_HAS_COROUTINES
template <class Query>
class QueryAwaiter;
#endif

/// Per-query-object execution binding: the OvenContext the query runs on and
/// the "is this object executing" slot.
///
/// Copy semantics (match query-object copies):
///  - copy construction: same context, new idle slot;
///  - copy assignment:   adopts the context, keeps its own slot, so assigning
///    to a running query never makes it look idle.
///
/// Submission contract (QueryBinding::submit / LazyOrm run()):
///  - throws oven::Error synchronously when the query cannot be accepted:
///    InvalidContext, ShuttingDown, QueryAlreadyRunning, UnknownTable,
///    DbmsMismatch, CrossDatabaseQuery, InvalidQuery, ...; the callback is
///    not called;
///  - otherwise the callback runs exactly once with the Result (database
///    errors are reported as Result::queryState() == QueryFailed).
///  - SQL and parameters are captured during submit(); the query object may
///    be modified or destroyed while it executes.
///  - The object becomes runnable again just before its callback is invoked,
///    so the callback (or the resumed coroutine) may run it again.
class QueryBinding
{
  public:
    QueryBinding();
    explicit QueryBinding(OvenContext context);
    QueryBinding(const QueryBinding &other);
    QueryBinding &operator=(const QueryBinding &other);
    ~QueryBinding();

    void setContext(OvenContext context);
    const OvenContext &context() const noexcept
    {
        return mContext;
    }

    /// True while an operation submitted through this binding is executing.
    bool running() const noexcept;

    void submit(const LazyOrm::AbstractLazy &query, QueryCallback callback) const;
    void submit(const LazyOrm::JoinAbstract &query, QueryCallback callback) const;

#if OVEN_HAS_COROUTINES
    template <class Query>
    QueryAwaiter<Query> awaitable(const Query &query) const
    {
        return QueryAwaiter<Query>(*this, query);
    }
#endif

  private:
    OvenContext mContext;
    std::shared_ptr<detail::ExecutionSlot> mSlot;
};

#if OVEN_HAS_COROUTINES
/// `LazyOrm::Result r = co_await query.run();`
/// Submission errors are rethrown at the co_await expression; database errors
/// arrive in the Result. See <oven/Await.h> for the coroutine ownership and
/// cancellation contract.
///
/// The awaiter refers to the query object until it has submitted it, so await
/// it directly; do not keep it beyond the query object's lifetime.
template <class Query>
class [[nodiscard]] QueryAwaiter : public detail::ResultAwaiterBase
{
  public:
    QueryAwaiter(const QueryBinding &binding, const Query &query)
        : mBinding(binding), mQuery(query)
    {
    }

    QueryAwaiter &&cancelWith(AwaitCancellation cancellation) &&
    {
        setCancellation(std::move(cancellation));
        return std::move(*this);
    }

    bool await_suspend(std::coroutine_handle<> handle)
    {
        return suspendOn(handle, [this](const std::shared_ptr<State> &state) {
            mBinding.submit(mQuery, [state](LazyOrm::Result result) {
                state->complete(std::move(result));
            });
        });
    }

  private:
    const QueryBinding &mBinding;
    const Query &mQuery;
};
#endif

}  // namespace oven
