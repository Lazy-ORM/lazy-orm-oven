#pragma once

// SQL module public API. Requires C++20 because the public result type is
// lazy-variant's LazyOrm::Result.

#include <oven/Dbms.h>
#include <oven/Error.h>
#include <oven/Features.h>
#include <oven/OvenContext.h>

#include "DbVariant.h"
#include "Result.h"

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#if OVEN_HAS_COROUTINES
#include <coroutine>
#endif

namespace oven {

/// The public result type of Oven's SQL module.
using Result = LazyOrm::Result;

namespace sql {

class Transaction;

/// A native SQL statement with positional parameters. Placeholders follow
/// the destination DBMS: `$1, $2, ...` for PostgreSQL, `?` otherwise.
struct Statement
{
    std::string sql;
    std::vector<LazyOrm::DbVariant> parameters;
};

using ResultCallback = std::function<void(LazyOrm::Result)>;
using ErrorCallback = std::function<void(const Error &)>;
using TransactionCallback = std::function<void(Transaction)>;

#if OVEN_HAS_COROUTINES
class StatementAwaiter;
#endif

/// For a Result in QueryFailed state produced by Oven, the ErrorCode encoded
/// in its errorMessage() ("[Timeout] ...", "[DatabaseError] ...").
/// std::nullopt for successful results or messages without a code.
std::optional<ErrorCode> failureCode(const LazyOrm::Result &result);

/// Handle to a named relational database of an Oven runtime. Cheap to copy;
/// resolved against the active configuration on every call, so it follows
/// runtime configuration replacement.
///
/// Error model (same for every SQL entry point):
///  - Failures detected before the operation is accepted (invalid context,
///    shutdown, unknown database, unavailable driver, invalid parameters)
///    throw oven::Error synchronously; the callback is never called.
///  - Once a call returns normally, the callback is invoked exactly once,
///    on an upstream I/O thread, with a Result whose queryState() is
///    QuerySuccess or QueryFailed (errorMessage() is "[<ErrorCode>] ..."; see
///    failureCode()). Rows, affectedRows() and insertId() describe success.
///
/// Result values: SQL NULL is std::monostate; every other value is the
/// exact text (or, for blobs/bytea, the exact bytes) delivered by the
/// driver, stored as std::string. Use DbVariant's conversion functions
/// (toLongLong(), toULongLong(), toLongDouble(), toBool(), toBlob()) for
/// typed access; no lossy conversion happens inside Oven.
class Database
{
  public:
    Database(OvenContext context, std::string name);

    const std::string &name() const noexcept
    {
        return mName;
    }
    const OvenContext &context() const noexcept
    {
        return mContext;
    }

    /// DBMS of the named database in the active configuration.
    Dbms dbms() const;

    void execute(Statement statement, ResultCallback callback) const;

    /// Blocking variant. Must not be called from an Oven callback
    /// (Error(CallFromCallback)).
    LazyOrm::Result executeSync(Statement statement) const;

#if OVEN_HAS_COROUTINES
    /// `Result r = co_await db.executeCoro({...});`
    StatementAwaiter executeCoro(Statement statement) const;
#endif

    /// Starts a transaction on one pooled connection. `onReady` receives the
    /// transaction handle, `onError` a failure to start one. The transaction
    /// counts as one accepted operation until it commits or rolls back, so
    /// shutdown waits for it.
    void beginTransaction(TransactionCallback onReady, ErrorCallback onError) const;

  private:
    OvenContext mContext;
    std::string mName;
};

#if OVEN_HAS_COROUTINES
class [[nodiscard]] StatementAwaiter
{
  public:
    StatementAwaiter(Database database, Statement statement)
        : mDatabase(std::move(database)), mStatement(std::move(statement))
    {
    }

    bool await_ready() const noexcept
    {
        return false;
    }

    void await_suspend(std::coroutine_handle<> handle)
    {
        // Must not touch *this after execute() returns: the coroutine may
        // already be resumed on another thread.
        mDatabase.execute(std::move(mStatement),
                          [this, handle](LazyOrm::Result result) {
                              mResult = std::move(result);
                              handle.resume();
                          });
    }

    LazyOrm::Result await_resume()
    {
        return std::move(mResult);
    }

  private:
    Database mDatabase;
    Statement mStatement;
    LazyOrm::Result mResult;
};

inline StatementAwaiter Database::executeCoro(Statement statement) const
{
    return StatementAwaiter(*this, std::move(statement));
}
#endif

}  // namespace sql
}  // namespace oven
