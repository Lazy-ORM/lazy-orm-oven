#include <oven/Oven.h>

#include "core/CallbackScope.h"
#include "core/RuntimeState.h"

#include <atomic>
#include <cstdio>
#include <exception>

namespace oven {

namespace {

/// The process-wide active slot. Holds the Oven that currently owns a
/// runtime (initialized, or draining after a timed-out shutdown).
std::atomic<const Oven *> gActiveOven{nullptr};

/// Monotonic runtime generation counter (0 is reserved for "no runtime").
std::atomic<std::uint64_t> gNextGeneration{1};

}  // namespace

Oven::Oven() noexcept = default;

Oven::~Oven()
{
    if (detail::CallbackScope::active() && runtime())
    {
        // Waiting would deadlock on the callback that is destroying us.
        std::fputs("lazy-orm-oven: fatal: an active Oven was destroyed from inside one of "
                   "its own callbacks\n",
                   stderr);
        std::terminate();
    }
    shutdownImpl(std::nullopt);
}

void Oven::initialize(OvenConfig config)
{
    detail::rejectInsideCallback("Oven::initialize");
    std::lock_guard<std::mutex> lock(mLifecycleMutex);

    if (mRuntime)
        throw Error(ErrorCode::AlreadyInitialized,
                    mRuntime->gate().isOpen()
                        ? "this Oven is already initialized"
                        : "this Oven is still shutting down; call shutdown() until it completes");

    const Oven *expected = nullptr;
    if (!gActiveOven.compare_exchange_strong(expected, this, std::memory_order_acq_rel))
        throw Error(ErrorCode::AnotherOvenActive,
                    "another Oven is active in this process; only one may be active at a time");

    try
    {
        auto runtime = std::make_shared<detail::RuntimeState>(
            gNextGeneration.fetch_add(1, std::memory_order_relaxed));
        runtime->configure(std::move(config));
        mRuntime = std::move(runtime);
    }
    catch (...)
    {
        // Nothing stays active; the partially built runtime (if any) has
        // already been destroyed on this thread by unwinding.
        gActiveOven.store(nullptr, std::memory_order_release);
        throw;
    }
}

bool Oven::isActive() const noexcept
{
    std::lock_guard<std::mutex> lock(mLifecycleMutex);
    return static_cast<bool>(mRuntime);
}

std::shared_ptr<detail::RuntimeState> Oven::runtime() const
{
    std::lock_guard<std::mutex> lock(mLifecycleMutex);
    return mRuntime;
}

OvenContext Oven::context() const
{
    auto runtime = this->runtime();
    if (!runtime)
        throw Error(ErrorCode::NotInitialized, "Oven::context() requires a successful initialize()");
    if (!runtime->gate().isOpen())
        throw Error(ErrorCode::ShuttingDown, "the Oven is shutting down");
    return detail::ContextAccess::make(runtime);
}

void Oven::applyConfiguration(OvenConfig config)
{
    detail::rejectInsideCallback("Oven::applyConfiguration");
    std::lock_guard<std::mutex> lock(mLifecycleMutex);
    if (!mRuntime)
        throw Error(ErrorCode::NotInitialized, "Oven::applyConfiguration() requires an active Oven");
    if (!mRuntime->gate().isOpen())
        throw Error(ErrorCode::ShuttingDown, "the Oven is shutting down");
    mRuntime->configure(std::move(config));
}

OvenConfig Oven::configuration() const
{
    auto runtime = this->runtime();
    if (!runtime)
        throw Error(ErrorCode::NotInitialized, "the Oven is not initialized");
    return runtime->topology()->config;
}

DatabaseRouter Oven::router() const
{
    auto runtime = this->runtime();
    if (!runtime)
        throw Error(ErrorCode::NotInitialized, "the Oven is not initialized");
    return runtime->topology()->router;
}

ShutdownStatus Oven::shutdown()
{
    detail::rejectInsideCallback("Oven::shutdown");
    return shutdownImpl(std::nullopt);
}

ShutdownStatus Oven::shutdown(std::chrono::milliseconds drainTimeout)
{
    detail::rejectInsideCallback("Oven::shutdown");
    return shutdownImpl(drainTimeout);
}

ShutdownStatus Oven::shutdownImpl(std::optional<std::chrono::milliseconds> timeout)
{
    std::unique_lock<std::mutex> lock(mLifecycleMutex);
    if (!mRuntime)
        return ShutdownStatus::NotRunning;
    const auto runtime = mRuntime;

    // 1. Stop admission. Every context of this generation now fails to
    //    submit; Oven::context() refuses to hand out new ones.
    runtime->gate().close();

    // 2. Let accepted operations finish, callbacks included. Resources are
    //    never released while an operation can still use them. The lifecycle
    //    mutex is not held while waiting: running callbacks may still call
    //    Oven's accessors (context(), isActive(), ...), which lock it.
    lock.unlock();
    if (!runtime->gate().waitUntilDrained(timeout))
        return ShutdownStatus::TimedOut;
    lock.lock();
    if (mRuntime != runtime)
        return ShutdownStatus::Completed;  // a concurrent shutdown() finished it

    // 3. Release resources in a fixed order (subscribers, Redis, SQL). No
    //    callback can run any more: the gate is closed and drained.
    runtime->teardown();

    // 4. Drop the runtime: weak_ptrs in contexts expire (unless a lease's
    //    final release is still unwinding on another thread, which only
    //    delays the free of an already torn-down, closed runtime).
    mRuntime.reset();

    // 5. Allow another Oven (or this one) to initialize.
    gActiveOven.store(nullptr, std::memory_order_release);
    return ShutdownStatus::Completed;
}

std::uint64_t Oven::activeOperations() const noexcept
{
    std::lock_guard<std::mutex> lock(mLifecycleMutex);
    return mRuntime ? mRuntime->gate().active() : 0;
}

std::uint64_t Oven::generation() const noexcept
{
    std::lock_guard<std::mutex> lock(mLifecycleMutex);
    return mRuntime ? mRuntime->generation() : 0;
}

bool Oven::anyActive() noexcept
{
    return gActiveOven.load(std::memory_order_acquire) != nullptr;
}

}  // namespace oven
