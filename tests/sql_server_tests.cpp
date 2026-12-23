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
#include <string>
#include <vector>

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

/// One column per case: declared type, inserted SQL literal.
struct Column
{
    const char *type;
    const char *literal;
};

LazyOrm::Result selectLiterals(sql::Database &db, const std::vector<Column> &columns)
{
    std::string create = "CREATE TABLE oven_it_types (";
    std::string insert = "INSERT INTO oven_it_types VALUES (";
    for (std::size_t i = 0; i < columns.size(); ++i)
    {
        const char *separator = i ? ", " : "";
        create += separator + ("c" + std::to_string(i)) + " " + columns[i].type;
        insert += separator + std::string(columns[i].literal);
    }
    sync(db, "DROP TABLE IF EXISTS oven_it_types");
    auto created = sync(db, create + ")");
    INFO(created.errorMessage());
    REQUIRE(created.queryState() != LazyOrm::QueryFailed);
    auto inserted = sync(db, insert + ")");
    INFO(inserted.errorMessage());
    REQUIRE(inserted.queryState() != LazyOrm::QueryFailed);
    auto rows = sync(db, "SELECT * FROM oven_it_types");
    REQUIRE(rows.size() == 1);
    sync(db, "DROP TABLE oven_it_types");
    return rows;
}

enum Kind : std::size_t
{
    Null = 0,
    Text = 1,
    Unsigned = 2,
    Signed = 3,
    Floating = 4,
    Bool = 5,
    Blob = 6
};

void expect(const LazyOrm::Result &rows, std::size_t column, Kind kind, const std::string &text = {})
{
    const DbVariant value = rows[0].at(column);
    INFO("column c" << column << " = '" << value.toString() << "'");
    CHECK(value.index() == kind);
    if (kind != Floating && kind != Null)
        CHECK(value.toString() == text);
}

LazyOrm::BlobType bytes(const std::string &text)
{
    LazyOrm::BlobType blob;
    for (char c : text)
        blob.push_back(static_cast<LazyOrm::ByteType>(static_cast<unsigned char>(c)));
    return blob;
}

/// Parameters round-trip byte-exact, including empty values.
void exerciseBinary(sql::Database &db, Dbms dbms)
{
    const bool pg = dbms == Dbms::PostgreSQL;
    sync(db, "DROP TABLE IF EXISTS oven_it_binary");
    REQUIRE(sync(db, std::string("CREATE TABLE oven_it_binary (id INT, b ") + (pg ? "BYTEA" : "LONGBLOB") +
                         ", t TEXT)")
                .queryState() != LazyOrm::QueryFailed);
    std::string all;
    for (int i = 0; i < 256; ++i)
        all.push_back(static_cast<char>(i));
    const std::string insert = pg ? "INSERT INTO oven_it_binary VALUES ($1, $2, $3)"
                                  : "INSERT INTO oven_it_binary VALUES (?, ?, ?)";
    CHECK(sync(db, insert, {DbVariant(1), DbVariant(bytes(all)), DbVariant(std::string("'\\ %s \xC3\xA9"))})
              .affectedRows() == 1);
    CHECK(sync(db, insert, {DbVariant(2), DbVariant(LazyOrm::BlobType{}), DbVariant(std::string())})
              .affectedRows() == 1);
    CHECK(sync(db, insert, {DbVariant(3), DbVariant(), DbVariant()}).affectedRows() == 1);
    auto rows = sync(db, "SELECT b, t FROM oven_it_binary ORDER BY id");
    REQUIRE(rows.size() == 3);
    CHECK(rows[0].at(0).index() == Blob);
    CHECK(rows[0].at(0).toString() == all);
    CHECK(rows[0].at(1).toString() == "'\\ %s \xC3\xA9");
    CHECK(rows[1].at(0).index() == Blob);  // empty blob, not NULL
    CHECK(rows[1].at(0).toString().empty());
    CHECK(rows[1].at(1).index() == Text);  // empty string, not NULL
    CHECK(rows[2].at(0).index() == Null);
    CHECK(rows[2].at(1).index() == Null);
    if (pg)
    {
        // Upstream's own bytea decoder only understands the "hex" format.
        const DbVariant value = DbVariant(bytes(all));
        auto escaped = sync(db, "SELECT set_config('bytea_output', 'escape', true), $1::bytea AS b", {value});
        REQUIRE(escaped.size() == 1);
        CHECK(escaped[0]["b"].toString() == all);
    }
    else
    {
        const std::string nul("a\0b", 3);
        auto echoed = sync(db, "SELECT CONCAT(?, '') AS t", {DbVariant(nul)});
        REQUIRE(echoed.size() == 1);
        CHECK(echoed[0]["t"].toString() == nul);
    }
    sync(db, "DROP TABLE oven_it_binary");
}

