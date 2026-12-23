#include <oven/lazy/QueryBinding.h>

#include "core/Operation.h"
#include "core/RuntimeState.h"
#include "lazy/LazyQueryInspector.h"
#include "sql/ExecutionEngine.h"
#include "sql/SqlDatabase.h"

namespace oven {

namespace {

template <class Query>
void submitQuery(const OvenContext &context,
                 const std::shared_ptr<detail::ExecutionSlot> &slot,
                 const Query &query,
                 QueryCallback callback)
{
    // 1. The context must reference a live runtime.
    auto runtime = detail::ContextAccess::runtime(context);

    // 2. One execution per query object at a time.
    if (!slot->tryAcquire())
        throw Error(ErrorCode::QueryAlreadyRunning,
                    "this query object is already executing; wait for its result or run a copy");
    detail::SlotGuard slotGuard(slot);

    // 3. Admission (fails once shutdown started).
    auto lease = detail::ExecutionLease::acquire(runtime);

    // 4. Inspection, routing, database selection, SQL generation by LazyOrm.
    auto prepared = lazy::detail::prepare(query, *runtime->topology());
    sql::detail::ExecutionEngine::validate(prepared.statement, prepared.route.dbms);

    // 5. Hand over to the engine; from here on the callback owns the outcome.
    auto &client = prepared.database->client();
    const Dbms dbms = prepared.route.dbms;
    auto operation = std::make_shared<sql::detail::SqlOperation>(
        std::move(lease), std::move(prepared.database), slotGuard.handOver(), std::move(callback));
    sql::detail::ExecutionEngine::execute(client, dbms, std::move(prepared.statement),
                                          std::move(operation));
}

}  // namespace

QueryBinding::QueryBinding() : mSlot(std::make_shared<detail::ExecutionSlot>())
{
}

QueryBinding::QueryBinding(OvenContext context)
    : mContext(std::move(context)), mSlot(std::make_shared<detail::ExecutionSlot>())
{
}

QueryBinding::QueryBinding(const QueryBinding &other)
    : mContext(other.mContext), mSlot(std::make_shared<detail::ExecutionSlot>())
{
}

QueryBinding &QueryBinding::operator=(const QueryBinding &other)
{
    mContext = other.mContext;  // keep our own slot
    return *this;
}

QueryBinding::~QueryBinding() = default;

void QueryBinding::setContext(OvenContext context)
{
    mContext = std::move(context);
}

bool QueryBinding::running() const noexcept
{
    return mSlot && mSlot->busy.load(std::memory_order_acquire);
}

void QueryBinding::submit(const LazyOrm::AbstractLazy &query, QueryCallback callback) const
{
    submitQuery(mContext, mSlot, query, std::move(callback));
}

void QueryBinding::submit(const LazyOrm::JoinAbstract &query, QueryCallback callback) const
{
    submitQuery(mContext, mSlot, query, std::move(callback));
}

}  // namespace oven
