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
        {
            const auto field = row[c];
            if (field.isNull())
                converted.emplace(static_cast<uint>(c), LazyOrm::DbVariant{});
            else
                converted.emplace(static_cast<uint>(c), LazyOrm::DbVariant{field.as<std::string>()});
        }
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