struct Server
{
    Server(Dbms dbms, const oven_test::ServerSettings &settings)
    {
        oven.initialize(serverConfig(settings, dbms));
        db = oven.context().database("main");
    }
    ~Server()
    {
        oven.shutdown();
    }
    Oven oven;
    sql::Database db{OvenContext{}, ""};
};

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

TEST_CASE("MariaDB result types", "[sql][mariadb][integration][types]")
{
    auto server = oven_test::serverFromEnv("OVEN_TEST_MARIADB");
    if (!server)
        SKIP("OVEN_TEST_MARIADB is not set");
    Server s(Dbms::MariaDB, *server);
    auto rows = selectLiterals(
        s.db, {{"TINYINT", "-128"},                                    // c0
               {"TINYINT UNSIGNED", "255"},                            // c1
               {"SMALLINT", "-32768"},                                 // c2
               {"MEDIUMINT UNSIGNED", "16777215"},                     // c3
               {"INT", "-2147483648"},                                 // c4
               {"INT UNSIGNED", "4294967295"},                         // c5
               {"BIGINT", "-9223372036854775808"},                     // c6
               {"BIGINT", "9223372036854775807"},                      // c7
               {"BIGINT UNSIGNED", "18446744073709551615"},            // c8
               {"BOOLEAN", "TRUE"},                                    // c9
               {"BOOLEAN", "5"},                                       // c10
               {"BIT(1)", "b'1'"},                                     // c11
               {"BIT(1)", "b'0'"},                                     // c12
               {"BIT(16)", "b'0000000100000000'"},                     // c13
               {"FLOAT", "1.5"},                                       // c14
               {"DOUBLE", "3.141592653589793"},                        // c15
               {"DOUBLE", "4.9e-324"},                                 // c16
               {"DECIMAL(38,10)", "1234567890123456789012345678.0123456789"},  // c17
               {"VARCHAR(10)", "''"},                                  // c18
               {"TEXT", "'text'"},                                     // c19
               {"BLOB", "''"},                                         // c20
               {"VARBINARY(8)", "X'00FF00'"},                          // c21
               {"DATE", "'2024-02-29'"},                               // c22
               {"TIME(6)", "'12:34:56.000007'"},                       // c23
               {"DATETIME(6)", "'2024-02-29 12:34:56.123456'"},        // c24
               {"TIMESTAMP", "'2024-02-29 12:34:56'"},                 // c25
               {"JSON", "'{\"a\":1}'"},                                // c26
               {"INT", "NULL"},                                        // c27
               {"VARCHAR(10) COLLATE utf8mb4_bin", "'bin'"},           // c28
               {"BINARY(3)", "'a'"},                                   // c29
               {"ENUM('x','y')", "'y'"},                               // c30
               {"YEAR", "2024"}});                                     // c31
    expect(rows, 0, Signed, "-128");
    expect(rows, 1, Unsigned, "255");
    expect(rows, 2, Signed, "-32768");
    expect(rows, 3, Unsigned, "16777215");
    expect(rows, 4, Signed, "-2147483648");
    expect(rows, 5, Unsigned, "4294967295");
    expect(rows, 6, Signed, "-9223372036854775808");
    expect(rows, 7, Signed, "9223372036854775807");
    expect(rows, 8, Unsigned, "18446744073709551615");
    expect(rows, 9, Signed, "1");  // BOOLEAN is TINYINT(1)
    CHECK(rows[0].at(9).toBool());
    expect(rows, 10, Signed, "5");
    expect(rows, 11, Bool, "true");
    expect(rows, 12, Bool, "false");
    expect(rows, 13, Blob, std::string("\x01\x00", 2));
    expect(rows, 14, Floating);
    CHECK(rows[0].at(14).toLongDouble() == 1.5L);
    expect(rows, 15, Floating);
    CHECK(rows[0].at(15).toLongDouble() == static_cast<long double>(3.141592653589793));
    expect(rows, 16, Floating);
    CHECK(rows[0].at(16).toLongDouble() > 0);
    expect(rows, 17, Text, "1234567890123456789012345678.0123456789");
    expect(rows, 18, Text, "");
    expect(rows, 19, Text, "text");
    expect(rows, 20, Blob, "");
    expect(rows, 21, Blob, std::string("\x00\xFF\x00", 3));
    expect(rows, 22, Text, "2024-02-29");
    expect(rows, 23, Text, "12:34:56.000007");
    expect(rows, 24, Text, "2024-02-29 12:34:56.123456");
    expect(rows, 25, Text, "2024-02-29 12:34:56");
    // Documented driver limitation: no character set in the metadata, so
    // binary-collation text (JSON is utf8mb4_bin) looks like a blob.
    expect(rows, 26, Blob, "{\"a\":1}");
    expect(rows, 27, Null);
    expect(rows, 28, Blob, "bin");
    expect(rows, 29, Blob, std::string("a\0\0", 3));
    expect(rows, 30, Text, "y");
    expect(rows, 31, Text, "2024");
    exerciseBinary(s.db, Dbms::MariaDB);
}

