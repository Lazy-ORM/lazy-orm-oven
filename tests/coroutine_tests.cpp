// Coroutine lifetime, cancellation and concurrency (<oven/Await.h>).
//
// The first half drives the real awaiter state machine with an operation the
// test completes by hand. The second half uses real SQLite queries: a callback
// that waits on a latch occupies the only connection's I/O thread, so queries
// submitted afterwards are provably still pending.

#include <oven/Oven.h>
#include <oven/sql/Database.h>

#include <oven/Features.h>
#if OVEN_HAS_LAZYORM
#include "LazyOrm.h"
#endif
#include "ResultRow.h"
#include "support/TestSupport.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

using namespace oven;

namespace {

using Callback = std::function<void(LazyOrm::Result)>;

/// An awaiter over an operation that the test controls.
class TestAwaiter : public detail::ResultAwaiterBase
{
  public:
    explicit TestAwaiter(std::function<void(Callback)> submit) : mSubmit(std::move(submit))
    {
    }
    TestAwaiter &&cancelWith(AwaitCancellation cancellation) &&
    {
        setCancellation(std::move(cancellation));
        return std::move(*this);
    }
    bool await_suspend(std::coroutine_handle<> handle)
    {
        return suspendOn(handle, [this](const std::shared_ptr<State> &state) {
            mSubmit([state](LazyOrm::Result result) { state->complete(std::move(result)); });
        });
    }

  private:
    std::function<void(Callback)> mSubmit;
};

/// A coroutine whose frame the test owns and destroys.
struct Owned
{
    struct promise_type
    {
        Owned get_return_object()
        {
            return Owned{std::coroutine_handle<promise_type>::from_promise(*this)};
        }
        std::suspend_never initial_suspend() noexcept { return {}; }
        std::suspend_always final_suspend() noexcept { return {}; }
        void return_void() noexcept {}
        void unhandled_exception() noexcept { std::terminate(); }
    };
    std::coroutine_handle<> handle;
};

struct Observed
{
    std::atomic<int> resumed{0};
    std::atomic<int> frameDestroyed{0};
    LazyOrm::Result result;
    std::thread::id thread;
    oven_test::Latch done;
};

struct FrameProbe
{
    Observed &observed;
    ~FrameProbe() { ++observed.frameDestroyed; }
};

Owned awaitOnce(TestAwaiter awaiter, Observed &observed)
{
    FrameProbe probe{observed};
    observed.result = co_await std::move(awaiter);
    observed.thread = std::this_thread::get_id();
    ++observed.resumed;
    observed.done.open();
}

LazyOrm::Result successful(std::size_t affected = 1)
{
    LazyOrm::Result result;
    result.setAffectedRows(affected);
    result.setQueryState(LazyOrm::QuerySuccess);
    return result;
}

bool aborted(const LazyOrm::Result &result)
{
    return sql::failureCode(result) == ErrorCode::OperationAborted;
}

}  // namespace

TEST_CASE("synchronous completion resumes only after await_suspend returns", "[coroutine][unit]")
{
    Observed observed;
    int resumedDuringSubmit = -1;
    auto task = awaitOnce(TestAwaiter([&](Callback callback) {
                              callback(successful(7));
                              resumedDuringSubmit = observed.resumed;
                          }),
                          observed);
    CHECK(resumedDuringSubmit == 0);  // no reentrant resumption
    CHECK(observed.resumed == 1);
    CHECK(observed.thread == std::this_thread::get_id());
    CHECK(observed.result.affectedRows() == 7);
    task.handle.destroy();
}

TEST_CASE("delayed completion resumes once on the completing thread", "[coroutine][unit]")
{
    Observed observed;
    Callback pending;
    auto task = awaitOnce(TestAwaiter([&](Callback callback) { pending = std::move(callback); }), observed);
    CHECK(observed.resumed == 0);
    std::thread::id completer;
    std::thread thread([&] {
        completer = std::this_thread::get_id();
        pending(successful(3));
        pending(successful(4));  // a second completion is ignored
    });
    thread.join();
    CHECK(observed.resumed == 1);
    CHECK(observed.thread == completer);
    CHECK(observed.result.affectedRows() == 3);
    task.handle.destroy();
}

