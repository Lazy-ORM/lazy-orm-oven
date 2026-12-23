#pragma once

#include <oven/DatabaseRouter.h>
#include <oven/sql/Database.h>

#include <memory>
#include <optional>

namespace LazyOrm {
class AbstractLazy;
class JoinAbstract;
}  // namespace LazyOrm

namespace oven {
namespace detail {
struct Topology;
}
namespace sql {
namespace detail {
class SqlDatabase;
}
}  // namespace sql

namespace lazy {
namespace detail {

/// Everything needed to execute a LazyOrm query object.
struct PreparedQuery
{
    Route route;
    std::shared_ptr<sql::detail::SqlDatabase> database;
    sql::Statement statement;
};

/// The DBMS a LazyOrm query object is bound to by its dynamic type:
/// MariadbLazy/PostgreLazy/SqliteLazy/JoinMariadb are explicit, the generic
/// LazyOrm::LazyOrm is not (std::nullopt). Unknown subclasses throw
/// Error(InvalidQuery).
std::optional<Dbms> explicitDbms(const LazyOrm::AbstractLazy &query);

/// Inspects the query, routes it with the topology's DatabaseRouter, picks
/// the database instance and asks LazyOrm itself for the parameterized SQL
/// of the destination dialect. If the router maps the logical table to a
/// different physical name, SQL is generated from a copy of the query whose
/// table name is the physical one; the caller's object is never modified
/// and Oven never generates or parses SQL itself.
PreparedQuery prepare(const LazyOrm::AbstractLazy &query, const oven::detail::Topology &topology);

/// Same for join queries (all joined tables must route to one database).
PreparedQuery prepare(const LazyOrm::JoinAbstract &query, const oven::detail::Topology &topology);

}  // namespace detail
}  // namespace lazy
}  // namespace oven
