#include "sql/SqlDatabase.h"

#include <oven/Error.h>

#include "core/Graveyard.h"

#include <drogon/orm/DbClient.h>

namespace oven {
namespace sql {
namespace detail {

namespace {

std::string quote(const std::string &value)
{
    std::string out;
    out.reserve(value.size() + 2);
    out.push_back('\'');
    for (char c : value)
    {
        if (c == '\'' || c == '\\')
            out.push_back('\\');
        out.push_back(c);
    }
    out.push_back('\'');
    return out;
}

void appendParam(std::string &out, const char *key, const std::string &value)
{
    if (value.empty())
        return;
    if (!out.empty())
        out.push_back('\n');
    out += key;
    out += '=';
    out += quote(value);
}

}  // namespace

std::string buildConnectionString(const SqlDatabaseConfig &config)
{
    std::string out;
    if (config.dbms == Dbms::SQLite)
    {
        appendParam(out, "filename", config.filename);
        return out;
    }
    const std::uint16_t port =
        config.port != 0 ? config.port : (config.dbms == Dbms::PostgreSQL ? 5432 : 3306);
    appendParam(out, "host", config.host);
    appendParam(out, "port", std::to_string(port));
    appendParam(out, "dbname", config.database);
    appendParam(out, "user", config.user);
    appendParam(out, "password", config.password);
    appendParam(out, "client_encoding", config.characterSet);
    return out;
}

std::shared_ptr<SqlDatabase> SqlDatabase::create(const SqlDatabaseConfig &config,
                                                 std::shared_ptr<oven::detail::Graveyard> graveyard)
{
    if (!isDriverAvailable(config.dbms))
        throw Error(ErrorCode::DriverUnavailable,
                    std::string("database '") + config.name + "': the " + toString(config.dbms) +
                        " driver is not compiled into this build");

    const std::string connInfo = buildConnectionString(config);
    drogon::orm::DbClientPtr client;
    switch (config.dbms)
    {
        case Dbms::MariaDB:
            client = drogon::orm::DbClient::newMysqlClient(connInfo, config.connections);
            break;
        case Dbms::PostgreSQL:
            client = drogon::orm::DbClient::newPgClient(connInfo, config.connections);
            break;
        case Dbms::SQLite:
            client = drogon::orm::DbClient::newSqlite3Client(connInfo, config.connections);
            break;
    }
    if (!client)
        throw Error(ErrorCode::InvalidConfiguration,
                    "database '" + config.name + "': the upstream client could not be created");
    if (config.queryTimeoutSeconds > 0.0)
        client->setTimeout(config.queryTimeoutSeconds);

    return std::shared_ptr<SqlDatabase>(
        new SqlDatabase(config, std::move(client), std::move(graveyard)));
}

SqlDatabase::SqlDatabase(SqlDatabaseConfig config,
                         std::shared_ptr<drogon::orm::DbClient> client,
                         std::shared_ptr<oven::detail::Graveyard> graveyard)
    : mConfig(std::move(config)), mClient(std::move(client)), mGraveyard(std::move(graveyard))
{
}

SqlDatabase::~SqlDatabase()
{
    // The upstream client joins its event-loop threads on destruction; defer
    // that when we are running on one of them.
    if (mGraveyard)
        mGraveyard->retire(std::move(mClient));
}

bool SqlDatabase::sameConnection(const SqlDatabaseConfig &other) const noexcept
{
    const auto &a = mConfig;
    const auto &b = other;
    return a.dbms == b.dbms && a.host == b.host && a.port == b.port && a.database == b.database &&
           a.user == b.user && a.password == b.password && a.characterSet == b.characterSet &&
           a.filename == b.filename && a.connections == b.connections &&
           a.queryTimeoutSeconds == b.queryTimeoutSeconds;
}

void SqlDatabase::close() noexcept
{
    if (mClient)
        mClient->closeAll();
}

}  // namespace detail
}  // namespace sql
}  // namespace oven
