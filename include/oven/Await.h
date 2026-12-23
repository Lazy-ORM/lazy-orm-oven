#pragma once

// Coroutine support shared by every Oven awaiter (C++20).
//
// Ownership contract
// ------------------
// Oven never owns a coroutine frame: a std::coroutine_handle<> gives no
// ownership. The state of a pending co_await is shared between the awaiter
// (which lives in the frame) and the completion callback (which does not
// touch the awaiter or the frame), and Oven resumes the coroutine at most
// once.
//
//  - A coroutine suspended in an Oven co_await must not be destroyed while its
//    operation can still complete concurrently: completion resumes it on an
//    I/O thread, and destroy() racing resume() is undefined behaviour that no
//    library can prevent.
//  - To destroy it safely, pass an AwaitCancellation to the co_await and call
//    abandon(). Only if it returns true may you call destroy().
//  - Destroying a suspended coroutine when completion cannot run concurrently
//    is detected (the awaiter's destructor) and the late completion is
//    dropped.
//
// Neither cancel() nor abandon() stops the database operation. It keeps its
// connection, execution lease and query-object slot until it really finishes,
// and shutdown() still waits for it.
//
// Resumption: a coroutine is resumed on the I/O thread that completed the
// operation. If the operation completes before await_suspend() has returned,
// the coroutine is not suspended and continues on the submitting thread.

#include <oven/Error.h>
#include <oven/Features.h>

#if OVEN_HAS_COROUTINES

#include <coroutine>
#include <exception>
#include <memory>
#include <mutex>
#include <utility>

namespace oven {

class AwaitCancellation;

namespace detail {

/// State machine of one co_await.
///
///   Idle -> Submitting -> Suspended -> Finished
///                    \-> Finished (completed/cancelled during submission)
///                        Suspended -> Abandoned
///
/// Every transition happens under mMutex; the coroutine is resumed outside it,
/// by the single caller that moved Suspended -> Finished.
class AwaitCore
{
  public:
    AwaitCore() = default;
    AwaitCore(const AwaitCore &) = delete;
    AwaitCore &operator=(const AwaitCore &) = delete;

    void begin(std::coroutine_handle<> handle) noexcept
    {
        std::lock_guard<std::mutex> lock(mMutex);
        mHandle = handle;
        mPhase = Phase::Submitting;
    }

    /// Called once submission returned normally. True: stay suspended.
    /// False: the outcome is already there, continue the coroutine now.
    bool suspend() noexcept
    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (mPhase != Phase::Submitting)
            return false;
        mPhase = Phase::Suspended;
        return true;
    }

    /// Submission failed: nothing may resume the coroutine any more (the
    /// exception does).
    void fail() noexcept
    {
        std::lock_guard<std::mutex> lock(mMutex);
        mPhase = Phase::Finished;
    }

    /// Stores an outcome and resumes the coroutine if it is suspended. Only
    /// the first outcome counts; returns whether this call provided it.
    template <class Store>
    bool finish(Store &&store)
    {
        std::coroutine_handle<> resume;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            if (mPhase != Phase::Submitting && mPhase != Phase::Suspended)
                return false;
            store();
            if (mPhase == Phase::Suspended)
                resume = mHandle;
            mPhase = Phase::Finished;
        }
        if (resume)
            resume.resume();
        return true;
    }

    bool abandon() noexcept
    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (mPhase != Phase::Suspended)
            return false;
        mPhase = Phase::Abandoned;
        return true;
    }

    virtual bool cancel() = 0;

  protected:
    ~AwaitCore() = default;

  private:
    enum class Phase
    {
        Idle,
        Submitting,
        Suspended,
        Finished,
        Abandoned
    };

    std::mutex mMutex;
    Phase mPhase = Phase::Idle;
    std::coroutine_handle<> mHandle;
};

}  // namespace detail

/// Cancels or abandons a pending co_await. Copies refer to the same request.
///
///     oven::AwaitCancellation cancellation;
///     auto r = co_await query.run().cancelWith(cancellation);
///
/// The request is sticky: after cancel() or abandon(), a later co_await using
/// this object completes at once as cancelled, without submitting anything.
/// Use one object per coroutine: at most one co_await may be pending on it.
class AwaitCancellation
{
  public:
    AwaitCancellation() : mShared(std::make_shared<Shared>())
    {
    }

    /// Ends the pending co_await now with ErrorCode::OperationAborted,
    /// resuming the coroutine on the calling thread (on the submitting thread
    /// if submission has not returned yet). True if this call decided the
    /// outcome; false if there was no pending co_await or it had completed.
    bool cancel()
    {
        auto pending = request();
        return pending && pending->cancel();
    }

