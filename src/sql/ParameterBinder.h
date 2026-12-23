#pragma once

#include <oven/Dbms.h>

#include "DbVariant.h"

#include <vector>

namespace drogon {
namespace orm {
namespace internal {
class SqlBinder;
}
}  // namespace orm
}  // namespace drogon

namespace oven {
namespace sql {
namespace detail {

/// Throws Error(InvalidQuery) if a parameter has no SQL binding (e.g. an
/// unexpanded DbVariant list) or cannot reach `dbms` unaltered (a string with
/// NUL bytes on SQLite/PostgreSQL). Call before creating an upstream binder:
/// the upstream binder executes its statement when destroyed.
void checkBindable(const std::vector<LazyOrm::DbVariant> &parameters, Dbms dbms);

/// Binds one value without loss:
///  - NULL (monostate) -> SQL NULL; strings and blobs byte-exact, an empty
///    blob staying an empty blob;
///  - integers keep 64-bit range: native int64/uint64 for MariaDB, int64
///    for SQLite (uint64 above INT64_MAX as decimal text, SQLite has no
///    unsigned 64-bit storage);
///  - PostgreSQL numbers and booleans are sent as text and typed by the
///    server from the statement context (upstream binary binding would send
///    fixed-width values that conflict with narrower column types);
///  - long double is sent as full-precision decimal text everywhere.
void bindParameter(drogon::orm::internal::SqlBinder &binder,
                   const LazyOrm::DbVariant &value,
                   Dbms dbms);

}  // namespace detail
}  // namespace sql
}  // namespace oven
