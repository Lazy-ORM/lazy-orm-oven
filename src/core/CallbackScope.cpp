#include "core/CallbackScope.h"

#include <oven/Error.h>

#include <string>

namespace oven {
namespace detail {

namespace {
thread_local const RuntimeState *tCurrentRuntime = nullptr;
}

CallbackScope::CallbackScope(const RuntimeState *runtime) noexcept
    : mPrevious(tCurrentRuntime)
{
    tCurrentRuntime = runtime;
}

CallbackScope::~CallbackScope()
{
    tCurrentRuntime = mPrevious;
}

bool CallbackScope::active() noexcept
{
    return tCurrentRuntime != nullptr;
}

void rejectInsideCallback(const char *operation)
{
    if (CallbackScope::active())
    {
        throw Error(ErrorCode::CallFromCallback,
                    std::string(operation) +
                        " must not be called from inside an Oven callback "
                        "(it would wait for the callback that is calling it)");
    }
}

}  // namespace detail
}  // namespace oven
