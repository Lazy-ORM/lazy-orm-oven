#pragma once

#include <oven/Config.h>

#include <memory>
#include <string>

namespace drogon {
namespace orm {
class DbClient;
}
}  // namespace drogon

namespace oven {
namespace detail {
class Graveyard;
}

namespace sql {
namespace detail {

/// One named relational database instance: Oven's adapter around exactly one
/// upstream drogon::orm::DbClient (which owns the connection pool and the
/// I/O event loops). Oven adds no pool, loop or scheduler of its own.
class SqlDatabase
{
  public:
    /// Creates the upstream client. Throws Error(DriverUnavailable) if the
    /// driver was not compiled in (upstream would exit() instead).
    static std::shared_ptr<SqlDatabase> create(const SqlDatabaseConfig &config,
                                               std::shared_ptr<oven::detail::Graveyard> graveyard);

    ~SqlDatabase();

    SqlDatabase(const SqlDatabase &) = delete;
    SqlDatabase &operator=(const SqlDatabase &) = delete;

    const SqlDatabaseConfig &config() const noexcept
    {
        return mConfig;
    }
    Dbms dbms() const noexcept
    {
        return mConfig.dbms;
    }
    drogon::orm::DbClient &client() const noexcept
    {
        return *mClient;
    }

    /// True if `other` would produce an identical upstream client, so the
    /// existing instance (and its pool) can be reused across a
    /// configuration replacement.
    bool sameConnection(const SqlDatabaseConfig &other) const noexcept;

    /// Closes all upstream connections (used during shutdown).
    void close() noexcept;

  private:
    SqlDatabase(SqlDatabaseConfig config,
                std::shared_ptr<drogon::orm::DbClient> client,
                std::shared_ptr<oven::detail::Graveyard> graveyard);

    SqlDatabaseConfig mConfig;
    std::shared_ptr<drogon::orm::DbClient> mClient;
    std::shared_ptr<oven::detail::Graveyard> mGraveyard;
};

/// Builds the upstream key/value connection string. One parameter per line,
/// values quoted with ' and \ escaped: understood by both libpq and the
/// upstream parser used for MariaDB/SQLite.
std::string buildConnectionString(const SqlDatabaseConfig &config);

}  // namespace detail
}  // namespace sql
}  // namespace oven