TEST_CASE("completion on another thread during submission", "[coroutine][unit]")
{
    Observed observed;
    auto task = awaitOnce(TestAwaiter([&](Callback callback) {
                              std::thread([&] { callback(successful()); }).join();
                              CHECK(observed.resumed == 0);
                          }),
                          observed);
    CHECK(observed.resumed == 1);
    CHECK(observed.thread == std::this_thread::get_id());
    task.handle.destroy();
}

TEST_CASE("submission errors are thrown at co_await", "[coroutine][unit]")
{
    Callback pending;
    int caught = 0;
    auto run = [&]() -> oven_test::Detached {
        try
        {
            co_await TestAwaiter([&](Callback callback) {
                pending = std::move(callback);
                throw Error(ErrorCode::UnknownTable, "rejected");
            });
        }
        catch (const Error &error)
        {
            caught += error.code() == ErrorCode::UnknownTable;
        }
    };
    run();
    CHECK(caught == 1);
    pending(successful());  // the frame is gone; this must not touch it
    CHECK(caught == 1);
}

TEST_CASE("destroying a suspended coroutine drops the late completion", "[coroutine][unit][lifetime]")
{
    Observed observed;
    Callback pending;
    auto task = awaitOnce(TestAwaiter([&](Callback callback) { pending = std::move(callback); }), observed);
    task.handle.destroy();
    CHECK(observed.frameDestroyed == 1);
    pending(successful());
    CHECK(observed.resumed == 0);
}

TEST_CASE("abandon() hands the suspended coroutine to the caller", "[coroutine][unit][cancel]")
{
    Observed observed;
    Callback pending;
    AwaitCancellation cancellation;
    auto task = awaitOnce(
        TestAwaiter([&](Callback callback) { pending = std::move(callback); }).cancelWith(cancellation),
        observed);
    CHECK(cancellation.abandon());
    CHECK_FALSE(cancellation.abandon());
    CHECK_FALSE(cancellation.cancel());  // abandoned: never resumed
    pending(successful());               // completes before destroy(): still not resumed
    CHECK(observed.resumed == 0);
    task.handle.destroy();
    CHECK(observed.frameDestroyed == 1);
}

TEST_CASE("cancel() resumes with OperationAborted", "[coroutine][unit][cancel]")
{
    Observed observed;
    Callback pending;
    AwaitCancellation cancellation;
    auto task = awaitOnce(
        TestAwaiter([&](Callback callback) { pending = std::move(callback); }).cancelWith(cancellation),
        observed);
    CHECK(cancellation.cancel());
    CHECK(observed.resumed == 1);
    CHECK(aborted(observed.result));
    CHECK_FALSE(cancellation.cancel());
    CHECK_FALSE(cancellation.abandon());
    pending(successful());
    CHECK(observed.resumed == 1);
    CHECK(aborted(observed.result));
    task.handle.destroy();

    // Sticky: a later co_await does not even submit.
    Observed later;
    bool submitted = false;
    auto next = awaitOnce(TestAwaiter([&](Callback) { submitted = true; }).cancelWith(cancellation), later);
    CHECK_FALSE(submitted);
    CHECK(later.resumed == 1);
    CHECK(aborted(later.result));
    next.handle.destroy();
}

