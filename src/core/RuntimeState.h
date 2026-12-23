#pragma once

#include <oven/Config.h>
#include <oven/DatabaseRouter.h>
#include <oven/Features.h>
#include <oven/OvenContext.h>

#include "core/AdmissionGate.h"
#include "core/Graveyard.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace oven {

namespace sql {
namespace detail {
class SqlDatabase;
}
}  // namespace sql
namespace redis {
namespace detail {
class RedisInstance;
class SubscriberState;
}  // namespace detail
}  // namespace redis

namespace detail {

using DatabaseSet =
    std::map<std::string, std::shared_ptr<sql::detail::SqlDatabase>, std::less<>>;
using RedisSet =
    std::map<std::string, std::shared_ptr<redis::detail::RedisInstance>, std::less<>>;

/// Immutable snapshot of everything configuration-dependent. Published
/// atomically; operations load it once and keep the instances they need.
/// Routing and databases are published together so an operation never sees
/// a router that names a database missing from the database set.
struct Topology
{
    OvenConfig config;
    DatabaseRouter router;
    std::shared_ptr<const DatabaseSet> databases;
    std::shared_ptr<const RedisSet> redis;
};

/// One runtime generation. Owned by Oven (shared_ptr) and kept alive by
/// in-flight ExecutionLeases; contexts only hold weak_ptrs.
class RuntimeState
{
  public:
    explicit RuntimeState(std::uint64_t generation);
    ~RuntimeState();

    RuntimeState(const RuntimeState &) = delete;
    RuntimeState &operator=(const RuntimeState &) = delete;

    std::uint64_t generation() const noexcept
    {
        return mGeneration;
    }
    AdmissionGate &gate() noexcept
    {
        return mGate;
    }
    const std::shared_ptr<Graveyard> &graveyard() const noexcept
    {
        return mGraveyard;
    }

    std::shared_ptr<const Topology> topology() const noexcept
    {
        return mTopology.load(std::memory_order_acquire);
    }

    /// Validates, prepares (creates or reuses clients) and publishes a
    /// configuration. Strong exception guarantee: on failure the previous
    /// topology stays active. Callers serialize (Oven's lifecycle mutex).
    void configure(OvenConfig config);

    /// Releases every resource in a deterministic order. Precondition: the
    /// gate is closed and drained.
    void teardown() noexcept;

#if OVEN_HAS_REDIS
    void registerSubscriber(const std::shared_ptr<redis::detail::SubscriberState> &subscriber);
#endif

  private:
    const std::uint64_t mGeneration;
    AdmissionGate mGate;
    std::shared_ptr<Graveyard> mGraveyard;
    std::atomic<std::shared_ptr<const Topology>> mTopology;

#if OVEN_HAS_REDIS
    std::mutex mSubscribersMutex;
    std::vector<std::weak_ptr<redis::detail::SubscriberState>> mSubscribers;
#endif
};

/// RAII registration of one accepted operation. Holds a strong reference to
/// the runtime so its gate outlives the final leave(). Move-only.
class ExecutionLease
{
  public:
    ExecutionLease() noexcept = default;
    ~ExecutionLease()
    {
        release();
    }

    ExecutionLease(ExecutionLease &&other) noexcept : mRuntime(std::move(other.mRuntime))
    {
    }
    ExecutionLease &operator=(ExecutionLease &&other) noexcept
    {
        if (this != &other)
        {
            release();
            mRuntime = std::move(other.mRuntime);
        }
        return *this;
    }
    ExecutionLease(const ExecutionLease &) = delete;
    ExecutionLease &operator=(const ExecutionLease &) = delete;

    /// Admits one operation or throws Error(ShuttingDown).
    static ExecutionLease acquire(std::shared_ptr<RuntimeState> runtime);

    /// Admits a sub-operation of an operation whose lease the caller holds
    /// (see AdmissionGate::enterNested). Never fails.
    static ExecutionLease nested(std::shared_ptr<RuntimeState> runtime) noexcept;

    explicit operator bool() const noexcept
    {
        return static_cast<bool>(mRuntime);
    }
    RuntimeState *runtime() const noexcept
    {
        return mRuntime.get();
    }

    void release() noexcept;

  private:
    explicit ExecutionLease(std::shared_ptr<RuntimeState> runtime) noexcept
        : mRuntime(std::move(runtime))
    {
    }

    std::shared_ptr<RuntimeState> mRuntime;
};

/// Access to an OvenContext's runtime for internal code.
struct ContextAccess
{
    /// Locks the context or throws Error(InvalidContext).
    static std::shared_ptr<RuntimeState> runtime(const OvenContext &context);

    /// Locks the context and admits one operation (InvalidContext /
    /// ShuttingDown on failure).
    static ExecutionLease admit(const OvenContext &context);

    static OvenContext make(const std::shared_ptr<RuntimeState> &runtime);
};

}  // namespace detail
}  // namespace oven
