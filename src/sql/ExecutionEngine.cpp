#include "sql/ExecutionEngine.h"

#include "sql/ParameterBinder.h"
#include "sql/ResultAdapter.h"

#include <drogon/orm/DbClient.h>

#include <trantor/utils/Logger.h>

namespace oven {
namespace detail {

void OperationCore::reportCallbackException(const char *what) noexcept
{
    LOG_ERROR << "lazy-orm-oven: exception escaped a completion callback: " << what;
}

}  // namespace detail

namespace sql {
namespace detail {

SqlOperation::SqlOperation(oven::detail::ExecutionLease lease,
                           std::shared_ptr<void> keepAlive,
                           std::shared_ptr<oven::detail::ExecutionSlot> slot,
                           ResultCallback callback) noexcept
    : mCore(std::move(lease), std::move(keepAlive), std::move(slot)), mCallback(std::move(callback))
{
}

SqlOperation::~SqlOperation()
{
    if (!mCore.done())
        complete(failedResult(ErrorCode::OperationAborted,
                              "the operation was dropped by the database layer without a result"));
}

void SqlOperation::complete(LazyOrm::Result result) noexcept
{
    mCore.complete([this, &result] {
        auto callback = std::move(mCallback);
        if (callback)
            callback(std::move(result));
    });
}

void ExecutionEngine::validate(const Statement &statement, Dbms dbms)
{
    if (statement.sql.empty())
        throw Error(ErrorCode::InvalidQuery,
                    "the statement is empty (LazyOrm produces empty SQL for invalid query compositions)");
    checkBindable(statement.parameters, dbms);
}

void ExecutionEngine::execute(drogon::orm::DbClient &target,
                              Dbms dbms,
                              Statement statement,
                              std::shared_ptr<SqlOperation> operation) noexcept
{
    try
    {
        // Parameters were validated by validate(), so binding below can only
        // fail on allocation failure. Callbacks are attached first: the
        // upstream binder executes on destruction even after such a failure
        // and must still report to `operation` (first completion wins).
        auto binder = target << std::move(statement.sql);
        binder >> [operation, dbms](const drogon::orm::Result &result) {
            LazyOrm::Result converted;
            try
            {
                converted = toLazyResult(result, dbms);
            }
            catch (...)
            {
                operation->complete(failedResult(std::current_exception()));
                return;
            }
            operation->complete(std::move(converted));
        };
        binder >> [operation](const std::exception_ptr &error) {
            operation->complete(failedResult(error));
        };
        for (const auto &parameter : statement.parameters)
            bindParameter(binder, parameter, dbms);
        binder.exec();
    }
    catch (...)
    {
        operation->complete(failedResult(std::current_exception()));
    }
}

}  // namespace detail
}  // namespace sql
}  // namespace oven
