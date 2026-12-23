// Configuration: validation, JSON/YAML adapters and runtime replacement.

#include <oven/Oven.h>
#include <oven/sql/Database.h>

#if OVEN_TEST_JSON
#include <oven/config/JsonConfig.h>
#endif
#if OVEN_TEST_YAML
#include <oven/config/YamlConfig.h>
#endif

#include "support/TestSupport.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cstdio>

using namespace oven;
using oven_test::sqlite;

namespace {

template <class F>
Error errorOf(F &&f)
{
    try
    {
        f();
    }
    catch (const Error &e)
    {
        return e;
    }
    FAIL("expected oven::Error");
    return Error(ErrorCode::Internal, "");
}

const char *kSlowSql =
    "WITH RECURSIVE c(x) AS (SELECT 1 UNION ALL SELECT x + 1 FROM c WHERE x < 3000000) "
    "SELECT count(*) FROM c";

}  // namespace

TEST_CASE("validate reports every problem", "[config][validation]")
{
    OvenConfig config;
    config.databases.push_back(sqlite("main"));
    config.databases.push_back(sqlite("main"));  // duplicate
    SqlDatabaseConfig network;
    network.name = "net";
    network.dbms = Dbms::PostgreSQL;
    network.host = "";
    network.connections = 0;
    config.databases.push_back(network);
    config.routing.mode = RoutingMode::NonStrict;  // without default
    config.routing.tables.push_back({"users", "ghost", "", ""});
    config.routing.tables.push_back({"evil", "main", "", "x; DROP TABLE y"});

    const auto problems = validate(config);
    CHECK(problems.size() >= 6);
    const auto error = errorOf([&] { requireValid(config); });
    CHECK(error.code() == ErrorCode::InvalidConfiguration);
    const std::string message = error.what();
    CHECK(message.find("used more than once") != std::string::npos);
    CHECK(message.find("host must not be empty") != std::string::npos);
    CHECK(message.find("connections must be at least 1") != std::string::npos);
    CHECK(message.find("non-strict mode requires a default database") != std::string::npos);
    CHECK(message.find("'ghost'") != std::string::npos);
    CHECK(message.find("not a plain SQL identifier") != std::string::npos);

    OvenConfig good;
    good.databases.push_back(sqlite("main"));
    CHECK(validate(good).empty());
}

#if OVEN_TEST_JSON
TEST_CASE("JSON configuration adapter", "[config][json]")
{
    const auto config = config::parseJson(R"({
        // comments are accepted
        "databases": [
            { "name": "main", "dbms": "mariadb", "host": "db.local", "port": 3307,
              "database": "app", "user": "u", "password": "p", "character_set": "utf8mb4",
              "connections": 4, "query_timeout": 2.5 },
            { "name": "local", "dbms": "sqlite3", "filename": "app.db" }
        ],
        "redis": [ { "name": "cache", "host": "127.0.0.1", "port": 6380, "database": 2 } ],
        "routing": {
            "mode": "non_strict",
            "default_database": "local",
            "tables": {
                "active_users": { "database": "main", "table": "users" },
                "archived_users": { "database": "local", "schema": "archive", "table": "users" }
            }
        }
    })");
    REQUIRE(config.databases.size() == 2);
    CHECK(config.databases[0].dbms == Dbms::MariaDB);
    CHECK(config.databases[0].port == 3307);
    CHECK(config.databases[0].connections == 4);
    CHECK(config.databases[0].queryTimeoutSeconds == 2.5);
    CHECK(config.databases[0].characterSet == "utf8mb4");
    CHECK(config.databases[1].dbms == Dbms::SQLite);
    REQUIRE(config.redis.size() == 1);
    CHECK(config.redis[0].port == 6380);
    CHECK(config.redis[0].database == 2);
    CHECK(config.routing.mode == RoutingMode::NonStrict);
    CHECK(config.routing.defaultDatabase == "local");
    REQUIRE(config.routing.tables.size() == 2);

    const auto unknownKey = errorOf([] { config::parseJson(R"({"databases": [{"name": "x", "dbms": "sqlite", "filname": "a"}]})"); });
    CHECK(unknownKey.code() == ErrorCode::InvalidConfiguration);
    CHECK(std::string(unknownKey.what()).find("unknown key 'filname'") != std::string::npos);

    const auto wrongType = errorOf([] { config::parseJson(R"({"databases": [{"name": "x", "dbms": "sqlite", "connections": "many"}]})"); });
    CHECK(std::string(wrongType.what()).find("connections") != std::string::npos);

    CHECK(errorOf([] { config::parseJson("{ not json"); }).code() == ErrorCode::InvalidConfiguration);
    CHECK(errorOf([] { config::parseJson(R"({"databases": [{"name": "x", "dbms": "oracle"}]})"); })
              .code() == ErrorCode::InvalidConfiguration);
}
#endif

