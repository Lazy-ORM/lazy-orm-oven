// SQL module against a real SQLite database (in-process, no server needed):
// parameter binding, result conversion and lifetime, transactions,
// coroutines and error delivery.

#include <oven/Oven.h>
#include <oven/sql/Database.h>
#include <oven/sql/Transaction.h>

#include "DbList.h"
#include "ResultRow.h"
#include "support/TestSupport.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cstdint>
#include <limits>
#include <thread>

using namespace oven;
using LazyOrm::DbVariant;

namespace {

struct Fixture
{
    Fixture()
    {
        OvenConfig config;
        config.databases.push_back(oven_test::sqlite("main"));
        oven.initialize(config);
        db = oven.context().database("main");
        REQUIRE(db.executeSync({"CREATE TABLE t (id INTEGER PRIMARY KEY AUTOINCREMENT, i INTEGER, "
                                "r REAL, s TEXT, b BLOB, n TEXT)",
                                {}})
                    .queryState() == LazyOrm::QuerySuccess);
    }
    ~Fixture()
    {
        oven.shutdown();
    }

    Oven oven;
    sql::Database db{OvenContext{}, ""};
};

std::string text(const DbVariant &value)
{
    return value.toString();
}

}  // namespace

TEST_CASE("parameters and results round-trip without loss", "[sql][sqlite][result]")
{
    Fixture f;

    const std::int64_t minInt = std::numeric_limits<std::int64_t>::min();
    const std::int64_t maxInt = std::numeric_limits<std::int64_t>::max();
    LazyOrm::BlobType blob{std::byte{0x00}, std::byte{0xFF}, std::byte{0x10}, std::byte{0x00}};
    // UTF-8 and printf-like text must arrive byte-exact. (Embedded NUL bytes
    // belong in blob parameters: upstream binds SQLite TEXT NUL-terminated.)
    const std::string utf8 = "h\xC3\xA9llo \xE2\x9C\x93 %s";

    auto insert = f.db.executeSync({"INSERT INTO t (i, r, s, b, n) VALUES (?, ?, ?, ?, ?)",
                                    {DbVariant(maxInt), DbVariant(2.5), DbVariant(utf8), DbVariant(blob),
                                     DbVariant()}});
    REQUIRE(insert.queryState() == LazyOrm::QuerySuccess);
    CHECK(insert.affectedRows() == 1);
    CHECK(insert.insertId() == 1);

    f.db.executeSync({"INSERT INTO t (i, s, n) VALUES (?, ?, ?)", {DbVariant(minInt), DbVariant(std::string()), DbVariant(true)}});

    auto rows = f.db.executeSync({"SELECT id, i, r, s, b, n FROM t ORDER BY id", {}});
    REQUIRE(rows.queryState() == LazyOrm::QuerySuccess);
    REQUIRE(rows.size() == 2);
    CHECK(rows.columnNames() == std::vector<std::string>{"id", "i", "r", "s", "b", "n"});

    const auto &first = rows[0];
    CHECK(first["i"].toLongLong() == maxInt);          // 64-bit integers keep every digit
    CHECK(text(first["i"]) == std::to_string(maxInt));
    CHECK(first["r"].toLongDouble() == 2.5L);
    CHECK(first["s"].toString() == utf8);
    CHECK(first["b"].toString() == std::string("\x00\xFF\x10\x00", 4));  // blob bytes exact
    CHECK(first["n"].typeName().empty());              // NULL -> monostate
    CHECK(first["n"].index() == 0);

    const auto &second = rows[1];
    CHECK(second["i"].toLongLong() == minInt);
    CHECK(second["s"].index() == 1);                   // empty string is not NULL
    CHECK(second["s"].toString().empty());
    CHECK(second["r"].index() == 0);
    CHECK(second["n"].toString() == "1");              // bool bound as integer in SQLite
}

TEST_CASE("unsigned 64-bit values above INT64_MAX are not truncated", "[sql][sqlite][result]")
{
    Fixture f;
    const std::uint64_t big = std::numeric_limits<std::uint64_t>::max();
    f.db.executeSync({"INSERT INTO t (s) VALUES (?)", {DbVariant(big)}});
    auto rows = f.db.executeSync({"SELECT s FROM t", {}});
    REQUIRE(rows.size() == 1);
    CHECK(rows[0]["s"].toULongLong() == big);
}