    /// Claims the pending co_await so that Oven never resumes the coroutine.
    /// True: it is suspended and now yours to destroy(). False: do not destroy
    /// it (it is running, being resumed, or not awaiting through this object).
    bool abandon()
    {
        auto pending = request();
        return pending && pending->abandon();
    }

    bool requested() const
    {
        std::lock_guard<std::mutex> lock(mShared->mutex);
        return mShared->requested;
    }

    /// Internal, used by awaiters. False if already requested.
    bool attach(const std::shared_ptr<detail::AwaitCore> &pending)
    {
        std::lock_guard<std::mutex> lock(mShared->mutex);
        if (mShared->requested)
            return false;
        mShared->pending = pending;
        return true;
    }

    /// Internal, used by awaiters.
    bool busy() const
    {
        std::lock_guard<std::mutex> lock(mShared->mutex);
        return !mShared->pending.expired();
    }

    /// Internal, used by awaiters.
    void detach(const detail::AwaitCore *finished)
    {
        std::lock_guard<std::mutex> lock(mShared->mutex);
        if (mShared->pending.lock().get() == finished)
            mShared->pending.reset();
    }

  private:
    struct Shared
    {
        std::mutex mutex;
        bool requested = false;
        std::weak_ptr<detail::AwaitCore> pending;
    };

    std::shared_ptr<detail::AwaitCore> request()
    {
        std::lock_guard<std::mutex> lock(mShared->mutex);
        mShared->requested = true;
        return mShared->pending.lock();
    }

    std::shared_ptr<Shared> mShared;
};

namespace detail {

/// State plus outcome. `Cancelled` is a stateless functor filling the outcome
/// of a cancelled co_await.
template <class T, class Cancelled>
class AwaitState final : public AwaitCore
{
  public:
    T value{};
    std::exception_ptr error;

    void complete(T result)
    {
        this->finish([&] { value = std::move(result); });
    }
    void completeError(std::exception_ptr failure)
    {
        this->finish([&] { error = std::move(failure); });
    }
    bool cancel() override
    {
        return this->finish([&] { Cancelled{}(value, error); });
    }
};

/// Common part of every awaiter. `await_suspend` of the derived class calls
/// suspendOn() with a function that submits the operation and hands it the
/// shared state; that function must capture only the state in callbacks,
/// never the awaiter.
template <class T, class Cancelled>
class [[nodiscard]] AwaiterBase
{
  public:
    using State = AwaitState<T, Cancelled>;

    AwaiterBase() : mState(std::make_shared<State>())
    {
    }
    AwaiterBase(AwaiterBase &&) noexcept = default;
    AwaiterBase &operator=(AwaiterBase &&) = delete;

    ~AwaiterBase()
    {
        if (!mState)
            return;  // moved from
        // Destroyed while suspended (see the ownership contract): make sure a
        // later completion does not touch the frame.
        mState->abandon();
        if (mCancellation)
            mCancellation->detach(mState.get());
    }

    bool await_ready() const noexcept
    {
        return false;
    }

    T await_resume()
    {
        if (mState->error)
            std::rethrow_exception(mState->error);
        return std::move(mState->value);
    }

  protected:
    void setCancellation(AwaitCancellation cancellation)
    {
        mCancellation = std::make_unique<AwaitCancellation>(std::move(cancellation));
    }

    template <class Submit>
    bool suspendOn(std::coroutine_handle<> handle, Submit &&submit)
    {
        // Keeps the state alive even if the coroutine (and *this with it) is
        // gone before this function returns.
        const std::shared_ptr<State> state = mState;
        if (mCancellation && mCancellation->busy())
            throw Error(ErrorCode::InvalidQuery,
                        "this AwaitCancellation already has a pending co_await");
        state->begin(handle);
        if (mCancellation && !mCancellation->attach(state))
        {
            state->cancel();  // requested earlier: do not submit
            return false;
        }
        try
        {
            submit(state);
        }
        catch (...)
        {
            state->fail();
            throw;
        }
        // Until this call, nothing resumes the coroutine, so *this was valid
        // throughout submission. Do not touch it afterwards.
        return state->suspend();
    }

  private:
    std::shared_ptr<State> mState;
    std::unique_ptr<AwaitCancellation> mCancellation;
};

}  // namespace detail
}  // namespace oven

#endif  // OVEN_HAS_COROUTINES
