#pragma once

// Format-independent reader for the configuration schema documented in
// include/oven/config/JsonConfig.h. Each loader supplies an Adapter:
//
//   struct Adapter {
//       using Node = ...;
//       static bool isMap(const Node &);
//       static bool isList(const Node &);
//       static std::vector<std::string> keys(const Node &);      // map keys
//       static Node member(const Node &, const std::string &);    // map value
//       static std::size_t size(const Node &);                    // list size
//       static Node element(const Node &, std::size_t);           // list item
//       static std::optional<std::string> string(const Node &);
//       static std::optional<std::uint64_t> unsignedInteger(const Node &);
//       static std::optional<double> number(const Node &);
//   };
//
// Unknown keys and wrongly typed values are errors; all problems are
// collected and reported together.

#include <oven/Config.h>
#include <oven/Error.h>

#include <cstdint>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace oven {
namespace detail {

template <class Adapter>
class ConfigSchemaReader
{
  public:
    using Node = typename Adapter::Node;

    OvenConfig read(const Node &root)
    {
        OvenConfig config;
        if (!Adapter::isMap(root))
        {
            problem("", "the document root must be a map/object");
            finish();
        }
        allowOnly(root, "", {"databases", "redis", "routing"});
        for (const auto &key : Adapter::keys(root))
        {
            const Node node = Adapter::member(root, key);
            if (key == "databases")
                readList(node, key, [&](const Node &item, const std::string &where) {
                    config.databases.push_back(readDatabase(item, where));
                });
            else if (key == "redis")
                readList(node, key, [&](const Node &item, const std::string &where) {
                    config.redis.push_back(readRedis(item, where));
                });
            else if (key == "routing")
                config.routing = readRouting(node, key);
        }
        finish();
        return config;
    }

  private:
    void problem(const std::string &where, const std::string &what)
    {
        mProblems.push_back(where.empty() ? what : where + ": " + what);
    }

    void finish()
    {
        if (mProblems.empty())
            return;
        std::string message = "invalid Oven configuration document:";
        for (const auto &p : mProblems)
            message += "\n  - " + p;
        throw Error(ErrorCode::InvalidConfiguration, message);
    }

    void allowOnly(const Node &map, const std::string &where, const std::set<std::string> &allowed)
    {
        for (const auto &key : Adapter::keys(map))
            if (!allowed.count(key))
                problem(where, "unknown key '" + key + "'");
    }

    template <class Each>
    void readList(const Node &node, const std::string &where, Each each)
    {
        if (!Adapter::isList(node))
        {
            problem(where, "must be a list");
            return;
        }
        for (std::size_t i = 0; i < Adapter::size(node); ++i)
            each(Adapter::element(node, i), where + "[" + std::to_string(i) + "]");
    }

    std::string text(const Node &node, const std::string &where)
    {
        auto value = Adapter::string(node);
        if (!value)
            problem(where, "must be a string");
        return value.value_or("");
    }

    template <class T>
    T unsignedValue(const Node &node, const std::string &where)
    {
        auto value = Adapter::unsignedInteger(node);
        if (!value || *value > std::numeric_limits<T>::max())
        {
            problem(where, "must be an unsigned integer in range");
            return T{};
        }
        return static_cast<T>(*value);
    }

    double number(const Node &node, const std::string &where)
    {
        auto value = Adapter::number(node);
        if (!value)
            problem(where, "must be a number");
        return value.value_or(0.0);
    }

