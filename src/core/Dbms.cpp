#include <oven/Dbms.h>
#include <oven/Features.h>

#include <algorithm>
#include <cctype>
#include <string>

namespace oven {

const char *toString(Dbms dbms) noexcept
{
    switch (dbms)
    {
        case Dbms::MariaDB: return "mariadb";
        case Dbms::PostgreSQL: return "postgresql";
        case Dbms::SQLite: return "sqlite";
    }
    return "unknown";
}

std::optional<Dbms> parseDbms(std::string_view text) noexcept
{
    std::string lower(text);
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    if (lower == "mariadb" || lower == "mysql")
        return Dbms::MariaDB;
    if (lower == "postgresql" || lower == "postgres" || lower == "pg")
        return Dbms::PostgreSQL;
    if (lower == "sqlite" || lower == "sqlite3")
        return Dbms::SQLite;
    return std::nullopt;
}

bool isDriverAvailable(Dbms dbms) noexcept
{
    switch (dbms)
    {
        case Dbms::MariaDB: return OVEN_HAS_MARIADB != 0;
        case Dbms::PostgreSQL: return OVEN_HAS_POSTGRESQL != 0;
        case Dbms::SQLite: return OVEN_HAS_SQLITE3 != 0;
    }
    return false;
}

}  // namespace oven
