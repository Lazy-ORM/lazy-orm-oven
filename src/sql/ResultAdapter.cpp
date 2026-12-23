#include "sql/ResultAdapter.h"

#include "ResultRow.h"

#include <drogon/orm/Exception.h>
#include <drogon/orm/Field.h>
#include <drogon/orm/Result.h>
#include <drogon/orm/ResultIterator.h>
#include <drogon/orm/Row.h>

#include <memory>
#include <vector>

namespace oven {
namespace sql {
namespace detail {

namespace {

LazyOrm::DbVariant fieldToVariant(const drogon::orm::Field &field)
{
    if (field.isNull())
        return LazyOrm::DbVariant{};

    using drogon::orm::SqlType;
    switch (field.sqlType())
    {
        case SqlType::Bool:
            return LazyOrm::DbVariant{field.as<bool>()};
        case SqlType::Int:
            if (field.isUnsigned())
                return LazyOrm::DbVariant{field.as<unsigned long long>()};
            return LazyOrm::DbVariant{field.as<long long>()};
        case SqlType::Float:
            return LazyOrm::DbVariant{field.as<float>()};
        case SqlType::Double:
            return LazyOrm::DbVariant{field.as<double>()};
        case SqlType::Binary:
        {
            const auto bytes = field.as<std::vector<char>>();
            LazyOrm::BlobType blob;
            blob.reserve(bytes.size());
            for (char ch : bytes)
                blob.push_back(static_cast<LazyOrm::ByteType>(static_cast<unsigned char>(ch)));
            return LazyOrm::DbVariant{std::move(blob)};
        }
        case SqlType::Bit:
        case SqlType::Decimal:
        case SqlType::String:
        case SqlType::Json:
        case SqlType::Date:
        case SqlType::Time:
        case SqlType::Year:
        case SqlType::DateTime:
        case SqlType::Timestamp:
        case SqlType::Geometry:
        case SqlType::Unknown:
            return LazyOrm::DbVariant{field.as<std::string>()};
    }
    return LazyOrm::DbVariant{field.as<std::string>()};
}

}  // namespace

LazyOrm::Result toLazyResult(const drogon::orm::Result &result)
{
    LazyOrm::Result out;

    const auto columns = result.columns();
    auto names = std::make_shared<std::vector<std::string>>();
    names->reserve(columns);
    for (drogon::orm::Result::RowSizeType c = 0; c < columns; ++c)
        names->emplace_back(result.columnName(c));
    out.setColumnNames(names);

    out.reserve(result.size());
    for (const auto &row : result)
    {
        LazyOrm::ResultRow converted;
        converted.setColumnNamesPtr(names);
        converted.reserve(columns);
        for (drogon::orm::Result::RowSizeType c = 0; c < columns; ++c)
            converted.emplace(static_cast<uint>(c), fieldToVariant(row[c]));
        out.push_back(std::move(converted));
    }

    out.setAffectedRows(result.affectedRows());
    out.setInsertId(result.insertId());
    // Every successful statement is QuerySuccess. "Statement had no result
    // set" (NoResultQuery) cannot be told apart consistently: the upstream
    // SQLite result reports zero columns for any empty result, SELECT
    // included. Rows and affectedRows() carry the outcome instead.
    out.setQueryState(LazyOrm::QuerySuccess);
    return out;
}

LazyOrm::Result failedResult(ErrorCode code, const std::string &message)
{
    LazyOrm::Result out;
    out.setError(std::string("[") + toString(code) + "] " + message);
    out.setQueryState(LazyOrm::QueryFailed);
    return out;
}

LazyOrm::Result failedResult(const std::exception_ptr &error)
{
    try
    {
        std::rethrow_exception(error);
    }
    catch (const drogon::orm::TimeoutError &e)
    {
        return failedResult(ErrorCode::Timeout, e.what());
    }
    catch (const drogon::orm::BrokenConnection &e)
    {
        return failedResult(ErrorCode::ConnectionError, e.what());
    }
    catch (const drogon::orm::SqlError &e)
    {
        std::string message = e.what();
        if (!e.sqlState().empty())
            message += " (SQLSTATE " + e.sqlState() + ")";
        return failedResult(ErrorCode::DatabaseError, message);
    }
    catch (const Error &e)
    {
        return failedResult(e.code(), e.what());
    }
    catch (const std::exception &e)
    {
        return failedResult(ErrorCode::DatabaseError, e.what());
    }
    catch (...)
    {
        return failedResult(ErrorCode::Internal, "unknown exception from the database driver");
    }
}

}  // namespace detail
}  // namespace sql
}  // namespace oven