    SqlDatabaseConfig readDatabase(const Node &node, const std::string &where)
    {
        SqlDatabaseConfig db;
        if (!Adapter::isMap(node))
        {
            problem(where, "must be a map/object");
            return db;
        }
        allowOnly(node, where,
                  {"name", "dbms", "host", "port", "database", "user", "password", "character_set",
                   "filename", "connections", "query_timeout"});
        bool hasDbms = false;
        for (const auto &key : Adapter::keys(node))
        {
            const Node value = Adapter::member(node, key);
            const std::string at = where + "." + key;
            if (key == "name")
                db.name = text(value, at);
            else if (key == "dbms")
            {
                hasDbms = true;
                const std::string name = text(value, at);
                if (auto dbms = parseDbms(name))
                    db.dbms = *dbms;
                else
                    problem(at, "unknown DBMS '" + name + "'");
            }
            else if (key == "host")
                db.host = text(value, at);
            else if (key == "port")
                db.port = unsignedValue<std::uint16_t>(value, at);
            else if (key == "database")
                db.database = text(value, at);
            else if (key == "user")
                db.user = text(value, at);
            else if (key == "password")
                db.password = text(value, at);
            else if (key == "character_set")
                db.characterSet = text(value, at);
            else if (key == "filename")
                db.filename = text(value, at);
            else if (key == "connections")
                db.connections = unsignedValue<std::size_t>(value, at);
            else if (key == "query_timeout")
                db.queryTimeoutSeconds = number(value, at);
        }
        if (!hasDbms)
            problem(where, "missing required key 'dbms'");
        return db;
    }

    RedisConfig readRedis(const Node &node, const std::string &where)
    {
        RedisConfig redis;
        if (!Adapter::isMap(node))
        {
            problem(where, "must be a map/object");
            return redis;
        }
        allowOnly(node, where,
                  {"name", "host", "port", "username", "password", "database", "connections",
                   "command_timeout"});
        for (const auto &key : Adapter::keys(node))
        {
            const Node value = Adapter::member(node, key);
            const std::string at = where + "." + key;
            if (key == "name")
                redis.name = text(value, at);
            else if (key == "host")
                redis.host = text(value, at);
            else if (key == "port")
                redis.port = unsignedValue<std::uint16_t>(value, at);
            else if (key == "username")
                redis.username = text(value, at);
            else if (key == "password")
                redis.password = text(value, at);
            else if (key == "database")
                redis.database = unsignedValue<unsigned int>(value, at);
            else if (key == "connections")
                redis.connections = unsignedValue<std::size_t>(value, at);
            else if (key == "command_timeout")
                redis.commandTimeoutSeconds = number(value, at);
        }
        return redis;
    }

    RoutingConfig readRouting(const Node &node, const std::string &where)
    {
        RoutingConfig routing;
        if (!Adapter::isMap(node))
        {
            problem(where, "must be a map/object");
            return routing;
        }
        allowOnly(node, where, {"mode", "default_database", "tables"});
        for (const auto &key : Adapter::keys(node))
        {
            const Node value = Adapter::member(node, key);
            const std::string at = where + "." + key;
            if (key == "mode")
            {
                const std::string mode = text(value, at);
                if (mode == "strict")
                    routing.mode = RoutingMode::Strict;
                else if (mode == "non_strict" || mode == "non-strict")
                    routing.mode = RoutingMode::NonStrict;
                else
                    problem(at, "must be \"strict\" or \"non_strict\"");
            }
            else if (key == "default_database")
                routing.defaultDatabase = text(value, at);
            else if (key == "tables")
            {
                if (!Adapter::isMap(value))
                {
                    problem(at, "must be a map of logical table name to mapping");
                    continue;
                }
                for (const auto &logical : Adapter::keys(value))
                    routing.tables.push_back(
                        readTable(Adapter::member(value, logical), logical, at + "." + logical));
            }
        }
        return routing;
    }

    TableMapping readTable(const Node &node, const std::string &logical, const std::string &where)
    {
        TableMapping mapping;
        mapping.logicalName = logical;
        if (!Adapter::isMap(node))
        {
            problem(where, "must be a map/object");
            return mapping;
        }
        allowOnly(node, where, {"database", "schema", "table"});
        for (const auto &key : Adapter::keys(node))
        {
            const Node value = Adapter::member(node, key);
            const std::string at = where + "." + key;
            if (key == "database")
                mapping.database = text(value, at);
            else if (key == "schema")
                mapping.schema = text(value, at);
            else if (key == "table")
                mapping.table = text(value, at);
        }
        return mapping;
    }

    std::vector<std::string> mProblems;
};

}  // namespace detail
}  // namespace oven
