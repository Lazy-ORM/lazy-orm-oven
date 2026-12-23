// Shutdown and configuration-replacement races: every operation whose
// submission returned normally gets exactly one callback; every rejected
// submission gets a clear error and no callback; nothing crashes.

#include <oven/Oven.h>
#include <oven/sql/Database.h>

#include "support/TestSupport.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

using namespace oven;

namespace {

struct Counters
{
    std::atomic<long> accepted{0};
    std::atomic<long> rejected{0};
    std::atomic<long> callbacks{0};
    std::atomic<long> duplicateCallbacks{0};
    std::atomic<long> unexpectedErrors{0};
};

/// Submits until told to stop. Each operation tracks its own callback count.
void submitLoop(const OvenContext &context, Counters &counters, std::atomic<bool> &stop)
{
    auto db = context.database("main");
    while (!stop.load())
    {
        auto calls = std::make_shared<std::atomic<int>>(0);
        try
        {
            db.execute({"SELECT ?", {LazyOrm::DbVariant(42)}}, [&counters, calls](LazyOrm::Result) {
                if (calls->fetch_add(1) != 0)
                    ++counters.duplicateCallbacks;
                ++counters.callbacks;
            });
            ++counters.accepted;
        }
        catch (const Error &e)
        {
            ++counters.rejected;
            if (e.code() != ErrorCode::ShuttingDown && e.code() != ErrorCode::InvalidContext)
                ++counters.unexpectedErrors;
            if (e.code() == ErrorCode::InvalidContext)
                return;  // runtime fully gone
        }
    }
}

}  // namespace

TEST_CASE("shutdown racing with many submitting threads", "[concurrency][shutdown]")
{
    for (int round = 0; round < 5; ++round)
    {
        Counters counters;
        std::atomic<bool> stop{false};
        Oven oven;
        OvenConfig config;
        config.databases.push_back(oven_test::sqlite("main"));
        oven.initialize(config);
        const auto context = oven.context();

        std::vector<std::thread> threads;
        for (int t = 0; t < 6; ++t)
            threads.emplace_back([&] { submitLoop(context, counters, stop); });

        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        const auto status = oven.shutdown();
        const long callbacksAtShutdown = counters.callbacks.load();
        stop = true;
        for (auto &thread : threads)
            thread.join();

        CHECK(status == ShutdownStatus::Completed);
        CHECK(counters.accepted > 0);
        // Every accepted operation was delivered before shutdown() returned:
        // no callback arrives afterwards.
        CHECK(counters.callbacks == callbacksAtShutdown);
        CHECK(counters.callbacks == counters.accepted);
        CHECK(counters.duplicateCallbacks == 0);
        CHECK(counters.unexpectedErrors == 0);
        CHECK_FALSE(context.valid());
        CHECK_FALSE(Oven::anyActive());
    }
}

TEST_CASE("configuration replacement under load", "[concurrency][config]")
{
    Counters counters;
    std::atomic<bool> stop{false};
    Oven oven;
    OvenConfig a;
    a.databases.push_back(oven_test::sqlite("main"));
    OvenConfig b;
    b.databases.push_back(oven_test::sqlite("main", oven_test::tempPath("load.sqlite")));
    b.databases[0].connections = 2;
    oven.initialize(a);
    const auto context = oven.context();

    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([&] { submitLoop(context, counters, stop); });

    for (int i = 0; i < 10; ++i)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        oven.applyConfiguration(i % 2 == 0 ? b : a);
    }
    stop = true;
    for (auto &thread : threads)
        thread.join();

    REQUIRE(oven.shutdown() == ShutdownStatus::Completed);
    CHECK(counters.accepted > 0);
    CHECK(counters.rejected == 0);
    CHECK(counters.callbacks == counters.accepted);
    CHECK(counters.duplicateCallbacks == 0);
}

TEST_CASE("shutdown with many slow operations in flight", "[concurrency][shutdown]")
{
    Oven oven;
    OvenConfig config;
    config.databases.push_back(oven_test::sqlite("main", oven_test::tempPath("slow.sqlite")));
    config.databases[0].connections = 4;
    oven.initialize(config);
    auto db = oven.context().database("main");
    std::atomic<int> finished{0};
    for (int i = 0; i < 8; ++i)
        db.execute({"WITH RECURSIVE c(x) AS (SELECT 1 UNION ALL SELECT x + 1 FROM c WHERE x < 300000) "
                    "SELECT count(*) FROM c",
                    {}},
                   [&](LazyOrm::Result) { ++finished; });
    CHECK(oven.activeOperations() == 8);
    CHECK(oven.shutdown() == ShutdownStatus::Completed);
    CHECK(finished == 8);
}