TEST_CASE("PostgreSQL result types", "[sql][postgresql][integration][types]")
{
    auto server = oven_test::serverFromEnv("OVEN_TEST_POSTGRES");
    if (!server)
        SKIP("OVEN_TEST_POSTGRES is not set");
    Server s(Dbms::PostgreSQL, *server);
    auto rows = selectLiterals(
        s.db, {{"SMALLINT", "-32768"},                           // c0
               {"INTEGER", "-2147483648"},                       // c1
               {"BIGINT", "-9223372036854775808"},               // c2
               {"BIGINT", "9223372036854775807"},                // c3
               {"OID", "4294967295"},                            // c4
               {"BOOLEAN", "TRUE"},                              // c5
               {"BOOLEAN", "FALSE"},                             // c6
               {"REAL", "1.5"},                                  // c7
               {"DOUBLE PRECISION", "3.141592653589793"},        // c8
               {"DOUBLE PRECISION", "'4.9e-324'"},               // c9
               {"DOUBLE PRECISION", "'-Infinity'"},              // c10
               {"NUMERIC", "123456789012345678901234567890.000000000000000001"},  // c11
               {"TEXT", "''"},                                   // c12
               {"VARCHAR(10)", "'text'"},                        // c13
               {"BYTEA", "''"},                                  // c14
               {"BYTEA", "'\\x00ff00'"},                         // c15
               {"DATE", "'2024-02-29'"},                         // c16
               {"TIME", "'12:34:56.000007'"},                    // c17
               {"TIMESTAMP", "'2024-02-29 12:34:56.123456'"},    // c18
               {"JSON", "'{\"a\":1}'"},                          // c19
               {"JSONB", "'{\"a\": 1}'"},                        // c20
               {"INTEGER", "NULL"},                              // c21
               {"INTEGER[]", "'{1,2}'"}});                       // c22
    // Exact server text for every type but bytea (upstream exposes no other).
    expect(rows, 0, Text, "-32768");
    expect(rows, 1, Text, "-2147483648");
    expect(rows, 2, Text, "-9223372036854775808");
    CHECK(rows[0].at(2).toLongLong() == std::numeric_limits<std::int64_t>::min());
    expect(rows, 3, Text, "9223372036854775807");
    CHECK(rows[0].at(3).toLongLong() == std::numeric_limits<std::int64_t>::max());
    expect(rows, 4, Text, "4294967295");
    expect(rows, 5, Text, "t");
    expect(rows, 6, Text, "f");
    expect(rows, 7, Text, "1.5");
    expect(rows, 8, Text, "3.141592653589793");
    expect(rows, 9, Text, "5e-324");
    expect(rows, 10, Text, "-Infinity");
    expect(rows, 11, Text, "123456789012345678901234567890.000000000000000001");
    expect(rows, 12, Text, "");
    expect(rows, 13, Text, "text");
    expect(rows, 14, Blob, "");
    expect(rows, 15, Blob, std::string("\x00\xFF\x00", 3));
    expect(rows, 16, Text, "2024-02-29");
    expect(rows, 17, Text, "12:34:56.000007");
    expect(rows, 18, Text, "2024-02-29 12:34:56.123456");
    expect(rows, 19, Text, "{\"a\":1}");
    expect(rows, 20, Text, "{\"a\": 1}");
    expect(rows, 21, Null);
    expect(rows, 22, Text, "{1,2}");
    // Text that looks like bytea stays text.
    auto lookalike = sync(s.db, "SELECT '\\x4142'::text AS t");
    REQUIRE(lookalike.size() == 1);
    CHECK(lookalike[0].at(0).index() == Text);
    CHECK(lookalike[0].at(0).toString() == "\\x4142");
    exerciseBinary(s.db, Dbms::PostgreSQL);
}
