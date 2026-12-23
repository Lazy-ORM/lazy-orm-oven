// DatabaseRouter: an independent, pure component (no Oven, no clients).

#include <oven/DatabaseRouter.h>
#include <oven/Error.h>

#include <catch2/catch_test_macros.hpp>

using namespace oven;

namespace {

template <class F>
ErrorCode codeOf(F &&f)
{
    try
    {
        f();
    }
    catch (const Error &e)
    {
        return e.code();
    }
    FAIL("expected oven::Error");
    return ErrorCode::Internal;
}

DatabaseRouter makeRouter(RoutingMode mode = RoutingMode::Strict)
{
    DatabaseRouter router(mode);
    router.addDatabase("main", Dbms::MariaDB);
    router.addDatabase("analytics", Dbms::PostgreSQL);
    router.addDatabase("local", Dbms::SQLite);
    router.addTable({"active_users", "main", "", "users"});
    router.addTable({"archived_users", "analytics", "archive", "users"});
    router.addTable({"orders", "main", "", ""});
    router.addTable({"events", "analytics", "", ""});
    router.addTable({"cache_entries", "local", "", "cache"});
    return router;
}

}  // namespace

TEST_CASE("logical tables map to database, schema and physical table", "[router]")
{
    const auto router = makeRouter();

    const Route active = router.resolve("active_users");
    CHECK(active.database == "main");
    CHECK(active.dbms == Dbms::MariaDB);
    REQUIRE(active.tables.size() == 1);
    CHECK(active.tables[0].logicalName == "active_users");
    CHECK(active.tables[0].table == "users");
    CHECK(active.tables[0].schema.empty());
    CHECK(active.tables[0].qualifiedName() == "users");

    // Identical physical table names in different databases stay distinct.
    const Route archived = router.resolve("archived_users");
    CHECK(archived.database == "analytics");
    CHECK(archived.dbms == Dbms::PostgreSQL);
    CHECK(archived.tables[0].table == "users");
    CHECK(archived.tables[0].schema == "archive");
    CHECK(archived.tables[0].qualifiedName() == "archive.users");

    // Empty physical name = logical name.
    CHECK(router.resolve("orders").tables[0].table == "orders");
}

TEST_CASE("strict mode rejects unregistered tables", "[router][strict]")
{
    const auto router = makeRouter(RoutingMode::Strict);
    CHECK(codeOf([&] { router.resolve("unknown_table"); }) == ErrorCode::UnknownTable);
    // Even with a default database, strict mode does not route unknown tables.
    auto withDefault = makeRouter(RoutingMode::Strict);
    withDefault.setDefaultDatabase("main");
    CHECK(codeOf([&] { withDefault.resolve("unknown_table"); }) == ErrorCode::UnknownTable);
}

TEST_CASE("non-strict mode routes unregistered tables only to the explicit default", "[router][nonstrict]")
{
    auto router = makeRouter(RoutingMode::NonStrict);
    // Without a default database nothing is guessed.
    CHECK(codeOf([&] { router.resolve("unknown_table"); }) == ErrorCode::UnknownTable);

    router.setDefaultDatabase("local");
    const Route route = router.resolve("unknown_table");
    CHECK(route.database == "local");
    CHECK(route.dbms == Dbms::SQLite);
    CHECK(route.tables[0].table == "unknown_table");
    // Registered tables still use their mapping.
    CHECK(router.resolve("active_users").database == "main");
}

TEST_CASE("table-less queries use the default database", "[router]")
{
    auto router = makeRouter();
    CHECK(codeOf([&] { router.resolve(std::vector<std::string>{}); }) == ErrorCode::UnknownTable);
    router.setDefaultDatabase("analytics");
    const Route route = router.resolve(std::vector<std::string>{});
    CHECK(route.database == "analytics");
    CHECK(route.tables.empty());
}

TEST_CASE("an explicit query DBMS must match the routed database", "[router][dbms]")
{
    const auto router = makeRouter();
    CHECK(router.resolve("active_users", Dbms::MariaDB).database == "main");
    // Neither the query's DBMS nor the routing is silently overridden.
    try
    {
        router.resolve("active_users", Dbms::PostgreSQL);
        FAIL("expected DbmsMismatch");
    }
    catch (const Error &e)
    {
        CHECK(e.code() == ErrorCode::DbmsMismatch);
        const std::string message = e.what();
        CHECK(message.find("postgresql") != std::string::npos);
        CHECK(message.find("mariadb") != std::string::npos);
    }
    auto nonStrict = makeRouter(RoutingMode::NonStrict);
    nonStrict.setDefaultDatabase("local");
    CHECK(codeOf([&] { nonStrict.resolve("unknown", Dbms::MariaDB); }) == ErrorCode::DbmsMismatch);
}

TEST_CASE("multi-table queries must resolve to one database", "[router][multitable]")
{
    const auto router = makeRouter();

    const Route same = router.resolve(std::vector<std::string>{"active_users", "orders"});
    CHECK(same.database == "main");
    REQUIRE(same.tables.size() == 2);
    CHECK(same.tables[0].table == "users");
    CHECK(same.tables[1].table == "orders");

    CHECK(codeOf([&] { router.resolve(std::vector<std::string>{"active_users", "events"}); }) ==
          ErrorCode::CrossDatabaseQuery);
    CHECK(codeOf([&] { router.resolve(std::vector<std::string>{"orders", "missing"}); }) ==
          ErrorCode::UnknownTable);
    CHECK(codeOf([&] { router.resolve(std::vector<std::string>{"orders", ""}); }) == ErrorCode::InvalidQuery);
    // Cross-database detection happens before the DBMS check.
    CHECK(codeOf([&] {
              router.resolve(std::vector<std::string>{"active_users", "events"}, Dbms::MariaDB);
          }) == ErrorCode::CrossDatabaseQuery);
}

TEST_CASE("router registration is validated", "[router]")
{
    DatabaseRouter router;
    router.addDatabase("main", Dbms::MariaDB);
    CHECK(codeOf([&] { router.addDatabase("main", Dbms::SQLite); }) == ErrorCode::InvalidConfiguration);
    CHECK(codeOf([&] { router.addTable({"t", "missing", "", ""}); }) == ErrorCode::UnknownDatabase);
    router.addTable({"t", "main", "", ""});
    CHECK(codeOf([&] { router.addTable({"t", "main", "", ""}); }) == ErrorCode::InvalidConfiguration);
    CHECK(codeOf([&] { router.addTable({"bad", "main", "", "users; DROP TABLE x"}); }) ==
          ErrorCode::InvalidConfiguration);
    CHECK(codeOf([&] { router.setDefaultDatabase("missing"); }) == ErrorCode::UnknownDatabase);
}

TEST_CASE("router built from configuration", "[router][config]")
{
    OvenConfig config;
    SqlDatabaseConfig main;
    main.name = "main";
    main.dbms = Dbms::SQLite;
    main.filename = ":memory:";
    config.databases.push_back(main);
    config.routing.mode = RoutingMode::NonStrict;
    config.routing.defaultDatabase = "main";
    config.routing.tables.push_back({"people", "main", "", "persons"});

    const auto router = DatabaseRouter::fromConfig(config);
    CHECK(router.mode() == RoutingMode::NonStrict);
    CHECK(router.resolve("people").tables[0].table == "persons");
    CHECK(router.resolve("other").database == "main");
}
