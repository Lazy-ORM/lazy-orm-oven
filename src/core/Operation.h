#pragma once

#include "core/CallbackScope.h"
#include "core/RuntimeState.h"

#include <atomic>
#include <exception>
#include <memory>
#include <utility>

namespace oven {
namespace detail {

/// "Is this query object executing?" flag shared between a query object's
/// QueryBinding and its in-flight operation. Shared ownership lets the
/// operation clear it even if the query object was destroyed meanwhile.
struct ExecutionSlot
{
    std::atomic<bool> busy{false};

    bool tryAcquire() noexcept
    {
        return !busy.exchange(true, std::memory_order_acq_rel);
    }
    void release() noexcept
    {
        busy.store(false, std::memory_order_release);
    }
};

/// Releases an acquired slot on scope exit unless handed over.
class SlotGuard
{
  public:
    explicit SlotGuard(std::shared_ptr<ExecutionSlot> slot) noexcept : mSlot(std::move(slot))
    {
    }
    ~SlotGuard()
    {
        if (mSlot)
            mSlot->release();
    }
    SlotGuard(const SlotGuard &) = delete;
    SlotGuard &operator=(const SlotGuard &) = delete;

    std::shared_ptr<ExecutionSlot> handOver() noexcept
    {
        return std::move(mSlot);
    }

  private:
    std::shared_ptr<ExecutionSlot> mSlot;
};

/// Shared machinery of every accepted operation:
///  - exactly-once completion (first claim() wins; late or duplicate upstream
///    callbacks are ignored);
///  - the query object's slot is released *before* the user callback, so the
///    callback may run the same object again;
///  - the user callback runs inside a CallbackScope and its exceptions are
///    contained;
///  - afterwards the keep-alive (database instance, transaction, ...) is
///    dropped and only then the execution lease is released, so shutdown
///    never observes a drained gate while an operation still holds a
///    resource.
class OperationCore
{
  public:
    OperationCore(ExecutionLease lease,
                  std::shared_ptr<void> keepAlive = {},
                  std::shared_ptr<ExecutionSlot> slot = {}) noexcept
        : mLease(std::move(lease)), mKeepAlive(std::move(keepAlive)), mSlot(std::move(slot))
    {
    }

    OperationCore(const OperationCore &) = delete;
    OperationCore &operator=(const OperationCore &) = delete;

    bool done() const noexcept
    {
        return mDone.load(std::memory_order_acquire);
    }

    /// Runs `deliver` exactly once across all callers, then finishes.
    template <class Deliver>
    void complete(Deliver &&deliver) noexcept
    {
        if (mDone.exchange(true, std::memory_order_acq_rel))
            return;
        if (mSlot)
        {
            mSlot->release();
            mSlot.reset();
        }
        {
            CallbackScope scope(mLease.runtime());
            try
            {
                deliver();
            }
            catch (const std::exception &e)
            {
                reportCallbackException(e.what());
            }
            catch (...)
            {
                reportCallbackException("non-standard exception");
            }
        }
        mKeepAlive.reset();
        mLease.release();
    }

  private:
    static void reportCallbackException(const char *what) noexcept;

    std::atomic<bool> mDone{false};
    ExecutionLease mLease;
    std::shared_ptr<void> mKeepAlive;
    std::shared_ptr<ExecutionSlot> mSlot;
};

}  // namespace detail
}  // namespace oven