#if OVEN_TEST_YAML
TEST_CASE("YAML configuration adapter", "[config][yaml]")
{
    const auto config = config::parseYaml(R"(
databases:
  - name: main
    dbms: postgresql
    host: 10.0.0.5
    database: app
    connections: 2
  - name: local
    dbms: sqlite
    filename: ":memory:"
routing:
  mode: strict
  tables:
    people: { database: main, schema: public, table: persons }
)");
    REQUIRE(config.databases.size() == 2);
    CHECK(config.databases[0].dbms == Dbms::PostgreSQL);
    CHECK(config.databases[0].connections == 2);
    CHECK(config.databases[1].filename == ":memory:");
    REQUIRE(config.routing.tables.size() == 1);
    CHECK(config.routing.tables[0].schema == "public");
    CHECK(config.routing.tables[0].table == "persons");
    CHECK(validate(config).empty());

    CHECK(errorOf([] { config::parseYaml("routing: { mode: sometimes }"); }).code() ==
          ErrorCode::InvalidConfiguration);
    CHECK(errorOf([] { config::parseYaml("databases: [ { name: a, dbms: sqlite, port: -1 } ]"); }).code() ==
          ErrorCode::InvalidConfiguration);
}
#endif

TEST_CASE("runtime configuration replacement", "[config][runtime]")
{
    Oven oven;
    OvenConfig initial;
    initial.databases.push_back(sqlite("main"));  // in-memory: state lives in the client
    oven.initialize(initial);
    const auto context = oven.context();
    auto main = context.database("main");
    REQUIRE(main.executeSync({"CREATE TABLE marker (v INTEGER)", {}}).queryState() == LazyOrm::QuerySuccess);
    main.executeSync({"INSERT INTO marker VALUES (42)", {}});

    SECTION("unchanged databases keep their client and connection pool")
    {
        OvenConfig next = initial;
        next.databases.push_back(sqlite("extra"));
        next.routing.defaultDatabase = "extra";
        oven.applyConfiguration(next);

        // Same in-memory database => same upstream client was reused.
        auto rows = main.executeSync({"SELECT v FROM marker", {}});
        REQUIRE(rows.size() == 1);
        CHECK(rows[0]["v"].toString() == "42");
        CHECK(context.database("extra").executeSync({"SELECT 1", {}}).queryState() == LazyOrm::QuerySuccess);
        CHECK(oven.router().defaultDatabase() == "extra");
        CHECK(oven.configuration().databases.size() == 2);
    }

    SECTION("changed databases get a new client; in-flight operations finish on the old one")
    {
        std::atomic<bool> oldFinished{false};
        std::atomic<int> oldState{-1};
        main.execute({kSlowSql, {}}, [&](LazyOrm::Result result) {
            oldState = static_cast<int>(result.queryState());
            oldFinished = true;
        });

        OvenConfig next;
        next.databases.push_back(sqlite("main", oven_test::tempPath("replaced.sqlite")));
        std::remove(oven_test::tempPath("replaced.sqlite").c_str());
        oven.applyConfiguration(next);

        // New operations see the new database (no marker table there).
        auto result = main.executeSync({"SELECT v FROM marker", {}});
        CHECK(result.queryState() == LazyOrm::QueryFailed);
        CHECK(sql::failureCode(result) == ErrorCode::DatabaseError);

        REQUIRE(oven_test::waitUntil([&] { return oldFinished.load(); }));
        CHECK(oldState == static_cast<int>(LazyOrm::QuerySuccess));
    }

    SECTION("a rejected configuration leaves the active one untouched")
    {
        OvenConfig broken = initial;
        broken.routing.tables.push_back({"t", "ghost", "", ""});
        CHECK(errorOf([&] { oven.applyConfiguration(broken); }).code() == ErrorCode::InvalidConfiguration);

        OvenConfig missingFile = initial;
        missingFile.databases.push_back(sqlite("second", ""));
        CHECK(errorOf([&] { oven.applyConfiguration(missingFile); }).code() == ErrorCode::InvalidConfiguration);

        CHECK(oven.configuration().databases.size() == 1);
        auto rows = main.executeSync({"SELECT v FROM marker", {}});
        CHECK(rows.size() == 1);
    }

    CHECK(oven.shutdown() == ShutdownStatus::Completed);
}

TEST_CASE("configuration replacement requires an active Oven", "[config][runtime]")
{
    Oven oven;
    OvenConfig config;
    config.databases.push_back(sqlite("main"));
    CHECK(errorOf([&] { oven.applyConfiguration(config); }).code() == ErrorCode::NotInitialized);
}
