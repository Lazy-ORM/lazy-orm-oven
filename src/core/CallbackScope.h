#pragma once

namespace oven {
namespace detail {

class RuntimeState;

/// Marks the current thread as executing a user callback delivered by Oven.
///
/// Lifecycle calls (shutdown, applyConfiguration) wait for callbacks to
/// finish and blocking calls (executeSync) wait for an upstream I/O thread;
/// both would deadlock when made from inside a callback, so they check
/// CallbackScope::active() and fail with Error(CallFromCallback) instead.
class CallbackScope
{
  public:
    explicit CallbackScope(const RuntimeState *runtime) noexcept;
    ~CallbackScope();

    CallbackScope(const CallbackScope &) = delete;
    CallbackScope &operator=(const CallbackScope &) = delete;

    /// True if the calling thread is inside any Oven callback.
    static bool active() noexcept;

  private:
    const RuntimeState *mPrevious;
};

/// Throws Error(CallFromCallback) naming `operation` when inside a callback.
void rejectInsideCallback(const char *operation);

}  // namespace detail
}  // namespace oven
