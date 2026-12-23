#include <oven/Error.h>

namespace oven {

const char *toString(ErrorCode code) noexcept
{
    switch (code)
    {
        case ErrorCode::NotInitialized: return "NotInitialized";
        case ErrorCode::AlreadyInitialized: return "AlreadyInitialized";
        case ErrorCode::AnotherOvenActive: return "AnotherOvenActive";
        case ErrorCode::InvalidConfiguration: return "InvalidConfiguration";
        case ErrorCode::InvalidContext: return "InvalidContext";
        case ErrorCode::ShuttingDown: return "ShuttingDown";
        case ErrorCode::CallFromCallback: return "CallFromCallback";
        case ErrorCode::QueryAlreadyRunning: return "QueryAlreadyRunning";
        case ErrorCode::InvalidQuery: return "InvalidQuery";
        case ErrorCode::UnknownDatabase: return "UnknownDatabase";
        case ErrorCode::UnknownTable: return "UnknownTable";
        case ErrorCode::DbmsMismatch: return "DbmsMismatch";
        case ErrorCode::CrossDatabaseQuery: return "CrossDatabaseQuery";
        case ErrorCode::DriverUnavailable: return "DriverUnavailable";
        case ErrorCode::DatabaseError: return "DatabaseError";
        case ErrorCode::Timeout: return "Timeout";
        case ErrorCode::ConnectionError: return "ConnectionError";
        case ErrorCode::OperationAborted: return "OperationAborted";
        case ErrorCode::RedisError: return "RedisError";
        case ErrorCode::Internal: return "Internal";
    }
    return "Unknown";
}

Error::Error(ErrorCode code, const std::string &message)
    : std::runtime_error(message), mCode(code)
{
}

}  // namespace oven
