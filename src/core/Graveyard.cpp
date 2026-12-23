#include "core/Graveyard.h"

#include <trantor/net/EventLoop.h>

namespace oven {
namespace detail {

bool Graveyard::onEventLoopThread() noexcept
{
    return trantor::EventLoop::getEventLoopOfCurrentThread() != nullptr;
}

void Graveyard::retire(std::shared_ptr<void> resource) noexcept
{
    if (!resource)
        return;
    if (onEventLoopThread())
    {
        // noexcept: running out of memory here terminates, which is no worse
        // than the self-join it prevents.
        std::lock_guard<std::mutex> lock(mMutex);
        mParked.push_back(std::move(resource));
        return;
    }
    resource.reset();
}

void Graveyard::collect() noexcept
{
    if (onEventLoopThread())
        return;
    std::vector<std::shared_ptr<void>> parked;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        parked.swap(mParked);
    }
    parked.clear();
}

std::size_t Graveyard::parked() const
{
    std::lock_guard<std::mutex> lock(mMutex);
    return mParked.size();
}

}  // namespace detail
}  // namespace oven
