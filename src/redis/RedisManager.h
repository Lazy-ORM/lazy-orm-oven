#pragma once

#include <oven/Config.h>

#include "core/RuntimeState.h"

#include <memory>
#include <string_view>
#include <vector>

namespace oven {
namespace redis {
namespace detail {

class RedisInstance;

/// Lifecycle of named Redis instances; the Redis counterpart of
/// sql::detail::DatabaseManager (kept separate: SQL and Redis have different
/// execution models and share no client abstraction).
class RedisManager
{
  public:
    explicit RedisManager(std::shared_ptr<oven::detail::Graveyard> graveyard);

    std::shared_ptr<const oven::detail::RedisSet> prepare(const std::vector<RedisConfig> &configs,
                                                          const oven::detail::RedisSet *current) const;

    static std::shared_ptr<RedisInstance> lookup(const oven::detail::Topology &topology,
                                                 std::string_view name);

    static void close(const oven::detail::RedisSet &instances) noexcept;

  private:
    std::shared_ptr<oven::detail::Graveyard> mGraveyard;
};

}  // namespace detail
}  // namespace redis
}  // namespace oven
