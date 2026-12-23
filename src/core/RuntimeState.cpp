#include "core/RuntimeState.h"

#include <oven/Error.h>

#include "sql/DatabaseManager.h"
#include "sql/SqlDatabase.h"

#if OVEN_HAS_REDIS
#include "redis/RedisInstance.h"
#include "redis/RedisManager.h"
#endif

#include <utility>

namespace oven {
namespace detail {

RuntimeState::RuntimeState(std::uint64_t generation)
    : mGeneration(generation), mGraveyard(std::make_shared<Graveyard>())
{
    auto empty = std::make_shared<Topology>();
    empty->databases = std::make_shared<DatabaseSet>();
    empty->redis = std::make_shared<RedisSet>();
    mTopology.store(std::move(empty));
}

RuntimeState::~RuntimeState()
{
    // Normally teardown() already ran. If initialization failed half-way the
    // destructor may still own clients; it runs on the thread that created
    // them (never an event-loop thread), so releasing them here is safe.
    mTopology.store(nullptr);
    mGraveyard->collect();
}

void RuntimeState::configure(OvenConfig config)
{
    requireValid(config);

    // Router first: pure, may throw, touches nothing.
    DatabaseRouter router = DatabaseRouter::fromConfig(config);

    const auto current = topology();
    auto next = std::make_shared<Topology>();

    // Prepare clients. Unchanged entries reuse the current instance (and so
    // its connection pool); new or changed entries get fresh clients. If any
    // creation throws, the partially prepared sets are dropped here and the
    // active topology is untouched.
    sql::detail::DatabaseManager databases(mGraveyard);
    next->databases = databases.prepare(config.databases, current ? current->databases.get() : nullptr);
#if OVEN_HAS_REDIS
    redis::detail::RedisManager redisManager(mGraveyard);
    next->redis = redisManager.prepare(config.redis, current ? current->redis.get() : nullptr);
#else
    if (!config.redis.empty())
        throw Error(ErrorCode::DriverUnavailable,
                    "Redis is configured but this build has no Redis module (OVEN_WITH_REDIS=OFF)");
    next->redis = std::make_shared<RedisSet>();
#endif
    next->router = std::move(router);
    next->config = std::move(config);

    // Publish. From here on new operations see the new topology; operations
    // already admitted keep the instances they hold. Instances no longer
    // referenced by any topology are destroyed when their last in-flight
    // operation releases them (via the graveyard if that happens on an
    // event-loop thread).
    mTopology.store(std::shared_ptr<const Topology>(std::move(next)), std::memory_order_release);
    mGraveyard->collect();
}

void RuntimeState::teardown() noexcept
{
#if OVEN_HAS_REDIS
    // 1. Pub/Sub subscribers: stop message delivery and drop their
    //    connections before the clients that own them.
    std::vector<std::weak_ptr<redis::detail::SubscriberState>> subscribers;
    {
        std::lock_guard<std::mutex> lock(mSubscribersMutex);
        subscribers.swap(mSubscribers);
    }
    for (auto &weak : subscribers)
        if (auto subscriber = weak.lock())
            subscriber->close();
#endif

    auto topology = mTopology.exchange(nullptr);
    if (topology)
    {
#if OVEN_HAS_REDIS
        // 2. Redis clients.
        if (topology->redis)
            redis::detail::RedisManager::close(*topology->redis);
#endif
        // 3. SQL clients (connection pools and their event loops).
        if (topology->databases)
            sql::detail::DatabaseManager::close(*topology->databases);
        topology.reset();
    }
    // 4. Anything parked by event-loop threads.
    mGraveyard->collect();
}

#if OVEN_HAS_REDIS
void RuntimeState::registerSubscriber(
    const std::shared_ptr<redis::detail::SubscriberState> &subscriber)
{
    std::lock_guard<std::mutex> lock(mSubscribersMutex);
    // Opportunistically forget closed subscribers.
    std::erase_if(mSubscribers, [](const auto &weak) { return weak.expired(); });
    mSubscribers.push_back(subscriber);
}
#endif

ExecutionLease ExecutionLease::acquire(std::shared_ptr<RuntimeState> runtime)
{
    if (!runtime || !runtime->gate().tryEnter())
        throw Error(ErrorCode::ShuttingDown,
                    "the Oven runtime is shutting down and accepts no new operations");
    return ExecutionLease(std::move(runtime));
}

ExecutionLease ExecutionLease::nested(std::shared_ptr<RuntimeState> runtime) noexcept
{
    runtime->gate().enterNested();
    return ExecutionLease(std::move(runtime));
}

void ExecutionLease::release() noexcept
{
    if (mRuntime)
    {
        // Keep the runtime alive across leave(): leave() may notify the
        // shutdown waiter, which must still find the gate's mutex alive.
        auto runtime = std::move(mRuntime);
        runtime->gate().leave();
    }
}

std::shared_ptr<RuntimeState> ContextAccess::runtime(const OvenContext &context)
{
    auto runtime = context.mRuntime.lock();
    if (!runtime)
        throw Error(ErrorCode::InvalidContext,
                    context.mGeneration == 0
                        ? "the OvenContext is empty (obtain one from an initialized Oven)"
                        : "the OvenContext belongs to an Oven runtime (generation " +
                              std::to_string(context.mGeneration) + ") that has been shut down");
    return runtime;
}

ExecutionLease ContextAccess::admit(const OvenContext &context)
{
    return ExecutionLease::acquire(runtime(context));
}

OvenContext ContextAccess::make(const std::shared_ptr<RuntimeState> &runtime)
{
    return OvenContext(runtime, runtime->generation());
}

}  // namespace detail
}  // namespace oven
