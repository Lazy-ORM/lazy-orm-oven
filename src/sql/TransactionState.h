#pragma once

#include <oven/sql/Transaction.h>

#include "core/Operation.h"

#include <functional>
#include <memory>
#include <mutex>
#include <string>

namespace drogon {
namespace orm {
class Transaction;
}
}  // namespace drogon

namespace oven {
namespace sql {
namespace detail {

class SqlDatabase;
class TransactionState;

/// Completion of a whole transaction: reports commit/rollback exactly once
/// and holds the transaction's execution lease until then. The upstream
/// transaction calls back only on the COMMIT path and may keep its callback
/// closures alive indefinitely, so the lease is released explicitly when the
/// callback fires and, for the rollback path, when this object is destroyed
/// together with the upstream transaction.
class TransactionCompletion
{
  public:
    TransactionCompletion(oven::detail::ExecutionLease lease,
                          std::shared_ptr<SqlDatabase> database) noexcept;
    ~TransactionCompletion();

    void setCallback(std::function<void(bool)> callback);
    void finish(bool committed) noexcept;

  private:
    oven::detail::OperationCore mCore;
    std::mutex mMutex;
    std::function<void(bool)> mCallback;
};

struct TransactionFactory
{
    static Transaction make(std::shared_ptr<TransactionState> state)
    {
        return Transaction(std::move(state));
    }
};

class TransactionState
{
  public:
    std::shared_ptr<drogon::orm::Transaction> upstream;
    std::shared_ptr<SqlDatabase> database;
    std::weak_ptr<oven::detail::RuntimeState> runtime;
    std::shared_ptr<TransactionCompletion> completion;
    std::string name;
};

}  // namespace detail
}  // namespace sql
}  // namespace oven
