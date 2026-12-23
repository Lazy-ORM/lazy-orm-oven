// MariaDB / PostgreSQL integration tests. Require servers:
//   OVEN_TEST_MARIADB="host:port:user:password:database"
//   OVEN_TEST_POSTGRES="host:port:user:password:database"
// Each test creates and drops its own table (oven_it_*). Skipped when the
// corresponding variable is not set.

#include <oven/Oven.h>
#include <oven/sql/Database.h>

#include "ResultRow.h"
#include "support/TestSupport.h"

#include <oven/Features.h>
#if OVEN_HAS_LAZYORM
#include "MariadbLazy.h"
#include "PostgreLazy.h"
#endif

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <limits>

using namespace oven;
using LazyOrm::DbVariant;
using Catch::Approx;

namespace {

OvenConfig serverConfig(const oven_test::ServerSettings &server, Dbms dbms)
{
    SqlDatabaseConfig db;
    db.name = "main";
    db.dbms = dbms;
    db.host = server.host;
    db.port = server.port;
    db.user = server.user;
    db.password = server.password;
    db.database = server.database;
    db.connections = 2;
    db.queryTimeoutSeconds = 10;
    OvenConfig config;
    config.databases.push_back(db);
    config.routing.tables.push_back({"it_people", "main", "", "oven_it_people"});
    return config;
}

LazyOrm::Result sync(sql::Database &db, const std::string &sql, std::vector<DbVariant> params = {})
{
    return db.executeSync({sql, std::move(params)});
}

void exerciseServer(Dbms dbms, const oven_test::ServerSettings &server)
{
    Oven oven;
    oven.initialize(serverConfig(server, dbms));
    auto db = oven.context().database("main");
    const bool pg = dbms == Dbms::PostgreSQL;
    const std::string p1 = pg ? "$1" : "?";
    const std::string p2 = pg ? "$2" : "?";
    const std::string p3 = pg ? "$3" : "?";
    const std::string p4 = pg ? "$4" : "?";

    sync(db, "DROP TABLE IF EXISTS oven_it_people");
    auto created = sync(db, pg ? "CREATE TABLE oven_it_people (id SERIAL PRIMARY KEY, name TEXT, "
                                 "big BIGINT, score DOUBLE PRECISION, data BYTEA, flag BOOLEAN)"
                               : "CREATE TABLE oven_it_people (id INT AUTO_INCREMENT PRIMARY KEY, name TEXT, "
                                 "big BIGINT, score DOUBLE, data BLOB, flag BOOLEAN)");
    REQUIRE(created.queryState() != LazyOrm::QueryFailed);

    const std::int64_t big = std::numeric_limits<std::int64_t>::min();
    LazyOrm::BlobType blob{std::byte{0}, std::byte{0xFF}, std::byte{'x'}};
    auto inserted = sync(db,
                         "INSERT INTO oven_it_people (name, big, score, data, flag) VALUES (" + p1 + ", " + p2 +
                             ", " + p3 + ", " + p4 + ", NULL)",
                         {DbVariant("o'neil"), DbVariant(big), DbVariant(0.1), DbVariant(blob)});
    REQUIRE(inserted.queryState() != LazyOrm::QueryFailed);
    CHECK(inserted.affectedRows() == 1);

    auto rows = sync(db, "SELECT name, big, score, data, flag FROM oven_it_people");
    REQUIRE(rows.queryState() == LazyOrm::QuerySuccess);
    REQUIRE(rows.size() == 1);
    CHECK(rows[0]["name"].toString() == "o'neil");
    CHECK(rows[0]["big"].toLongLong() == big);
    CHECK(rows[0]["score"].toLongDouble() == Approx(0.1L));
    CHECK(rows[0]["data"].toString() == std::string("\0\xFF" "x", 3));
    CHECK(rows[0]["flag"].index() == 0);

    auto failed = sync(db, "SELECT * FROM oven_it_missing_table");
    CHECK(failed.queryState() == LazyOrm::QueryFailed);
    CHECK(sql::failureCode(failed) == ErrorCode::DatabaseError);

#if OVEN_HAS_LAZYORM
    // DBMS-specific LazyOrm query, routed from logical "it_people".
    auto runLazy = [&](LazyOrm::AbstractLazy &query) {
        std::promise<LazyOrm::Result> promise;
        query.run([&](LazyOrm::Result r) { promise.set_value(std::move(r)); });
        return promise.get_future().get();
    };
    if (pg)
    {
        LazyOrm::PostgreLazy insert(oven.context());
        insert[LazyOrm::INSERT] = "it_people";
        insert["name"] = "lazy";
        insert["big"] = 7;
        CHECK(runLazy(insert).affectedRows() == 1);
        LazyOrm::PostgreLazy select(oven.context());
        select[LazyOrm::SELECT] = "it_people";
        select << "name" << "big";
        select[LazyOrm::WHERE] = {{"name", "lazy"}};
        auto result = runLazy(select);
        REQUIRE(result.size() == 1);
        CHECK(result[0]["big"].toLongLong() == 7);
    }
    else
    {
        LazyOrm::MariadbLazy insert(oven.context());
        insert[LazyOrm::INSERT] = "it_people";
        insert["name"] = "lazy";
        insert["big"] = 7;
        CHECK(runLazy(insert).affectedRows() == 1);
        LazyOrm::MariadbLazy select(oven.context());
        select[LazyOrm::SELECT] = "it_people";
        select << "name" << "big";
        select[LazyOrm::WHERE] = {{"name", "lazy"}};
        auto result = runLazy(select);
        REQUIRE(result.size() == 1);
        CHECK(result[0]["big"].toLongLong() == 7);
    }
#endif

    sync(db, "DROP TABLE oven_it_people");
    CHECK(oven.shutdown() == ShutdownStatus::Completed);
}

}  // namespace

TEST_CASE("MariaDB integration", "[sql][mariadb][integration]")
{
    auto server = oven_test::serverFromEnv("OVEN_TEST_MARIADB");
    if (!server)
        SKIP("OVEN_TEST_MARIADB is not set");
    exerciseServer(Dbms::MariaDB, *server);
}

TEST_CASE("PostgreSQL integration", "[sql][postgresql][integration]")
{
    auto server = oven_test::serverFromEnv("OVEN_TEST_POSTGRES");
    if (!server)
        SKIP("OVEN_TEST_POSTGRES is not set");
    exerciseServer(Dbms::PostgreSQL, *server);
}