TEST_CASE("results own their data and outlive the callback", "[sql][sqlite][lifetime]")
{
    Fixture f;
    f.db.executeSync({"INSERT INTO t (s) VALUES ('kept')", {}});

    LazyOrm::Result stored;
    oven_test::Latch done;
    f.db.execute({"SELECT s FROM t", {}}, [&](LazyOrm::Result result) {
        stored = std::move(result);  // moved out of the upstream callback
        done.open();
    });
    REQUIRE(done.wait());
    // Read on another thread, after the upstream result is long gone.
    std::thread reader([&] {
        REQUIRE(stored.size() == 1);
        CHECK(stored[0]["s"].toString() == "kept");
        CHECK(stored.columnName(0) == "s");
    });
    reader.join();
}

TEST_CASE("database errors are delivered in the Result", "[sql][sqlite][errors]")
{
    Fixture f;
    auto result = f.db.executeSync({"SELECT * FROM missing_table", {}});
    CHECK(result.queryState() == LazyOrm::QueryFailed);
    CHECK(result.hasError());
    CHECK(sql::failureCode(result) == ErrorCode::DatabaseError);
    CHECK(result.errorMessage().find("missing_table") != std::string::npos);

    // Synchronous pre-flight failures throw and never call back.
    bool called = false;
    try
    {
        f.db.execute({"", {}}, [&](LazyOrm::Result) { called = true; });
        FAIL("expected InvalidQuery");
    }
    catch (const Error &e)
    {
        CHECK(e.code() == ErrorCode::InvalidQuery);
    }
    try
    {
        f.db.execute({"SELECT ?", {LazyOrm::DbList({1, 2})}}, [&](LazyOrm::Result) { called = true; });
        FAIL("expected InvalidQuery");
    }
    catch (const Error &e)
    {
        CHECK(e.code() == ErrorCode::InvalidQuery);
    }
    CHECK_FALSE(called);
    CHECK(oven_test::waitUntil([&] { return f.oven.activeOperations() == 0; }));
}

