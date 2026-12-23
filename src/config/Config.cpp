#include <oven/Config.h>
#include <oven/Error.h>

#include <cmath>
#include <set>
#include <string>

#include "config/Identifiers.h"

namespace oven {

namespace {

void validateDatabase(const SqlDatabaseConfig &db, std::vector<std::string> &problems)
{
    const std::string where = "database '" + db.name + "': ";
    if (!isDriverAvailable(db.dbms))
        problems.push_back(where + "the " + toString(db.dbms) +
                           " driver is not compiled into this build");
    if (db.connections == 0)
        problems.push_back(where + "connections must be at least 1");
    if (!std::isfinite(db.queryTimeoutSeconds))
        problems.push_back(where + "query timeout must be a finite number");
    if (db.dbms == Dbms::SQLite)
    {
        if (db.filename.empty())
            problems.push_back(where + "SQLite requires a filename (or \":memory:\")");
    }
    else if (db.host.empty())
    {
        problems.push_back(where + "host must not be empty");
    }
}

void validateRedis(const RedisConfig &redis, std::vector<std::string> &problems)
{
    const std::string where = "redis '" + redis.name + "': ";
    if (redis.host.empty())
        problems.push_back(where + "host must not be empty");
    if (redis.port == 0)
        problems.push_back(where + "port must not be 0");
    if (redis.connections == 0)
        problems.push_back(where + "connections must be at least 1");
    if (!std::isfinite(redis.commandTimeoutSeconds))
        problems.push_back(where + "command timeout must be a finite number");
}

}  // namespace

std::vector<std::string> validate(const OvenConfig &config)
{
    std::vector<std::string> problems;

    std::set<std::string> databaseNames;
    for (const auto &db : config.databases)
    {
        if (!detail::isValidInstanceName(db.name))
            problems.push_back("database name '" + db.name +
                               "' is invalid (non-empty, no whitespace or '.')");
        else if (!databaseNames.insert(db.name).second)
            problems.push_back("database name '" + db.name + "' is used more than once");
        validateDatabase(db, problems);
    }

    std::set<std::string> redisNames;
    for (const auto &redis : config.redis)
    {
        if (!detail::isValidInstanceName(redis.name))
            problems.push_back("redis name '" + redis.name +
                               "' is invalid (non-empty, no whitespace or '.')");
        else if (!redisNames.insert(redis.name).second)
            problems.push_back("redis name '" + redis.name + "' is used more than once");
        validateRedis(redis, problems);
    }

    const auto &routing = config.routing;
    if (!routing.defaultDatabase.empty() && !databaseNames.count(routing.defaultDatabase))
        problems.push_back("routing: default database '" + routing.defaultDatabase +
                           "' is not a configured database");
    if (routing.mode == RoutingMode::NonStrict && routing.defaultDatabase.empty())
        problems.push_back("routing: non-strict mode requires a default database");

    std::set<std::string> logicalNames;
    for (const auto &mapping : routing.tables)
    {
        const std::string where = "routing table '" + mapping.logicalName + "': ";
        if (mapping.logicalName.empty())
            problems.push_back("routing: a table mapping has an empty logical name");
        else if (!logicalNames.insert(mapping.logicalName).second)
            problems.push_back(where + "mapped more than once");
        if (!databaseNames.count(mapping.database))
            problems.push_back(where + "database '" + mapping.database +
                               "' is not a configured database");
        const std::string &table = mapping.table.empty() ? mapping.logicalName : mapping.table;
        if (!detail::isValidSqlIdentifier(table))
            problems.push_back(where + "physical table '" + table +
                               "' is not a plain SQL identifier");
        if (!mapping.schema.empty() && !detail::isValidSqlIdentifier(mapping.schema))
            problems.push_back(where + "schema '" + mapping.schema +
                               "' is not a plain SQL identifier");
    }

    return problems;
}

void requireValid(const OvenConfig &config)
{
    const auto problems = validate(config);
    if (problems.empty())
        return;
    std::string message = "invalid Oven configuration:";
    for (const auto &problem : problems)
        message += "\n  - " + problem;
    throw Error(ErrorCode::InvalidConfiguration, message);
}

}  // namespace oven
