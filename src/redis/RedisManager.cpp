#include "redis/RedisManager.h"

#include <oven/Error.h>

#include "redis/RedisInstance.h"

namespace oven {
namespace redis {
namespace detail {

RedisManager::RedisManager(std::shared_ptr<oven::detail::Graveyard> graveyard)
    : mGraveyard(std::move(graveyard))
{
}

std::shared_ptr<const oven::detail::RedisSet> RedisManager::prepare(
    const std::vector<RedisConfig> &configs,
    const oven::detail::RedisSet *current) const
{
    auto next = std::make_shared<oven::detail::RedisSet>();
    for (const auto &config : configs)
    {
        std::shared_ptr<RedisInstance> instance;
        if (current)
        {
            auto it = current->find(config.name);
            if (it != current->end() && it->second->sameConnection(config))
                instance = it->second;
        }
        if (!instance)
            instance = RedisInstance::create(config, mGraveyard);
        next->emplace(config.name, std::move(instance));
    }
    return next;
}

std::shared_ptr<RedisInstance> RedisManager::lookup(const oven::detail::Topology &topology,
                                                    std::string_view name)
{
    if (topology.redis)
    {
        auto it = topology.redis->find(name);
        if (it != topology.redis->end())
            return it->second;
    }
    throw Error(ErrorCode::UnknownDatabase,
                "no Redis instance named '" + std::string(name) + "' is configured");
}

void RedisManager::close(const oven::detail::RedisSet &instances) noexcept
{
    for (const auto &entry : instances)
        entry.second->close();
}

}  // namespace detail
}  // namespace redis
}  // namespace oven
