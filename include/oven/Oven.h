#pragma once

#include <oven/Config.h>
#include <oven/DatabaseRouter.h>
#include <oven/Error.h>
#include <oven/OvenContext.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace oven {

namespace detail {
class RuntimeState;
}

enum class ShutdownStatus
{
    Completed,   ///< all accepted operations finished; resources released
    TimedOut,    ///< accepted operations still running; nothing released.
                 ///< The runtime keeps rejecting new work; call shutdown() again.
    NotRunning   ///< the Oven was not initialized
};

/// Owner of Oven's runtime infrastructure (databases, Redis clients, routing,
/// event loops of the upstream clients).
///
/// The application owns the Oven object; it is not a global singleton. Any
/// number of Oven objects may exist, but at most one can be *active* in a
/// process at a time. After a completed shutdown another Oven (or the same
/// one) may initialize again; this creates a completely new runtime
/// generation.
///
/// Thread safety: all members may be called concurrently. Lifecycle calls
/// (initialize, applyConfiguration, shutdown) are serialized internally and
/// must not be made from inside an Oven completion callback
/// (Error(CallFromCallback)). The destructor performs shutdown() with no
/// timeout and must not run inside an Oven callback.
class Oven
{
  public:
    Oven() noexcept;
    ~Oven();

    Oven(const Oven &) = delete;
    Oven &operator=(const Oven &) = delete;
    Oven(Oven &&) = delete;
    Oven &operator=(Oven &&) = delete;

    /// Validates `config`, claims the process-wide active slot and builds a
    /// new runtime. On failure nothing stays active and the call may be
    /// retried. Throws Error.
    void initialize(OvenConfig config);

    /// True between a successful initialize() and a completed shutdown().
    bool isActive() const noexcept;

    /// Context for the current runtime generation. Throws
    /// Error(NotInitialized) when not active, Error(ShuttingDown) while
    /// draining.
    OvenContext context() const;

    /// Replaces the configuration of the running Oven. The new configuration
    /// is validated and fully prepared (clients created, router built)
    /// before it becomes visible; on any failure the active configuration is
    /// unchanged. Operations already accepted keep using the database
    /// instances they were admitted with; unchanged database entries keep
    /// their clients and connection pools.
    void applyConfiguration(OvenConfig config);

    /// Copy of the active configuration. Throws Error(NotInitialized).
    OvenConfig configuration() const;

    /// Copy of the active router. Throws Error(NotInitialized).
    DatabaseRouter router() const;

    /// Stops accepting operations, waits for all accepted operations to
    /// finish (their callbacks included), then releases Redis subscribers,
    /// Redis clients and SQL clients in that order, invalidates all contexts
    /// and frees the process-wide active slot.
    ShutdownStatus shutdown();
    ShutdownStatus shutdown(std::chrono::milliseconds drainTimeout);

    /// Number of operations admitted and not yet finished (diagnostics).
    std::uint64_t activeOperations() const noexcept;

    /// Generation of the current runtime (0 when inactive).
    std::uint64_t generation() const noexcept;

    /// True if any Oven object is active in this process.
    static bool anyActive() noexcept;

  private:
    ShutdownStatus shutdownImpl(std::optional<std::chrono::milliseconds> timeout);
    std::shared_ptr<detail::RuntimeState> runtime() const;

    mutable std::mutex mLifecycleMutex;
    std::shared_ptr<detail::RuntimeState> mRuntime;
};

}  // namespace oven
