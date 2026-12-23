#pragma once

#include <oven/Dbms.h>
#include <oven/sql/Database.h>

#include "core/Operation.h"

#include <memory>

namespace drogon {
namespace orm {
class DbClient;
}
}  // namespace drogon

namespace oven {
namespace sql {
namespace detail {

/// One accepted SQL operation delivering a LazyOrm::Result exactly once.
/// If the upstream layer drops the operation without calling back (e.g. a
/// client destroyed with queued commands), the destructor delivers
/// OperationAborted so the caller is never left waiting.
class SqlOperation
{
  public:
    SqlOperation(oven::detail::ExecutionLease lease,
                 std::shared_ptr<void> keepAlive,
                 std::shared_ptr<oven::detail::ExecutionSlot> slot,
                 ResultCallback callback) noexcept;
    ~SqlOperation();

    void complete(LazyOrm::Result result) noexcept;

  private:
    oven::detail::OperationCore mCore;
    ResultCallback mCallback;
};

/// Runs prepared statements on an upstream client. Stateless: the upstream
/// DbClient already provides pooling, I/O loops, queuing and timeouts, so
/// Oven adds no executor, worker pool or scheduler on top.
class ExecutionEngine
{
  public:
    /// Synchronous pre-flight checks. Throws Error(InvalidQuery). Must be
    /// called before an operation is created.
    static void validate(const Statement &statement, Dbms dbms);

    /// Submits `statement` to `target` (a DbClient or an upstream
    /// transaction). Never throws: every failure after this point is
    /// delivered through `operation`.
    static void execute(drogon::orm::DbClient &target,
                        Dbms dbms,
                        Statement statement,
                        std::shared_ptr<SqlOperation> operation) noexcept;
};

}  // namespace detail
}  // namespace sql
}  // namespace oven
