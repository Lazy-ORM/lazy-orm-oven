// Redis module integration tests. Require a Redis server:
//   OVEN_TEST_REDIS="host:port"   (uses logical database 15, keys "oven:test:*")
// Skipped when the variable is not set.

#include <oven/Oven.h>
#include <oven/redis/RedisClient.h>

#include "support/TestSupport.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <future>
#include <mutex>
#include <vector>

using namespace oven;

namespace {

struct Fixture
{
    Fixture()
    {
        auto server = oven_test::serverFromEnv("OVEN_TEST_REDIS");
        if (!server)
            SKIP("OVEN_TEST_REDIS is not set");
        RedisConfig redis;
        redis.name = "cache";
        redis.host = server->host;
        redis.port = server->port ? server->port : 6379;
        redis.database = 15;
        redis.commandTimeoutSeconds = 5.0;
        OvenConfig config;  // Redis only: no SQL database, no LazyOrm
        config.redis.push_back(redis);
        oven.initialize(config);
        client = oven.context().redis("cache");
    }
    ~Fixture()
    {
        if (oven.isActive())
        {
            try
            {
                client.executeSync({"DEL", "oven:test:a", "oven:test:b", "oven:test:n"});
            }
            catch (...)
            {
            }
            oven.shutdown();
        }
    }

    Oven oven;
    redis::Client client{OvenContext{}, ""};
};

}  // namespace

TEST_CASE("binary-safe commands, sync and async", "[redis]")
{
    Fixture f;
    // Spaces, NUL and printf directives must not be interpreted.
    const std::string value("hello %s %b\0world", 17);
    CHECK(f.client.executeSync({"SET", "oven:test:a", value}).asString() == "OK");
    auto reply = f.client.executeSync({"GET", "oven:test:a"});
    CHECK(reply.type() == redis::ReplyType::String);
    CHECK(reply.asString() == value);

    std::promise<redis::Reply> missing;
    f.client.execute(
        {"GET", "oven:test:missing"}, [&](redis::Reply r) { missing.set_value(std::move(r)); },
        [&](const Error &e) { missing.set_exception(std::make_exception_ptr(e)); });
    CHECK(missing.get_future().get().isNil());

    CHECK(f.client.executeSync({"INCRBY", "oven:test:n", "41"}).asInteger() == 41);
}

TEST_CASE("Redis errors are delivered as oven::Error", "[redis][errors]")
{
    Fixture f;
    f.client.executeSync({"SET", "oven:test:a", "not a number"});
    try
    {
        f.client.executeSync({"INCR", "oven:test:a"});
        FAIL("expected an error");
    }
    catch (const Error &e)
    {
        CHECK(e.code() == ErrorCode::RedisError);
    }
    try
    {
        f.client.execute({}, [](redis::Reply) {}, [](const Error &) {});
        FAIL("expected InvalidQuery");
    }
    catch (const Error &e)
    {
        CHECK(e.code() == ErrorCode::InvalidQuery);
    }
}

TEST_CASE("coroutine commands", "[redis][coroutine]")
{
    Fixture f;
    std::promise<std::string> outcome;
    auto task = [&]() -> oven_test::Detached {
        try
        {
            co_await f.client.executeCoro({"SET", "oven:test:b", "co"});
            auto reply = co_await f.client.executeCoro({"GET", "oven:test:b"});
            outcome.set_value(reply.asString());
        }
        catch (const Error &e)
        {
            outcome.set_value(std::string("error: ") + e.what());
        }
    };
    task();
    CHECK(outcome.get_future().get() == "co");
}

TEST_CASE("cancel a pending coroutine command", "[redis][coroutine][cancel]")
{
    Fixture f;
    AwaitCancellation cancellation;
    std::atomic<int> resumed{0};
    std::promise<ErrorCode> outcome;
    auto task = [&]() -> oven_test::Detached {
        try
        {
            // Blocks server-side long enough to still be pending at cancel().
            co_await f.client.executeCoro({"BLPOP", "oven:test:empty", "1"}).cancelWith(cancellation);
            outcome.set_value(ErrorCode::Internal);
        }
        catch (const Error &e)
        {
            outcome.set_value(e.code());
        }
        ++resumed;
    };
    task();
    CHECK(cancellation.cancel());
    CHECK(outcome.get_future().get() == ErrorCode::OperationAborted);
    REQUIRE(oven_test::waitUntil([&] { return f.oven.activeOperations() == 0; }));
    CHECK(resumed == 1);
}

TEST_CASE("MULTI/EXEC transactions", "[redis][transaction]")
{
    Fixture f;
    std::promise<redis::Reply> executed;
    f.client.beginTransaction(
        [&](redis::Transaction tx) {
            tx.queue({"SET", "oven:test:n", "10"}, [](redis::Reply) {}, [](const Error &) {});
            tx.queue({"INCRBY", "oven:test:n", "5"}, [](redis::Reply) {}, [](const Error &) {});
            tx.execute([&](redis::Reply reply) { executed.set_value(std::move(reply)); },
                       [&](const Error &e) { executed.set_exception(std::make_exception_ptr(e)); });
        },
        [&](const Error &e) { executed.set_exception(std::make_exception_ptr(e)); });
    auto reply = executed.get_future().get();
    REQUIRE(reply.type() == redis::ReplyType::Array);
    REQUIRE(reply.asArray().size() == 2);
    CHECK(reply.asArray()[1].asInteger() == 15);
    REQUIRE(oven_test::waitUntil([&] { return f.oven.activeOperations() == 0; }));
}

TEST_CASE("Pub/Sub with channel and pattern subscriptions", "[redis][pubsub]")
{
    Fixture f;
    auto subscriber = f.client.subscriber();
    std::mutex mutex;
    std::vector<std::string> received;
    oven_test::Latch both;
    auto record = [&](const std::string &channel, const std::string &message) {
        std::lock_guard<std::mutex> lock(mutex);
        received.push_back(channel + "=" + message);
        if (received.size() == 2)
            both.open();
    };
    subscriber.subscribe("oven:test:chan", record);
    subscriber.psubscribe("oven:test:pat:*", record);

    // Subscriptions are asynchronous; publish until both are delivered.
    REQUIRE(oven_test::waitUntil([&] {
        f.client.executeSync({"PUBLISH", "oven:test:chan", "hello"});
        f.client.executeSync({"PUBLISH", "oven:test:pat:1", "world"});
        return both.wait(std::chrono::milliseconds(100));
    }));
    {
        std::lock_guard<std::mutex> lock(mutex);
        CHECK(std::find(received.begin(), received.end(), "oven:test:chan=hello") != received.end());
        CHECK(std::find(received.begin(), received.end(), "oven:test:pat:1=world") != received.end());
    }

    // Shutdown closes the subscriber; the handle then reports it.
    CHECK(f.oven.shutdown() == ShutdownStatus::Completed);
    try
    {
        subscriber.subscribe("again", record);
        FAIL("expected an error");
    }
    catch (const Error &e)
    {
        CHECK(e.code() == ErrorCode::InvalidContext);
    }
}