TEST_CASE("cancel() and abandon() during submission", "[coroutine][unit][cancel]")
{
    Observed observed;
    Callback pending;
    AwaitCancellation cancellation;
    auto task = awaitOnce(TestAwaiter([&](Callback callback) {
                              pending = std::move(callback);
                              CHECK(cancellation.cancel());
                              CHECK(observed.resumed == 0);  // deferred until submission returns
                          }).cancelWith(cancellation),
                          observed);
    CHECK(observed.resumed == 1);
    CHECK(aborted(observed.result));
    pending(successful());
    task.handle.destroy();

    Observed second;
    AwaitCancellation abandoning;
    auto other = awaitOnce(TestAwaiter([&](Callback callback) {
                               pending = std::move(callback);
                               CHECK_FALSE(abandoning.abandon());  // not suspended yet
                           }).cancelWith(abandoning),
                           second);
    CHECK(second.resumed == 0);
    pending(successful());  // abandon() said no, so it is still resumed
    CHECK(second.resumed == 1);
    other.handle.destroy();
}

TEST_CASE("one AwaitCancellation allows one pending co_await", "[coroutine][unit][cancel]")
{
    Observed first;
    Callback pending;
    AwaitCancellation cancellation;
    auto task = awaitOnce(
        TestAwaiter([&](Callback callback) { pending = std::move(callback); }).cancelWith(cancellation), first);
    int rejected = 0;
    auto second = [&]() -> oven_test::Detached {
        try
        {
            co_await TestAwaiter([](Callback) {}).cancelWith(cancellation);
        }
        catch (const Error &error)
        {
            rejected += error.code() == ErrorCode::InvalidQuery;
        }
    };
    second();
    CHECK(rejected == 1);
    pending(successful());
    CHECK(first.resumed == 1);
    task.handle.destroy();
}

TEST_CASE("cancellation racing completion resumes exactly once", "[coroutine][unit][cancel][race]")
{
    for (int i = 0; i < 1000; ++i)
    {
        Observed observed;
        Callback pending;
        AwaitCancellation cancellation;
        auto task = awaitOnce(
            TestAwaiter([&](Callback callback) { pending = std::move(callback); }).cancelWith(cancellation),
            observed);
        std::atomic<bool> go{false};
        std::thread completer([&] {
            while (!go)
                std::this_thread::yield();
            pending(successful());
        });
        go = true;
        const bool cancelled = cancellation.cancel();
        completer.join();
        REQUIRE(observed.done.wait());
        REQUIRE(observed.resumed == 1);
        REQUIRE(aborted(observed.result) == cancelled);
        task.handle.destroy();
    }
}

TEST_CASE("abandon racing completion: resumed or destroyable, never both", "[coroutine][unit][cancel][race]")
{
    for (int i = 0; i < 1000; ++i)
    {
        Observed observed;
        Callback pending;
        AwaitCancellation cancellation;
        auto task = awaitOnce(
            TestAwaiter([&](Callback callback) { pending = std::move(callback); }).cancelWith(cancellation),
            observed);
        std::atomic<bool> go{false};
        std::thread completer([&] {
            while (!go)
                std::this_thread::yield();
            pending(successful());
        });
        go = true;
        const bool abandoned = cancellation.abandon();
        if (abandoned)
            task.handle.destroy();  // while completion may still be running
        completer.join();
        REQUIRE(observed.resumed == (abandoned ? 0 : 1));
        if (!abandoned)
            task.handle.destroy();
        REQUIRE(observed.frameDestroyed == 1);
    }
}

// ---------------------------------------------------------------------------
// Real queries
// ---------------------------------------------------------------------------
namespace {

struct Database
{
    Database()
    {
        OvenConfig config;
        auto db = oven_test::sqlite("main");
        db.connections = 1;
        config.databases.push_back(db);
        config.routing.defaultDatabase = "main";
        config.routing.tables.push_back({"t", "main", "", ""});
        oven.initialize(config);
        context = oven.context();
        handle = context.database("main");
        handle.executeSync({"CREATE TABLE t (id INTEGER PRIMARY KEY, s TEXT)", {}});
    }
    ~Database()
    {
        unblock();
        oven.shutdown();
    }

