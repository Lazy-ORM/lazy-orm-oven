#pragma once

#include <oven/sql/Database.h>

#include <functional>
#include <memory>

namespace LazyOrm {
class AbstractLazy;
}

namespace oven {
namespace sql {

namespace detail {
class TransactionState;
struct TransactionFactory;
}

/// Handle to an open SQL transaction (foundation-level API).
///
/// Semantics follow the upstream Drogon transaction: statements run in
/// submission order on one connection; the transaction COMMITs when the last
/// handle is released (commit() or destruction) and every submitted
/// statement has finished; rollback() aborts it. A failing statement rolls
/// the transaction back.
///
/// Copies share the same transaction.
class Transaction
{
  public:
    Transaction() = default;

    bool valid() const noexcept
    {
        return static_cast<bool>(mState);
    }

    const std::string &database() const;

    void execute(Statement statement, ResultCallback callback) const;

    /// Executes a LazyOrm query inside the transaction. The query is routed
    /// like Query::run(); it must resolve to this transaction's database
    /// (else Error(CrossDatabaseQuery)). Requires OVEN_HAS_LAZYORM.
    void execute(const LazyOrm::AbstractLazy &query, ResultCallback callback) const;

    /// Releases this handle and requests COMMIT once all handles are gone.
    /// `onFinished(true)` after a successful commit, `false` otherwise.
    void commit(std::function<void(bool committed)> onFinished = {});

    /// Rolls the transaction back immediately.
    void rollback() const;

  private:
    friend class Database;
    friend struct detail::TransactionFactory;
    explicit Transaction(std::shared_ptr<detail::TransactionState> state)
        : mState(std::move(state))
    {
    }

    std::shared_ptr<detail::TransactionState> mState;
};

}  // namespace sql
}  // namespace oven
