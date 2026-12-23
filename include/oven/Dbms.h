#pragma once

#include <optional>
#include <string_view>

namespace oven {

/// Relational database systems supported by Oven's SQL module.
enum class Dbms
{
    MariaDB,     ///< MariaDB / MySQL
    PostgreSQL,
    SQLite
};

const char *toString(Dbms dbms) noexcept;

/// Accepts "mariadb", "mysql", "postgresql", "postgres", "pg", "sqlite",
/// "sqlite3" (case-insensitive).
std::optional<Dbms> parseDbms(std::string_view text) noexcept;

/// True when the driver for `dbms` was compiled into this build.
bool isDriverAvailable(Dbms dbms) noexcept;

}  // namespace oven
