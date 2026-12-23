#pragma once

#include <stdexcept>
#include <string>

namespace oven {

/// Stable, programmatically checkable error categories.
enum class ErrorCode
{
    NotInitialized,        ///< Oven::context()/… before a successful initialize()
    AlreadyInitialized,    ///< initialize() on an Oven that is already active
    AnotherOvenActive,     ///< a different Oven object is active in this process
    InvalidConfiguration,  ///< configuration failed validation or preparation
    InvalidContext,        ///< context is empty, from a shut-down runtime, or stale
    ShuttingDown,          ///< runtime stopped accepting operations
    CallFromCallback,      ///< blocking/lifecycle call from inside an Oven callback
    QueryAlreadyRunning,   ///< the same query object is already executing
    InvalidQuery,          ///< the query cannot be turned into executable SQL
    UnknownDatabase,       ///< no database/Redis instance with that name
    UnknownTable,          ///< logical table not registered (strict routing)
    DbmsMismatch,          ///< explicit query DBMS conflicts with the routed database
    CrossDatabaseQuery,    ///< tables of one query resolve to different databases
    DriverUnavailable,     ///< DBMS driver was not compiled into this build
    DatabaseError,         ///< the database reported an error
    Timeout,               ///< the operation timed out
    ConnectionError,       ///< connection broken / no connection available
    OperationAborted,      ///< accepted operation was dropped without a result
    RedisError,            ///< Redis reported an error or returned an unexpected type
    Internal               ///< invariant violation inside Oven
};

const char *toString(ErrorCode code) noexcept;

/// The single exception type thrown by Oven's public API.
class Error : public std::runtime_error
{
  public:
    Error(ErrorCode code, const std::string &message);

    ErrorCode code() const noexcept
    {
        return mCode;
    }

  private:
    ErrorCode mCode;
};

}  // namespace oven
