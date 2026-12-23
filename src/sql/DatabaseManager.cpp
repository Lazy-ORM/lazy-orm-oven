#include "sql/DatabaseManager.h"

#include <oven/Error.h>

#include "sql/SqlDatabase.h"

namespace oven {
namespace sql {
namespace detail {

DatabaseManager::DatabaseManager(std::shared_ptr<oven::detail::Graveyard> graveyard)
    : mGraveyard(std::move(graveyard))
{
}

std::shared_ptr<const oven::detail::DatabaseSet> DatabaseManager::prepare(
    const std::vector<SqlDatabaseConfig> &configs,
    const oven::detail::DatabaseSet *current) const
{
    auto next = std::make_shared<oven::detail::DatabaseSet>();
    for (const auto &config : configs)
    {
        std::shared_ptr<SqlDatabase> instance;
        if (current)
        {
            auto it = current->find(config.name);
            if (it != current->end() && it->second->sameConnection(config))
                instance = it->second;
        }
        if (!instance)
            instance = SqlDatabase::create(config, mGraveyard);
        next->emplace(config.name, std::move(instance));
    }
    return next;
}

std::shared_ptr<SqlDatabase> DatabaseManager::lookup(const oven::detail::Topology &topology,
                                                     std::string_view name)
{
    if (topology.databases)
    {
        auto it = topology.databases->find(name);
        if (it != topology.databases->end())
            return it->second;
    }
    throw Error(ErrorCode::UnknownDatabase,
                "no database named '" + std::string(name) + "' is configured");
}

void DatabaseManager::close(const oven::detail::DatabaseSet &databases) noexcept
{
    for (const auto &entry : databases)
        entry.second->close();
}

}  // namespace detail
}  // namespace sql
}  // namespace oven
