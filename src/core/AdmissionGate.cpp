#include "core/AdmissionGate.h"

namespace oven {
namespace detail {

bool AdmissionGate::tryEnter() noexcept
{
    // Increment first, then check: a concurrent close() either sees our
    // increment (and waits for us) or we see the closed flag (and back out).
    // Both operations are seq_cst, so one of the two must observe the other.
    mActive.fetch_add(1, std::memory_order_seq_cst);
    if (!mOpen.load(std::memory_order_seq_cst))
    {
        leave();
        return false;
    }
    return true;
}

void AdmissionGate::leave() noexcept
{
    if (mActive.fetch_sub(1, std::memory_order_seq_cst) == 1 &&
        !mOpen.load(std::memory_order_seq_cst))
    {
        std::lock_guard<std::mutex> lock(mMutex);
        mDrained.notify_all();
    }
}

void AdmissionGate::close() noexcept
{
    mOpen.store(false, std::memory_order_seq_cst);
}

bool AdmissionGate::waitUntilDrained(std::optional<std::chrono::milliseconds> timeout)
{
    std::unique_lock<std::mutex> lock(mMutex);
    auto drained = [this] { return mActive.load(std::memory_order_seq_cst) == 0; };
    if (!timeout)
    {
        mDrained.wait(lock, drained);
        return true;
    }
    return mDrained.wait_for(lock, *timeout, drained);
}

}  // namespace detail
}  // namespace oven
