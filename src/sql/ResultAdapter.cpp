#include "sql/ResultAdapter.h"

#include "ResultRow.h"

#include <drogon/orm/Exception.h>
#include <drogon/orm/Field.h>
#include <drogon/orm/Result.h>
#include <drogon/orm/ResultIterator.h>
#include <drogon/orm/Row.h>

#include <charconv>
#include <memory>
#include <string_view>
#include <vector>

namespace oven {
namespace sql {
namespace detail {

namespace {

LazyOrm::DbVariant blobValue(std::string_view bytes)
{
    LazyOrm::BlobType blob(bytes.size());
    for (std::size_t i = 0; i < bytes.size(); ++i)
        blob[i] = static_cast<LazyOrm::ByteType>(static_cast<unsigned char>(bytes[i]));
    return LazyOrm::DbVariant{std::move(blob)};
}

LazyOrm::DbVariant textValue(std::string_view text)
{
    return LazyOrm::DbVariant{std::string(text)};
}

/// The whole text parsed as T, else the text itself: nothing is ever guessed
/// or truncated.
template <class T>
LazyOrm::DbVariant numberValue(std::string_view text)
{
    T number{};
    const char *end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, number);
    if (parsed.ec != std::errc() || parsed.ptr != end)
        return textValue(text);
    return LazyOrm::DbVariant{number};
}

LazyOrm::DbVariant mariadbValue(const drogon::orm::Field &field, std::string_view raw)
{
    using drogon::orm::SqlType;
    switch (field.sqlType())
    {
        case SqlType::Bool:
            // Upstream reports both BIT(1) (one raw byte) and TINYINT(1) as
            // Bool. TINYINT(1) holds -128..127, so it stays an integer.
            if (field.nativeTypeName() == "BIT")
                return LazyOrm::DbVariant{raw.size() == 1 && raw[0] != 0};
            [[fallthrough]];
        case SqlType::Int:
            if (field.isUnsigned())
                return numberValue<unsigned long long>(raw);
            return numberValue<long long>(raw);
        case SqlType::Float:
            return numberValue<float>(raw);
        case SqlType::Double:
            return numberValue<double>(raw);
        case SqlType::Binary:
        case SqlType::Bit:
        case SqlType::Geometry:
            return blobValue(raw);
        case SqlType::Decimal:
        case SqlType::String:
        case SqlType::Json:
        case SqlType::Date:
        case SqlType::Time:
        case SqlType::Year:
        case SqlType::DateTime:
        case SqlType::Timestamp:
        case SqlType::Unknown:
            break;
    }
    return textValue(raw);
}

int hexDigit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

/// PostgreSQL bytea text, in either bytea_output format. Upstream only decodes
/// "hex" and returns nothing for "escape".
LazyOrm::DbVariant byteaValue(std::string_view text)
{
    std::string bytes;
    if (text.size() >= 2 && text[0] == '\\' && text[1] == 'x')
    {
        bytes.reserve(text.size() / 2);
        for (std::size_t i = 2; i + 1 < text.size(); i += 2)
        {
            const int high = hexDigit(text[i]);
            const int low = hexDigit(text[i + 1]);
            if (high < 0 || low < 0)
                return textValue(text);
            bytes.push_back(static_cast<char>(high * 16 + low));
        }
    }
    else
    {
        // "escape": \\ is a backslash, \ooo an octal byte, the rest literal.
        for (std::size_t i = 0; i < text.size(); ++i)
        {
            if (text[i] != '\\')
            {
                bytes.push_back(text[i]);
            }
            else if (i + 1 < text.size() && text[i + 1] == '\\')
            {
                bytes.push_back('\\');
                ++i;
            }
            else if (i + 3 < text.size())
            {
                bytes.push_back(static_cast<char>((text[i + 1] - '0') * 64 + (text[i + 2] - '0') * 8 +
                                                  (text[i + 3] - '0')));
                i += 3;
            }
            else
            {
                return textValue(text);
            }
        }
    }
    return blobValue(bytes);
}

/// Upstream fills no type metadata for PostgreSQL and keeps the column OID
/// private. The one public thing that depends on it is Field::as<std::string>(),
/// which decodes bytea (OID 17) and returns every other type's text unchanged.
/// So bytea can be told apart; other types cannot and stay exact text.
LazyOrm::DbVariant postgresValue(const drogon::orm::Field &field, std::string_view raw)
{
    if (field.as<std::string>() != raw)
        return byteaValue(raw);
    return textValue(raw);
}

LazyOrm::DbVariant fieldToVariant(const drogon::orm::Field &field, Dbms dbms)
{
    if (field.isNull())
        return LazyOrm::DbVariant{};
    // Length-delimited, so embedded NUL bytes survive.
    const auto raw = field.as<std::string_view>();
    switch (dbms)
    {
        case Dbms::MariaDB:
            return mariadbValue(field, raw);
        case Dbms::PostgreSQL:
            return postgresValue(field, raw);
        case Dbms::SQLite:
            break;
    }
    return textValue(raw);
}

}  // namespace

LazyOrm::Result toLazyResult(const drogon::orm::Result &result, Dbms dbms)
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
            converted.emplace(static_cast<uint>(c), fieldToVariant(row[c], dbms));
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
