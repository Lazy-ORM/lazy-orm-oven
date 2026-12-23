#pragma once

// SQL module public API. Requires C++20 because the public result type is
// lazy-variant's LazyOrm::Result.

#include <oven/Dbms.h>
#include <oven/Error.h>
#include <oven/Features.h>
#include <oven/OvenContext.h>
#include <oven/sql/ResultAwait.h>

#include "DbVariant.h"
#include "Result.h"

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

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
/// Result values: SQL NULL is std::monostate. Other values are typed from the
/// column metadata of the driver, never from their text:
///
///  | stored as    | MariaDB                        | PostgreSQL      | SQLite |
///  |--------------|--------------------------------|-----------------|--------|
///  | bool         | BIT(1)                         | -               | -      |
///  | signed int   | TINYINT..BIGINT (also BOOLEAN) | -               | -      |
///  | unsigned int | ... UNSIGNED                   | -               | -      |
///  | float        | FLOAT                          | -               | -      |
///  | double       | DOUBLE                         | -               | -      |
///  | blob         | BINARY/BLOB, BIT(n), GEOMETRY  | bytea           | -      |
///  | string       | everything else                | everything else | all    |
///
/// DECIMAL/NUMERIC, dates, times and JSON are strings holding the exact server
/// text. Use DbVariant's toLongLong(), toBool(), toBlob(), ... for access that
/// works with any of these representations. DbVariant::toString() formats
/// float/double with six decimals; use toLongDouble() for the full value.
///
/// Driver limitations (upstream Drogon):
///  - MariaDB reports no character set, so a text column with a binary
///    collation (e.g. utf8mb4_bin, and therefore MariaDB's JSON type) is
///    delivered as a blob with the same bytes. BOOLEAN is TINYINT(1) and
///    cannot be told apart from it.
///  - PostgreSQL exposes no column type except, indirectly, bytea. Numbers
///    are exact server text (toLongLong() etc. work). A boolean is "t" or
///    "f": compare the text, because toBool() is true for any non-empty
///    string, "f" included.
///  - SQLite reports no column types: every value is a string. REAL values
///    are already cut to six decimals by the driver (1e-10 reads "0.000000");
///    select CAST(x AS TEXT) or printf('%.17g', x) when that matters.
///
/// Parameters: strings containing NUL bytes are rejected (InvalidQuery) for
/// SQLite and PostgreSQL, which would cut them; bind binary data as blobs.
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
class [[nodiscard]] StatementAwaiter : public oven::detail::ResultAwaiterBase
{
  public:
    StatementAwaiter(Database database, Statement statement)
        : mDatabase(std::move(database)), mStatement(std::move(statement))
    {
    }

    StatementAwaiter &&cancelWith(AwaitCancellation cancellation) &&
    {
        setCancellation(std::move(cancellation));
        return std::move(*this);
    }

    bool await_suspend(std::coroutine_handle<> handle)
    {
        return suspendOn(handle, [this](const std::shared_ptr<State> &state) {
            mDatabase.execute(std::move(mStatement), [state](LazyOrm::Result result) {
                state->complete(std::move(result));
            });
        });
    }

  private:
    Database mDatabase;
    Statement mStatement;
};

inline StatementAwaiter Database::executeCoro(Statement statement) const
{
    return StatementAwaiter(*this, std::move(statement));
}
#endif

}  // namespace sql
}  // namespace oven
