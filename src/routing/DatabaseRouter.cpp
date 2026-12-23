#include <oven/DatabaseRouter.h>
#include <oven/Error.h>

#include "config/Identifiers.h"

namespace oven {

std::string TableRoute::qualifiedName() const
{
    return schema.empty() ? table : schema + "." + table;
}

DatabaseRouter::DatabaseRouter(RoutingMode mode) : mMode(mode)
{
}

DatabaseRouter DatabaseRouter::fromConfig(const OvenConfig &config)
{
    requireValid(config);
    DatabaseRouter router(config.routing.mode);
    for (const auto &db : config.databases)
        router.addDatabase(db.name, db.dbms);
    if (!config.routing.defaultDatabase.empty())
        router.setDefaultDatabase(config.routing.defaultDatabase);
    for (const auto &mapping : config.routing.tables)
        router.addTable(mapping);
    return router;
}

void DatabaseRouter::addDatabase(const std::string &name, Dbms dbms)
{
    if (!detail::isValidInstanceName(name))
        throw Error(ErrorCode::InvalidConfiguration, "invalid database name '" + name + "'");
    if (!mDatabases.emplace(name, dbms).second)
        throw Error(ErrorCode::InvalidConfiguration,
                    "database '" + name + "' is already registered in the router");
}

void DatabaseRouter::setDefaultDatabase(const std::string &name)
{
    if (!name.empty() && !mDatabases.count(name))
        throw Error(ErrorCode::UnknownDatabase,
                    "default database '" + name + "' is not registered in the router");
    mDefaultDatabase = name;
}

void DatabaseRouter::addTable(const TableMapping &mapping)
{
    if (mapping.logicalName.empty())
        throw Error(ErrorCode::InvalidConfiguration, "logical table name must not be empty");
    if (!mDatabases.count(mapping.database))
        throw Error(ErrorCode::UnknownDatabase,
                    "table '" + mapping.logicalName + "' maps to unknown database '" +
                        mapping.database + "'");
    Destination destination;
    destination.database = mapping.database;
    destination.table.logicalName = mapping.logicalName;
    destination.table.schema = mapping.schema;
    destination.table.table = mapping.table.empty() ? mapping.logicalName : mapping.table;
    if (!detail::isValidSqlIdentifier(destination.table.table) ||
        (!destination.table.schema.empty() && !detail::isValidSqlIdentifier(destination.table.schema)))
        throw Error(ErrorCode::InvalidConfiguration,
                    "table '" + mapping.logicalName + "' maps to an invalid physical name '" +
                        destination.table.qualifiedName() + "'");
    if (!mTables.emplace(mapping.logicalName, std::move(destination)).second)
        throw Error(ErrorCode::InvalidConfiguration,
                    "logical table '" + mapping.logicalName + "' is already mapped");
}

std::optional<Dbms> DatabaseRouter::databaseDbms(std::string_view name) const
{
    auto it = mDatabases.find(name);
    if (it == mDatabases.end())
        return std::nullopt;
    return it->second;
}

bool DatabaseRouter::hasTable(std::string_view logicalName) const
{
    return mTables.find(logicalName) != mTables.end();
}

DatabaseRouter::Destination DatabaseRouter::locate(std::string_view logicalTable) const
{
    if (auto it = mTables.find(logicalTable); it != mTables.end())
        return it->second;

    if (mMode == RoutingMode::Strict)
        throw Error(ErrorCode::UnknownTable,
                    "table '" + std::string(logicalTable) +
                        "' is not registered (strict routing)");
    if (mDefaultDatabase.empty())
        throw Error(ErrorCode::UnknownTable,
                    "table '" + std::string(logicalTable) +
                        "' is not registered and no default database is configured");

    Destination destination;
    destination.database = mDefaultDatabase;
    destination.table.logicalName = std::string(logicalTable);
    destination.table.table = std::string(logicalTable);
    return destination;
}

Route DatabaseRouter::finish(std::string database,
                             std::vector<TableRoute> tables,
                             std::optional<Dbms> requiredDbms) const
{
    auto it = mDatabases.find(database);
    if (it == mDatabases.end())
        throw Error(ErrorCode::UnknownDatabase, "database '" + database + "' is not registered");
    if (requiredDbms && *requiredDbms != it->second)
        throw Error(ErrorCode::DbmsMismatch,
                    std::string("query requires ") + toString(*requiredDbms) +
                        " but routes to database '" + database + "' which is " +
                        toString(it->second));
    Route route;
    route.database = std::move(database);
    route.dbms = it->second;
    route.tables = std::move(tables);
    return route;
}

Route DatabaseRouter::resolve(std::string_view logicalTable, std::optional<Dbms> requiredDbms) const
{
    return resolve(std::vector<std::string>{std::string(logicalTable)}, requiredDbms);
}

Route DatabaseRouter::resolve(const std::vector<std::string> &logicalTables,
                              std::optional<Dbms> requiredDbms) const
{
    if (logicalTables.empty())
    {
        if (mDefaultDatabase.empty())
            throw Error(ErrorCode::UnknownTable,
                        "query names no table and no default database is configured");
        return finish(mDefaultDatabase, {}, requiredDbms);
    }

    std::string database;
    std::vector<TableRoute> tables;
    tables.reserve(logicalTables.size());
    for (const auto &logical : logicalTables)
    {
        if (logical.empty())
            throw Error(ErrorCode::InvalidQuery, "query contains an empty table name");
        Destination destination = locate(logical);
        if (database.empty())
        {
            database = destination.database;
        }
        else if (database != destination.database)
        {
            throw Error(ErrorCode::CrossDatabaseQuery,
                        "tables '" + tables.front().logicalName + "' (" + database + ") and '" +
                            logical + "' (" + destination.database +
                            ") belong to different databases; cross-database queries are not supported");
        }
        tables.push_back(std::move(destination.table));
    }
    return finish(std::move(database), std::move(tables), requiredDbms);
}

}  // namespace oven
