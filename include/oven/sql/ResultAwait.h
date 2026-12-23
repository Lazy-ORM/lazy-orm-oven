#pragma once

// Cancellation outcome of awaiters that yield a LazyOrm::Result (C++20).

#include <oven/Await.h>

#include "Result.h"

#if OVEN_HAS_COROUTINES

#include <exception>

namespace oven {
namespace detail {

struct CancelledResult
{
    void operator()(LazyOrm::Result &value, std::exception_ptr &) const
    {
        value = LazyOrm::Result();
        value.setError("[OperationAborted] the co_await was cancelled; the operation itself keeps running");
        value.setQueryState(LazyOrm::QueryFailed);
    }
};

using ResultAwaiterBase = AwaiterBase<LazyOrm::Result, CancelledResult>;

}  // namespace detail
}  // namespace oven

#endif  // OVEN_HAS_COROUTINES
