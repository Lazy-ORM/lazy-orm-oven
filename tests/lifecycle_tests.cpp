// Oven lifecycle: one active instance per process, initialization failure
// and recovery, shutdown/reinitialization, context generations and the
// drain-on-shutdown policy.

#include <oven/Oven.h>
#include <oven/sql/Database.h>

#include "support/TestSupport.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <thread>

using namespace oven;
using oven_test::sqlite;

namespace {

OvenConfig memoryConfig()
{
    OvenConfig config;
    config.databases.push_back(sqlite("main"));
    return config;
}

// ~0.2-0.5 s of CPU inside SQLite: an operation that is reliably still
// running when the test acts.
const char *kSlowSql =
    "WITH RECURSIVE c(x) AS (SELECT 1 UNION ALL SELECT x + 1 FROM c WHERE x < 3000000) "
    "SELECT count(*) FROM c";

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

}  // namespace

TEST_CASE("only one Oven can be active per process", "[lifecycle]")
{
    Oven first;
    Oven second;

    first.initialize(memoryConfig());
    REQUIRE(first.isActive());
    REQUIRE(Oven::anyActive());

    CHECK(codeOf([&] { second.initialize(memoryConfig()); }) == ErrorCode::AnotherOvenActive);
    CHECK_FALSE(second.isActive());
    CHECK(codeOf([&] { first.initialize(memoryConfig()); }) == ErrorCode::AlreadyInitialized);

    REQUIRE(first.shutdown() == ShutdownStatus::Completed);
    REQUIRE_FALSE(Oven::anyActive());

    // After a complete shutdown another Oven may become active.
    second.initialize(memoryConfig());
    REQUIRE(second.isActive());
    CHECK(codeOf([&] { first.initialize(memoryConfig()); }) == ErrorCode::AnotherOvenActive);
    REQUIRE(second.shutdown() == ShutdownStatus::Completed);
    CHECK(second.shutdown() == ShutdownStatus::NotRunning);
}

TEST_CASE("initialization failure leaves nothing active and can be retried", "[lifecycle]")
{
    Oven oven;

    SECTION("validation failure")
    {
        OvenConfig bad;
        bad.databases.push_back(sqlite("main", ""));  // SQLite needs a filename
        CHECK(codeOf([&] { oven.initialize(bad); }) == ErrorCode::InvalidConfiguration);
    }
    SECTION("routing references an unknown database")
    {
        OvenConfig bad = memoryConfig();
        bad.routing.tables.push_back({"users", "nowhere", "", ""});
        CHECK(codeOf([&] { oven.initialize(bad); }) == ErrorCode::InvalidConfiguration);
    }
#if OVEN_HAS_REDIS
    SECTION("failure while preparing clients (after the active slot was claimed)")
    {
        OvenConfig bad = memoryConfig();
        RedisConfig redis;
        redis.name = "cache";
        redis.host = "no-such-host.invalid";
        bad.redis.push_back(redis);
        CHECK(codeOf([&] { oven.initialize(bad); }) == ErrorCode::InvalidConfiguration);
    }
#endif

    CHECK_FALSE(oven.isActive());
    CHECK_FALSE(Oven::anyActive());
    CHECK(codeOf([&] { (void)oven.context(); }) == ErrorCode::NotInitialized);

    oven.initialize(memoryConfig());
    CHECK(oven.isActive());
    CHECK(oven.shutdown() == ShutdownStatus::Completed);
}

