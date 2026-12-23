#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>

namespace oven {
namespace detail {

/// Admission control for one runtime generation.
///
/// Hot path (tryEnter/leave) is two atomic RMW operations and takes no lock
/// unless the gate is closed and the last operation leaves. The drain waiter
/// re-checks the counter under the mutex and the final leaver notifies under
/// the same mutex, so no wake-up can be lost.
class AdmissionGate
{
  public:
    /// Registers one operation if the gate is open.
    bool tryEnter() noexcept;

    /// Registers a sub-operation of an operation that is already admitted
    /// (e.g. a statement inside an open transaction). Allowed while
    /// draining: the parent keeps the counter above zero, so the drain
    /// cannot complete in between.
    void enterNested() noexcept
    {
        mActive.fetch_add(1, std::memory_order_seq_cst);
    }

    /// Unregisters one operation previously admitted by tryEnter().
    void leave() noexcept;

    /// Stops admission. Idempotent.
    void close() noexcept;

    bool isOpen() const noexcept
    {
        return mOpen.load(std::memory_order_seq_cst);
    }

    std::uint64_t active() const noexcept
    {
        return mActive.load(std::memory_order_seq_cst);
    }

    /// Waits until no admitted operation remains. Returns false on timeout.
    /// Only meaningful after close().
    bool waitUntilDrained(std::optional<std::chrono::milliseconds> timeout);

  private:
    std::atomic<std::uint64_t> mActive{0};
    std::atomic<bool> mOpen{true};
    std::mutex mMutex;
    std::condition_variable mDrained;
};

}  // namespace detail
}  // namespace oven