    /// Occupies the connection's I/O thread until unblock().
    void block()
    {
        auto entered = std::make_shared<oven_test::Latch>();
        handle.execute({"SELECT 1", {}}, [entered, release = mRelease](LazyOrm::Result) {
            entered->open();
            release->wait(std::chrono::seconds(30));
        });
        REQUIRE(entered->wait());
    }
    void unblock()
    {
        mRelease->open();
    }
    bool idle()
    {
        return oven_test::waitUntil([&] { return oven.activeOperations() == 0; });
    }

    Oven oven;
    OvenContext context;
    sql::Database handle{OvenContext{}, ""};

  private:
    std::shared_ptr<oven_test::Latch> mRelease = std::make_shared<oven_test::Latch>();
};

Owned awaitStatement(sql::Database db, std::string sqlText, Observed &observed, AwaitCancellation cancellation)
{
    FrameProbe probe{observed};
    observed.result = co_await db.executeCoro({std::move(sqlText), {}}).cancelWith(cancellation);
    observed.thread = std::this_thread::get_id();
    ++observed.resumed;
    observed.done.open();
}

}  // namespace

TEST_CASE("statement: destroy a coroutine while its operation is pending", "[coroutine][sqlite][lifetime]")
{
    Database f;
    f.block();
    Observed observed;
    AwaitCancellation cancellation;
    auto task = awaitStatement(f.handle, "INSERT INTO t (s) VALUES ('kept')", observed, cancellation);
    REQUIRE(cancellation.abandon());
    task.handle.destroy();
    CHECK(f.oven.activeOperations() == 2);  // lease held until the operation ends
    f.unblock();
    REQUIRE(f.idle());
    CHECK(observed.resumed == 0);
    CHECK(f.handle.executeSync({"SELECT s FROM t", {}}).size() == 1);  // it did run
}

TEST_CASE("statement: database failure arrives in the Result", "[coroutine][sqlite][errors]")
{
    Database f;
    Observed observed;
    auto task = awaitStatement(f.handle, "SELECT * FROM missing", observed, {});
    REQUIRE(observed.done.wait());
    CHECK(observed.result.queryState() == LazyOrm::QueryFailed);
    CHECK(sql::failureCode(observed.result) == ErrorCode::DatabaseError);
    REQUIRE(f.idle());
    task.handle.destroy();
}

TEST_CASE("statement: shutdown while a coroutine is suspended", "[coroutine][sqlite][shutdown]")
{
    Database f;
    f.block();
    Observed observed;
    auto task = awaitStatement(f.handle, "SELECT 2", observed, {});
    CHECK(f.oven.shutdown(std::chrono::milliseconds(20)) == ShutdownStatus::TimedOut);
    CHECK(observed.resumed == 0);
    f.unblock();
    CHECK(f.oven.shutdown() == ShutdownStatus::Completed);
    // A completed shutdown means the coroutine has already been resumed.
    CHECK(observed.resumed == 1);
    CHECK(observed.result.queryState() == LazyOrm::QuerySuccess);
    task.handle.destroy();
}

#if OVEN_HAS_LAZYORM
namespace {

LazyOrm::LazyOrm selectS(const OvenContext &context)
{
    LazyOrm::LazyOrm query(context);
    query[LazyOrm::SELECT] = "t";
    query << "s";
    return query;
}

Owned awaitQuery(LazyOrm::LazyOrm &query, Observed &observed, AwaitCancellation cancellation)
{
    FrameProbe probe{observed};
    observed.result = co_await query.run().cancelWith(cancellation);
    ++observed.resumed;
    observed.done.open();
}

}  // namespace

TEST_CASE("query: abandon and destroy while pending keeps the object busy", "[coroutine][lazyorm][lifetime]")
{
    Database f;
    f.block();
    auto query = selectS(f.context);
    Observed observed;
    AwaitCancellation cancellation;
    auto task = awaitQuery(query, observed, cancellation);
    REQUIRE(cancellation.abandon());
    task.handle.destroy();
    CHECK(query.isRunning());  // cancelling the await does not cancel the query
    f.unblock();
    REQUIRE(f.idle());
    CHECK_FALSE(query.isRunning());
    CHECK(observed.resumed == 0);
}

