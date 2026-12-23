#include <oven/OvenContext.h>
#include <oven/sql/Database.h>

#include "core/RuntimeState.h"

#if OVEN_HAS_REDIS
#include <oven/redis/RedisClient.h>
#endif

namespace oven {

bool OvenContext::valid() const noexcept
{
    auto runtime = mRuntime.lock();
    return runtime && runtime->gate().isOpen();
}

sql::Database OvenContext::database(std::string name) const
{
    return sql::Database(*this, std::move(name));
}

#if OVEN_HAS_REDIS
redis::Client OvenContext::redis(std::string name) const
{
    return redis::Client(*this, std::move(name));
}
#endif

}  // namespace oven
