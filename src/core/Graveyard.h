#pragma once

#include <memory>
#include <mutex>
#include <vector>

namespace oven {
namespace detail {

/// Deferred destruction of upstream clients.
///
/// Upstream DbClient/RedisClient objects own their event-loop threads and
/// join them in their destructor. Destroying one from one of its own loop
/// threads would join the calling thread (std::system_error -> terminate).
/// The last reference to a retired client can be dropped by a completion
/// running on such a thread (e.g. after a configuration replacement), so
/// releases happening on any Trantor loop thread are parked here and
/// destroyed later from an application thread (applyConfiguration,
/// shutdown).
class Graveyard
{
  public:
    /// Destroys `resource` now, unless the calling thread is an event-loop
    /// thread; then it is parked until collect().
    void retire(std::shared_ptr<void> resource) noexcept;

    /// Destroys parked resources on the calling thread. Must not be called
    /// from an event-loop thread (it is a no-op there).
    void collect() noexcept;

    std::size_t parked() const;

    static bool onEventLoopThread() noexcept;

  private:
    mutable std::mutex mMutex;
    std::vector<std::shared_ptr<void>> mParked;
};

}  // namespace detail
}  // namespace oven
