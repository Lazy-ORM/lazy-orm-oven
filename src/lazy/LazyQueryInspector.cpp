#include "lazy/LazyQueryInspector.h"

#include <oven/Error.h>

#include "core/RuntimeState.h"
#include "sql/DatabaseManager.h"

// lazy-orm-cpp query model (private dependency of Oven).
#include "JoinMariadb.h"
#include "JoinPostgre.h"
#include "JoinSqlite.h"
#include "LazyOrm.h"
#include "MariadbLazy.h"
#include "PostgreLazy.h"
#include "SqliteLazy.h"

#include <string>
#include <typeinfo>
#include <utility>
#include <vector>

namespace oven {
namespace lazy {
namespace detail {

namespace {

::LazyOrm::LazyOrm::DBMS_TYPE toLazyDbms(Dbms dbms)
{
    switch (dbms)
    {
        case Dbms::MariaDB: return ::LazyOrm::LazyOrm::MariaDB;
        case Dbms::PostgreSQL: return ::LazyOrm::LazyOrm::Postgres;
        case Dbms::SQLite: return ::LazyOrm::LazyOrm::Sqlite3;
    }
    throw Error(ErrorCode::Internal, "unknown DBMS");
}

/// Builds parameterized SQL for a DBMS-specific query type, renaming the
/// table on a copy when the router maps it to another physical name.
template <class Specific>
::LazyOrm::ParameterizedQuery build(const Specific &query, const std::string *physicalTable)
{
    if (!physicalTable)
        return query.buildParameterized();
    Specific copy(query);
    copy.setTableName(*physicalTable);
    return copy.buildParameterized();
}

::LazyOrm::ParameterizedQuery buildGeneric(const ::LazyOrm::LazyOrm &query,
                                           Dbms dbms,
                                           const std::string *physicalTable)
{
    if (!physicalTable)
        return query.buildParameterized(toLazyDbms(dbms));
    ::LazyOrm::LazyOrm copy(query);
    copy.setTableName(*physicalTable);
    return copy.buildParameterized(toLazyDbms(dbms));
}

PreparedQuery finish(Route route,
                     const oven::detail::Topology &topology,
                     ::LazyOrm::ParameterizedQuery parameterized)
{
    PreparedQuery prepared;
    prepared.database = sql::detail::DatabaseManager::lookup(topology, route.database);
    prepared.route = std::move(route);
    prepared.statement.sql = std::move(parameterized.sql);
    prepared.statement.parameters = std::move(parameterized.params);
    if (prepared.statement.sql.empty())
        throw Error(ErrorCode::InvalidQuery,
                    "LazyOrm produced no SQL for this query (invalid or incomplete composition)");
    return prepared;
}

template <class Join>
PreparedQuery prepareJoin(const Join &query, Dbms dbms, const oven::detail::Topology &topology)
{
    // JoinAbstract offers mutable access only, so inspect a copy. The copy
    // also receives the physical table names.
    Join copy(query);
    auto &primary = copy[::LazyOrm::Primary];
    auto &joined = copy[::LazyOrm::Joins];

    std::vector<std::string> tables;
    tables.reserve(joined.size() + 1);
    tables.push_back(primary.tableName());
    for (const auto &entry : joined)
        tables.push_back(entry.joinedOne.tableName());

    Route route = topology.router.resolve(tables, dbms);

    primary.setTableName(route.tables[0].qualifiedName());
    for (std::size_t i = 0; i < joined.size(); ++i)
        joined[i].joinedOne.setTableName(route.tables[i + 1].qualifiedName());

    return finish(std::move(route), topology, copy.buildParameterized());
}

}  // namespace

std::optional<Dbms> explicitDbms(const ::LazyOrm::AbstractLazy &query)
{
    if (dynamic_cast<const ::LazyOrm::MariadbLazy *>(&query))
        return Dbms::MariaDB;
    if (dynamic_cast<const ::LazyOrm::PostgreLazy *>(&query))
        return Dbms::PostgreSQL;
    if (dynamic_cast<const ::LazyOrm::SqliteLazy *>(&query))
        return Dbms::SQLite;
    if (dynamic_cast<const ::LazyOrm::LazyOrm *>(&query))
        return std::nullopt;
    throw Error(ErrorCode::InvalidQuery,
                std::string("unsupported LazyOrm query type '") + typeid(query).name() + "'");
}

PreparedQuery prepare(const ::LazyOrm::AbstractLazy &query, const oven::detail::Topology &topology)
{
    const std::optional<Dbms> required = explicitDbms(query);

    if (query.queryType() == ::LazyOrm::BULK_UPDATE)
        throw Error(ErrorCode::InvalidQuery,
                    "BULK_UPDATE generates several statements; executing it needs a "
                    "transaction-based strategy that Oven does not provide yet");

    // RAW_QUERY keeps its SQL text in the table-name slot: it names no
    // routable table and is executed on the default database unchanged.
    const bool raw = query.queryType() == ::LazyOrm::RAW_QUERY;
    const std::string logical = raw ? std::string() : query.tableName();
    std::vector<std::string> tables;
    if (!logical.empty())
        tables.push_back(logical);
    Route route = topology.router.resolve(tables, required);

    std::string physical;
    const std::string *rename = nullptr;
    if (!route.tables.empty())
    {
        physical = route.tables.front().qualifiedName();
        if (physical != logical)
            rename = &physical;
    }

    ::LazyOrm::ParameterizedQuery parameterized;
    if (auto *mariadb = dynamic_cast<const ::LazyOrm::MariadbLazy *>(&query))
        parameterized = build(*mariadb, rename);
    else if (auto *postgres = dynamic_cast<const ::LazyOrm::PostgreLazy *>(&query))
        parameterized = build(*postgres, rename);
    else if (auto *sqlite = dynamic_cast<const ::LazyOrm::SqliteLazy *>(&query))
        parameterized = build(*sqlite, rename);
    else
        parameterized = buildGeneric(dynamic_cast<const ::LazyOrm::LazyOrm &>(query), route.dbms, rename);

    return finish(std::move(route), topology, std::move(parameterized));
}

PreparedQuery prepare(const ::LazyOrm::JoinAbstract &query, const oven::detail::Topology &topology)
{
    if (auto *mariadb = dynamic_cast<const ::LazyOrm::JoinMariadb *>(&query))
        return prepareJoin(*mariadb, Dbms::MariaDB, topology);
    if (auto *postgres = dynamic_cast<const ::LazyOrm::JoinPostgre *>(&query))
        return prepareJoin(*postgres, Dbms::PostgreSQL, topology);
    if (auto *sqlite = dynamic_cast<const ::LazyOrm::JoinSqlite *>(&query))
        return prepareJoin(*sqlite, Dbms::SQLite, topology);
    throw Error(ErrorCode::InvalidQuery,
                std::string("unsupported LazyOrm join type '") + typeid(query).name() + "'");
}

}  // namespace detail
}  // namespace lazy
}  // namespace oven
