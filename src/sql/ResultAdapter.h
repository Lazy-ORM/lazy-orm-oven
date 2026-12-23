#pragma once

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
///  - SQL NULL becomes std::monostate, distinct from the empty string.
///  - Every non-NULL value is the exact byte string delivered by the driver
///    (PostgreSQL bytea is decoded to raw bytes by the upstream field
///    accessor; MariaDB/SQLite blobs are raw already). The upstream public
///    API exposes no column type metadata, so values are not re-typed:
///    64-bit integers and decimals keep every digit; typed access goes
///    through DbVariant's toLongLong()/toULongLong()/toLongDouble()/toBlob().
///  - queryState: QuerySuccess for every successful statement (see the .cpp
///    for why NoResultQuery is not used); affectedRows() and insertId() are
///    copied. Upstream SQLite reports no column names for empty results.
LazyOrm::Result toLazyResult(const drogon::orm::Result &result);

/// A Result in QueryFailed state whose errorMessage() is
/// "[<ErrorCode>] <message>" (see oven::sql::failureCode).
LazyOrm::Result failedResult(ErrorCode code, const std::string &message);

/// Maps an upstream exception to a failed Result.
LazyOrm::Result failedResult(const std::exception_ptr &error);

}  // namespace detail
}  // namespace sql
}  // namespace oven
