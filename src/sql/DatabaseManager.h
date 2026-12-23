#pragma once

#include <oven/Config.h>

#include "core/RuntimeState.h"

#include <memory>
#include <string_view>
#include <vector>

namespace oven {
namespace sql {
namespace detail {

class SqlDatabase;

/// Lifecycle of named SQL database instances: creation of upstream clients,
/// reuse across configuration replacement, lookup and shutdown.
///
/// It owns no routing knowledge (that is DatabaseRouter's job). The sets it
/// prepares are immutable and published by RuntimeState together with the
/// router, so routing and client lookup always agree.
class DatabaseManager
{
  public:
    explicit DatabaseManager(std::shared_ptr<oven::detail::Graveyard> graveyard);

    /// Builds the database set for `configs`. Entries whose connection
    /// settings are unchanged reuse the instance from `current` (keeping its
    /// pool); all others get new clients. Strong guarantee: throws without
    /// side effects on the active set.
    std::shared_ptr<const oven::detail::DatabaseSet> prepare(
        const std::vector<SqlDatabaseConfig> &configs,
        const oven::detail::DatabaseSet *current) const;

    /// Finds a database in a topology or throws Error(UnknownDatabase).
    static std::shared_ptr<SqlDatabase> lookup(const oven::detail::Topology &topology,
                                               std::string_view name);

    /// Closes every connection of every instance (shutdown).
    static void close(const oven::detail::DatabaseSet &databases) noexcept;

  private:
    std::shared_ptr<oven::detail::Graveyard> mGraveyard;
};

}  // namespace detail
}  // namespace sql
}  // namespace oven