TEST_CASE("contexts are bound to one runtime generation", "[lifecycle][context]")
{
    Oven oven;
    CHECK(codeOf([&] { (void)oven.context(); }) == ErrorCode::NotInitialized);

    oven.initialize(memoryConfig());
    const OvenContext first = oven.context();
    const OvenContext copy = first;  // copies refer to the same generation
    REQUIRE(first.valid());
    REQUIRE(copy.valid());
    CHECK(copy == first);
    CHECK(copy.generation() == first.generation());
    CHECK(first.generation() == oven.generation());

    auto result = first.database("main").executeSync({"SELECT 1", {}});
    CHECK(result.queryState() == LazyOrm::QuerySuccess);

    REQUIRE(oven.shutdown() == ShutdownStatus::Completed);
    CHECK_FALSE(first.valid());
    CHECK_FALSE(copy.valid());

    oven.initialize(memoryConfig());
    const OvenContext second = oven.context();
    REQUIRE(second.valid());
    CHECK(second.generation() != first.generation());
    CHECK(second != first);

    // The old context never attaches to the new runtime.
    CHECK_FALSE(first.valid());
    bool called = false;
    CHECK(codeOf([&] {
              first.database("main").execute({"SELECT 1", {}}, [&](LazyOrm::Result) { called = true; });
          }) == ErrorCode::InvalidContext);
    CHECK_FALSE(called);

    // The new one works.
    CHECK(second.database("main").executeSync({"SELECT 1", {}}).queryState() == LazyOrm::QuerySuccess);
}

TEST_CASE("an empty context is invalid and submission fails clearly", "[lifecycle][context]")
{
    const OvenContext empty;
    CHECK_FALSE(empty.valid());
    CHECK(empty.generation() == 0);
    bool called = false;
    try
    {
        empty.database("main").execute({"SELECT 1", {}}, [&](LazyOrm::Result) { called = true; });
        FAIL("expected an error");
    }
    catch (const Error &e)
    {
        CHECK(e.code() == ErrorCode::InvalidContext);
        CHECK(std::string(e.what()).find("empty") != std::string::npos);
    }
    CHECK_FALSE(called);
}

TEST_CASE("unknown database names are rejected before execution", "[lifecycle]")
{
    Oven oven;
    oven.initialize(memoryConfig());
    bool called = false;
    CHECK(codeOf([&] {
              oven.context().database("nope").execute({"SELECT 1", {}},
                                                      [&](LazyOrm::Result) { called = true; });
          }) == ErrorCode::UnknownDatabase);
    CHECK_FALSE(called);
    CHECK(oven.activeOperations() == 0);
}

TEST_CASE("shutdown waits for accepted operations and rejects new ones", "[lifecycle][shutdown]")
{
    Oven oven;
    oven.initialize(memoryConfig());
    const auto context = oven.context();

    // Assertions stay on the main thread (Catch2 is not thread-safe).
    std::atomic<int> resultState{-1};
    std::atomic<bool> callbackFinished{false};
    context.database("main").execute({kSlowSql, {}}, [&](LazyOrm::Result result) {
        resultState = static_cast<int>(result.queryState());
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        callbackFinished = true;
    });
    REQUIRE(oven.activeOperations() == 1);

    std::atomic<int> shutdownStatus{-1};
    std::atomic<bool> callbackFinishedBeforeReturn{false};
    std::thread stopper([&] {
        shutdownStatus = static_cast<int>(oven.shutdown());
        callbackFinishedBeforeReturn = callbackFinished.load();
    });

    // Admission closes immediately; the accepted operation keeps running.
    REQUIRE(oven_test::waitUntil([&] { return !context.valid(); }));
    const ErrorCode rejected = codeOf([&] {
        context.database("main").execute({"SELECT 1", {}}, [](LazyOrm::Result) {});
    });
    CHECK((rejected == ErrorCode::ShuttingDown || rejected == ErrorCode::InvalidContext));

    stopper.join();
    CHECK(shutdownStatus == static_cast<int>(ShutdownStatus::Completed));
    // shutdown() returned only after the callback had completed.
    CHECK(callbackFinishedBeforeReturn);
    CHECK(resultState == static_cast<int>(LazyOrm::QuerySuccess));
    CHECK_FALSE(Oven::anyActive());
}