TEST_CASE("coroutine execution", "[sql][sqlite][coroutine]")
{
    Fixture f;
    std::promise<std::string> outcome;
    auto task = [&]() -> oven_test::Detached {
        auto insert = co_await f.db.executeCoro({"INSERT INTO t (s) VALUES (?)", {DbVariant("co")}});
        if (insert.affectedRows() != 1)
        {
            outcome.set_value("insert failed");
            co_return;
        }
        auto rows = co_await f.db.executeCoro({"SELECT s FROM t", {}});
        outcome.set_value(rows.size() == 1 ? rows[0]["s"].toString() : "no rows");
    };
    task();
    auto future = outcome.get_future();
    REQUIRE(future.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
    CHECK(future.get() == "co");
}

TEST_CASE("transactions commit and roll back", "[sql][sqlite][transaction]")
{
    Fixture f;

    auto runTransaction = [&](bool commit) {
        std::promise<bool> finished;
        f.db.beginTransaction(
            [&, commit](sql::Transaction tx) {
                tx.execute({"INSERT INTO t (s) VALUES (?)", {DbVariant(commit ? "committed" : "rolled back")}},
                           [](LazyOrm::Result) {});
                if (commit)
                {
                    tx.commit([&](bool ok) { finished.set_value(ok); });
                }
                else
                {
                    tx.rollback();
                    tx.commit([&](bool ok) { finished.set_value(ok); });
                }
            },
            [&](const Error &e) {
                FAIL(e.what());
                finished.set_value(false);
            });
        auto future = finished.get_future();
        REQUIRE(future.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
        return future.get();
    };

    CHECK(runTransaction(true));
    CHECK_FALSE(runTransaction(false));

    REQUIRE(oven_test::waitUntil([&] { return f.oven.activeOperations() == 0; }));
    auto rows = f.db.executeSync({"SELECT s FROM t ORDER BY id", {}});
    REQUIRE(rows.size() == 1);
    CHECK(rows[0]["s"].toString() == "committed");
}

TEST_CASE("shutdown waits for an open transaction", "[sql][sqlite][transaction][shutdown]")
{
    Fixture f;
    std::promise<sql::Transaction> opened;
    f.db.beginTransaction([&](sql::Transaction tx) { opened.set_value(tx); },
                          [&](const Error &) { opened.set_value({}); });
    auto tx = opened.get_future().get();
    REQUIRE(tx.valid());

    CHECK(f.oven.shutdown(std::chrono::milliseconds(50)) == ShutdownStatus::TimedOut);
    // Statements of an already admitted transaction still run while draining.
    oven_test::Latch inserted;
    tx.execute({"INSERT INTO t (s) VALUES ('during drain')", {}}, [&](LazyOrm::Result result) {
        CHECK(result.affectedRows() == 1);
        inserted.open();
    });
    REQUIRE(inserted.wait());
    std::promise<bool> committed;
    tx.commit([&](bool ok) { committed.set_value(ok); });
    CHECK(committed.get_future().get());
    CHECK(f.oven.shutdown() == ShutdownStatus::Completed);
}

TEST_CASE("result types are preserved across SQLite queries", "[sql][sqlite][types]")
{
    Fixture f;
    f.db.executeSync({"CREATE TABLE typed (i INTEGER, r REAL, s TEXT, b BLOB, n TEXT)", {}});

    const LazyOrm::BlobType expectedBlob{
        LazyOrm::ByteType{0x00}, LazyOrm::ByteType{0x01}, LazyOrm::ByteType{0x00},
        LazyOrm::ByteType{0x7f}, LazyOrm::ByteType{0xff}};
    const long long bigInt = 9223372036854775000LL;
    const double pi = 3.141592653589793;

    f.db.executeSync({"INSERT INTO typed (i, r, s, b, n) VALUES (?, ?, ?, ?, ?)",
                      {bigInt, pi, std::string(""), expectedBlob, LazyOrm::DbVariant{}}});

    auto rows = f.db.executeSync({"SELECT i, r, s, b, n FROM typed", {}});
    REQUIRE(rows.size() == 1);
    const auto &row = rows[0];

    // Drogon's Sqlite3ResultImpl does not populate SqlType metadata (returns SqlType::Unknown),
    // so non-NULL SQLite fields are preserved as std::string while NULL is std::monostate.
    REQUIRE(std::holds_alternative<std::string>(row["i"]));
    CHECK(std::get<std::string>(row["i"]) == std::to_string(bigInt));

    REQUIRE(std::holds_alternative<std::string>(row["r"]));
    CHECK(std::stod(std::get<std::string>(row["r"])) == Catch::Approx(pi));

    REQUIRE(std::holds_alternative<std::string>(row["s"]));
    CHECK(std::get<std::string>(row["s"]).empty());

    REQUIRE(std::holds_alternative<std::string>(row["b"]));
    CHECK(std::get<std::string>(row["b"]).size() == expectedBlob.size());

    CHECK(std::holds_alternative<std::monostate>(row["n"]));
}

TEST_CASE("SQLite: empty and NUL-containing values", "[sql][sqlite][types]")
{
    Fixture f;
    const std::uint64_t big = std::numeric_limits<std::uint64_t>::max();
    REQUIRE(f.db.executeSync({"INSERT INTO t (s, b, n) VALUES (?, ?, ?)",
                              {DbVariant(std::string()), DbVariant(LazyOrm::BlobType{}), DbVariant(big)}})
                .queryState() == LazyOrm::QuerySuccess);
    auto rows = f.db.executeSync({"SELECT typeof(s) AS ts, typeof(b) AS tb, b, i, n FROM t", {}});
    REQUIRE(rows.size() == 1);
    CHECK(rows[0]["ts"].toString() == "text");
    CHECK(rows[0]["tb"].toString() == "blob");  // an empty blob is not NULL
    CHECK(rows[0]["b"].index() == 1);
    CHECK(rows[0]["b"].toString().empty());
    CHECK(rows[0]["i"].index() == 0);
    CHECK(rows[0]["n"].toString() == std::to_string(big));

    // Upstream would cut the text at the first NUL, so it is refused.
    try
    {
        f.db.execute({"INSERT INTO t (s) VALUES (?)", {DbVariant(std::string("a\0b", 3))}},
                     [](LazyOrm::Result) {});
        FAIL("expected InvalidQuery");
    }
    catch (const Error &e)
    {
        CHECK(e.code() == ErrorCode::InvalidQuery);
    }
    CHECK(oven_test::waitUntil([&] { return f.oven.activeOperations() == 0; }));
}
