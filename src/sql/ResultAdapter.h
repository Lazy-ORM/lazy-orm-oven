#pragma once

#include <oven/Dbms.h>
#include <oven/Error.h>

#include "Result.h"

#include <exception>
#include <string>

namespace drogon {
namespace orm {
class Result;
}
}  // namespace drogon

namespace oven {
namespace sql {
namespace detail {

/// Converts an upstream result into the public lazy-variant Result.
///
/// The upstream result is a view into driver memory that is only valid
/// during the callback; the converted Result owns all data (one copy per
/// field) and can be moved to any thread.
///
///  - Column names are shared by all rows (one shared_ptr<vector<string>>).
///  - SQL NULL becomes std::monostate, distinct from the empty string and the
///    empty blob.
///  - Typing is per driver, from column metadata only: MariaDB from
///    Field::sqlType()/nativeTypeName(); PostgreSQL only distinguishes bytea
///    (upstream exposes no other column type); SQLite nothing. The mapping and its limits are documented on
///    oven::sql::Database.
///  - A value that does not parse as its column's type is kept as the text
///    the driver delivered.
///  - queryState: QuerySuccess for every successful statement (see the .cpp
///    for why NoResultQuery is not used); affectedRows() and insertId() are
///    copied. Upstream SQLite reports no column names for empty results.
LazyOrm::Result toLazyResult(const drogon::orm::Result &result, Dbms dbms);

/// A Result in QueryFailed state whose errorMessage() is
/// "[<ErrorCode>] <message>" (see oven::sql::failureCode).
LazyOrm::Result failedResult(ErrorCode code, const std::string &message);

/// Maps an upstream exception to a failed Result.
LazyOrm::Result failedResult(const std::exception_ptr &error);

}  // namespace detail
}  // namespace sql
}  // namespace oven
