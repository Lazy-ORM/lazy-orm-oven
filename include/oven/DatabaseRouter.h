#pragma once

#include <oven/Config.h>
#include <oven/Dbms.h>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oven {

/// Physical location of one logical table.
struct TableRoute
{
    std::string logicalName;
    std::string schema;  ///< empty when unqualified
    std::string table;   ///< physical table name

    /// "schema.table" or "table".
    std::string qualifiedName() const;
};

/// Resolution result: one destination database for all tables of a query.
struct Route
{
    std::string database;
    Dbms dbms = Dbms::SQLite;
    std::vector<TableRoute> tables;  ///< same order as the requested tables
};

/// Decides *where* a query executes. Independent, value-semantic component:
/// it knows database names and their DBMS, never clients, pools or results.
///
/// Rules:
///  - Strict mode (default): only registered logical tables resolve;
///    anything else is Error(UnknownTable).
///  - NonStrict mode: unregistered tables resolve to the default database
///    with physical name == logical name; without a default database they
///    are Error(UnknownTable). The router never guesses among databases.
///  - Table-less queries resolve to the default database in both modes.
///  - If the caller requires a DBMS (DBMS-specific query types) and the
///    destination has another DBMS: Error(DbmsMismatch). Neither side is
///    silently overridden.
///  - Multi-table queries must resolve to one database, otherwise
///    Error(CrossDatabaseQuery).
class DatabaseRouter
{
  public:
    explicit DatabaseRouter(RoutingMode mode = RoutingMode::Strict);

    /// Builds a router from a configuration (databases + routing section).
    /// Throws Error(InvalidConfiguration) on inconsistencies.
    static DatabaseRouter fromConfig(const OvenConfig &config);

    void addDatabase(const std::string &name, Dbms dbms);
    void setDefaultDatabase(const std::string &name);
    void addTable(const TableMapping &mapping);

    RoutingMode mode() const noexcept
    {
        return mMode;
    }
    const std::string &defaultDatabase() const noexcept
    {
        return mDefaultDatabase;
    }
    std::optional<Dbms> databaseDbms(std::string_view name) const;
    bool hasTable(std::string_view logicalName) const;

    Route resolve(std::string_view logicalTable,
                  std::optional<Dbms> requiredDbms = std::nullopt) const;

    /// Empty `logicalTables` = table-less query.
    Route resolve(const std::vector<std::string> &logicalTables,
                  std::optional<Dbms> requiredDbms = std::nullopt) const;

  private:
    struct Destination
    {
        std::string database;
        TableRoute table;
    };

    Destination locate(std::string_view logicalTable) const;
    Route finish(std::string database,
                 std::vector<TableRoute> tables,
                 std::optional<Dbms> requiredDbms) const;

    RoutingMode mMode;
    std::string mDefaultDatabase;
    std::map<std::string, Dbms, std::less<>> mDatabases;
    std::map<std::string, Destination, std::less<>> mTables;
};

}  // namespace oven
