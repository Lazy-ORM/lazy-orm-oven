#pragma once

#include <oven/Dbms.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace oven {

/// One named relational database instance.
struct SqlDatabaseConfig
{
    std::string name;
    Dbms dbms = Dbms::SQLite;

    // Network databases (MariaDB, PostgreSQL)
    std::string host = "127.0.0.1";
    std::uint16_t port = 0;  ///< 0 selects the DBMS default (3306 / 5432)
    std::string database;
    std::string user;
    std::string password;
    std::string characterSet;  ///< client encoding; empty = server default

    // SQLite
    std::string filename;  ///< path or ":memory:"

    /// Size of the upstream connection pool (SQLite: connections sharing one file).
    std::size_t connections = 1;

    /// Per-query timeout in seconds; <= 0 disables it. Shutdown drains
    /// accepted operations, so a timeout bounds how long that can take.
    double queryTimeoutSeconds = 0.0;
};

/// One named Redis instance.
struct RedisConfig
{
    std::string name;
    std::string host = "127.0.0.1";  ///< IP literal or resolvable host name
    std::uint16_t port = 6379;
    std::string username;
    std::string password;
    unsigned int database = 0;
    std::size_t connections = 1;
    double commandTimeoutSeconds = 0.0;  ///< <= 0 disables the timeout
};

enum class RoutingMode
{
    /// Only registered logical tables are routable. Default.
    Strict,
    /// Unregistered tables go to RoutingConfig::defaultDatabase with their
    /// physical name equal to the logical name. Requires a default database.
    NonStrict
};

/// Maps a logical (model) table to a physical table in a named database.
struct TableMapping
{
    std::string logicalName;  ///< name used by queries, e.g. "active_users"
    std::string database;     ///< configured database name, e.g. "main"
    std::string schema;       ///< optional schema / MariaDB database qualifier
    std::string table;        ///< physical table name; empty = logicalName
};

struct RoutingConfig
{
    RoutingMode mode = RoutingMode::Strict;
    /// Destination for table-less queries (both modes) and for unregistered
    /// tables in NonStrict mode. Empty = none.
    std::string defaultDatabase;
    std::vector<TableMapping> tables;
};

/// Complete, plain-data Oven configuration. Build it in C++ or load it with
/// the optional JSON/YAML loaders (oven/config/*.h).
struct OvenConfig
{
    std::vector<SqlDatabaseConfig> databases;
    std::vector<RedisConfig> redis;
    RoutingConfig routing;
};

/// Returns every problem found; an empty vector means the configuration is
/// valid. Pure function: does not touch any runtime.
std::vector<std::string> validate(const OvenConfig &config);

/// Throws Error(InvalidConfiguration) listing all problems, if any.
void requireValid(const OvenConfig &config);

}  // namespace oven
