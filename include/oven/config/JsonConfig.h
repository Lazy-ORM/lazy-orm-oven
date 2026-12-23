#pragma once

// Optional JSON adapter (target LazyOrmOven::json). The core never depends
// on it. Schema (unknown keys are rejected to catch typos):
//
// {
//   "databases": [
//     { "name": "main", "dbms": "mariadb", "host": "127.0.0.1", "port": 3306,
//       "database": "app", "user": "app", "password": "secret",
//       "character_set": "utf8mb4", "connections": 4, "query_timeout": 5.0 },
//     { "name": "local", "dbms": "sqlite", "filename": "app.db" }
//   ],
//   "redis": [
//     { "name": "cache", "host": "127.0.0.1", "port": 6379, "username": "",
//       "password": "", "database": 0, "connections": 1, "command_timeout": 2.0 }
//   ],
//   "routing": {
//     "mode": "strict",                 // or "non_strict"
//     "default_database": "main",
//     "tables": {
//       "active_users":   { "database": "main", "table": "users" },
//       "archived_users": { "database": "analytics", "schema": "archive", "table": "users" }
//     }
//   }
// }

#include <oven/Config.h>

#include <string>

namespace oven {
namespace config {

/// Parses JSON text. Throws Error(InvalidConfiguration) on syntax or schema
/// errors. The result is not yet validated semantically (see oven::validate).
OvenConfig parseJson(const std::string &text);

/// Reads and parses a JSON file.
OvenConfig loadJsonFile(const std::string &path);

}  // namespace config
}  // namespace oven