TEST_CASE("shutdown with a drain timeout reports TimedOut and can be completed later", "[lifecycle][shutdown]")
{
    Oven oven;
    oven.initialize(memoryConfig());
    oven_test::Latch done;
    oven.context().database("main").execute({kSlowSql, {}}, [&](LazyOrm::Result) { done.open(); });

    CHECK(oven.shutdown(std::chrono::milliseconds(1)) == ShutdownStatus::TimedOut);
    CHECK(oven.isActive());  // still owns its runtime; nothing was released
    CHECK(Oven::anyActive());
    CHECK(codeOf([&] { (void)oven.context(); }) == ErrorCode::ShuttingDown);
    CHECK(codeOf([&] { oven.initialize(memoryConfig()); }) == ErrorCode::AlreadyInitialized);

    CHECK(oven.shutdown() == ShutdownStatus::Completed);
    CHECK(done.wait(std::chrono::milliseconds(0)));
    CHECK_FALSE(oven.isActive());
}

TEST_CASE("lifecycle and blocking calls are rejected inside callbacks", "[lifecycle][callback]")
{
    Oven oven;
    oven.initialize(memoryConfig());
    const auto context = oven.context();

    std::atomic<int> shutdownCode{-1};
    std::atomic<int> applyCode{-1};
    std::atomic<int> syncCode{-1};
    oven_test::Latch done;
    context.database("main").execute({"SELECT 1", {}}, [&](LazyOrm::Result) {
        try
        {
            oven.shutdown();
        }
        catch (const Error &e)
        {
            shutdownCode = static_cast<int>(e.code());
        }
        try
        {
            oven.applyConfiguration(memoryConfig());
        }
        catch (const Error &e)
        {
            applyCode = static_cast<int>(e.code());
        }
        try
        {
            context.database("main").executeSync({"SELECT 1", {}});
        }
        catch (const Error &e)
        {
            syncCode = static_cast<int>(e.code());
        }
        done.open();
    });
    REQUIRE(done.wait());
    CHECK(shutdownCode == static_cast<int>(ErrorCode::CallFromCallback));
    CHECK(applyCode == static_cast<int>(ErrorCode::CallFromCallback));
    CHECK(syncCode == static_cast<int>(ErrorCode::CallFromCallback));
    CHECK(oven.shutdown() == ShutdownStatus::Completed);
}

TEST_CASE("callbacks may use Oven accessors while shutdown drains", "[lifecycle][shutdown]")
{
    Oven oven;
    oven.initialize(memoryConfig());
    std::atomic<bool> sawDraining{false};
    std::atomic<int> contextCode{-1};
    oven_test::Latch callbackStarted;
    oven.context().database("main").execute({kSlowSql, {}}, [&](LazyOrm::Result) {
        callbackStarted.open();
        // Wait until shutdown() is draining, then call accessors that take
        // Oven's lifecycle lock. This must not deadlock.
        oven_test::waitUntil([&] {
            try
            {
                (void)oven.context();
                return false;
            }
            catch (const Error &e)
            {
                contextCode = static_cast<int>(e.code());
                return true;
            }
        });
        sawDraining = oven.isActive() && oven.activeOperations() == 1;
    });
    std::thread stopper([&] { oven.shutdown(); });
    REQUIRE(callbackStarted.wait());
    stopper.join();
    CHECK(sawDraining);
    CHECK(contextCode == static_cast<int>(ErrorCode::ShuttingDown));
    CHECK_FALSE(oven.isActive());
}

TEST_CASE("destroying an Oven performs a draining shutdown", "[lifecycle][shutdown]")
{
    std::atomic<bool> called{false};
    {
        Oven oven;
        oven.initialize(memoryConfig());
        oven.context().database("main").execute({kSlowSql, {}}, [&](LazyOrm::Result) { called = true; });
    }
    CHECK(called);
    CHECK_FALSE(Oven::anyActive());
}

TEST_CASE("exceptions thrown by user callbacks are contained", "[lifecycle][callback]")
{
    Oven oven;
    oven.initialize(memoryConfig());
    const auto context = oven.context();
    context.database("main").execute({"SELECT 1", {}},
                                     [](LazyOrm::Result) { throw std::runtime_error("user bug"); });
    REQUIRE(oven_test::waitUntil([&] { return oven.activeOperations() == 0; }));
    // The runtime is still healthy.
    CHECK(context.database("main").executeSync({"SELECT 2", {}}).queryState() == LazyOrm::QuerySuccess);
}