TEST_CASE("query: cancel while pending", "[coroutine][lazyorm][cancel]")
{
    Database f;
    f.block();
    auto query = selectS(f.context);
    Observed observed;
    AwaitCancellation cancellation;
    auto task = awaitQuery(query, observed, cancellation);
    CHECK(cancellation.cancel());
    CHECK(observed.resumed == 1);
    CHECK(aborted(observed.result));
    CHECK(query.isRunning());
    f.unblock();
    REQUIRE(f.idle());
    CHECK_FALSE(query.isRunning());
    CHECK(observed.resumed == 1);
    task.handle.destroy();
}

TEST_CASE("query: modify, copy or destroy the object while it is awaited", "[coroutine][lazyorm][lifetime]")
{
    Database f;
    f.handle.executeSync({"INSERT INTO t (s) VALUES ('value')", {}});
    f.block();
    auto query = std::make_unique<LazyOrm::LazyOrm>(selectS(f.context));
    Observed original;
    auto first = awaitQuery(*query, original, {});

    LazyOrm::LazyOrm copy(*query);  // runs while the original is running
    CHECK(query->isRunning());
    CHECK_FALSE(copy.isRunning());
    Observed copied;
    auto second = awaitQuery(copy, copied, {});

    (*query)[LazyOrm::SELECT] = "nowhere";
    query.reset();
    f.unblock();
    REQUIRE(original.done.wait());
    REQUIRE(copied.done.wait());
    CHECK(original.result.size() == 1);
    CHECK(original.result[0]["s"].toString() == "value");
    CHECK(copied.result[0]["s"].toString() == "value");
    REQUIRE(f.idle());
    first.handle.destroy();
    second.handle.destroy();
}

TEST_CASE("query: submission rejection and database failure through co_await", "[coroutine][lazyorm][errors]")
{
    Database f;
    int rejected = 0;
    oven_test::Latch done;
    auto run = [&]() -> oven_test::Detached {
        LazyOrm::MariadbLazy wrongDbms(f.context);
        wrongDbms[LazyOrm::SELECT] = "t";
        wrongDbms << "s";
        try
        {
            co_await wrongDbms.run();
        }
        catch (const Error &error)
        {
            rejected += error.code() == ErrorCode::DbmsMismatch;
        }
        LazyOrm::LazyOrm broken(f.context);
        broken[LazyOrm::RAW_QUERY] = "SELECT * FROM missing";
        LazyOrm::Result result = co_await broken.run();
        rejected += sql::failureCode(result) == ErrorCode::DatabaseError;
        done.open();
    };
    run();
    REQUIRE(done.wait());
    CHECK(rejected == 2);
}

TEST_CASE("query: many coroutines, each repeating its own object", "[coroutine][lazyorm][concurrency]")
{
    Database f;
    f.handle.executeSync({"INSERT INTO t (s) VALUES ('value')", {}});
    constexpr int kThreads = 8, kCoroutines = 8, kRepeats = 10;
    std::atomic<int> succeeded{0};
    std::atomic<int> finished{0};
    auto run = [&]() -> oven_test::Detached {
        auto query = selectS(f.context);
        for (int i = 0; i < kRepeats; ++i)
        {
            LazyOrm::Result result = co_await query.run();
            succeeded += result.size() == 1;
        }
        ++finished;
    };
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t)
        threads.emplace_back([&] {
            for (int i = 0; i < kCoroutines; ++i)
                run();
        });
    for (auto &thread : threads)
        thread.join();
    REQUIRE(oven_test::waitUntil([&] { return finished == kThreads * kCoroutines; },
                                 std::chrono::seconds(60)));
    CHECK(succeeded == kThreads * kCoroutines * kRepeats);
}
#endif
