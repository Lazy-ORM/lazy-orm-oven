#include "sql/ParameterBinder.h"

#include <oven/Error.h>

#include <drogon/orm/SqlBinder.h>

#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <type_traits>
#include <variant>

namespace oven {
namespace sql {
namespace detail {

namespace {

template <class... Ts>
struct Overloaded : Ts...
{
    using Ts::operator()...;
};
template <class... Ts>
Overloaded(Ts...) -> Overloaded<Ts...>;

std::string decimal(double value)
{
    char buffer[64];
    std::snprintf(buffer, sizeof buffer, "%.*g", std::numeric_limits<double>::max_digits10, value);
    return buffer;
}

std::string decimal(long double value)
{
    char buffer[96];
    std::snprintf(buffer, sizeof buffer, "%.*Lg", std::numeric_limits<long double>::max_digits10, value);
    return buffer;
}

/// Upstream passes an empty vector's data(), which may be null and is then
/// stored as SQL NULL; hand it a non-null pointer of length 0 instead.
void bindEmptyBlob(drogon::orm::internal::SqlBinder &binder, Dbms dbms)
{
    static const char nothing = 0;
    int format = 1;  // PostgreSQL: binary
    if (dbms == Dbms::MariaDB)
        format = drogon::orm::internal::MySqlString;
    else if (dbms == Dbms::SQLite)
        format = drogon::orm::Sqlite3TypeBlob;
    binder << drogon::orm::RawParameter{nullptr, &nothing, 0, format};
}

}  // namespace

void checkBindable(const std::vector<LazyOrm::DbVariant> &parameters, Dbms dbms)
{
    for (std::size_t i = 0; i < parameters.size(); ++i)
    {
        if (parameters[i].isList())
            throw Error(ErrorCode::InvalidQuery,
                        "parameter " + std::to_string(i + 1) +
                            " is a value list; lists must be expanded into individual parameters");
        const auto *text = std::get_if<std::string>(
            &static_cast<const LazyOrm::DbVariant::Base &>(parameters[i]));
        if (text && dbms != Dbms::MariaDB && text->find('\0') != std::string::npos)
            throw Error(ErrorCode::InvalidQuery,
                        "parameter " + std::to_string(i + 1) + " is a string containing NUL bytes, which " +
                            toString(dbms) + " would cut off; bind it as a blob");
    }
}

void bindParameter(drogon::orm::internal::SqlBinder &binder, const LazyOrm::DbVariant &value, Dbms dbms)
{
    const bool pg = dbms == Dbms::PostgreSQL;
    std::visit(
        Overloaded{
            [&](const std::monostate &) { binder << nullptr; },
            [&](const std::string &text) { binder << text; },
            [&](const LazyOrm::UnsignedIntegerVariant &number) {
                const std::uint64_t v = std::visit([](auto n) { return static_cast<std::uint64_t>(n); }, number);
                if (pg)
                    binder << std::to_string(v);
                else if (dbms == Dbms::MariaDB)
                    binder << v;
                else if (v <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
                    binder << static_cast<std::int64_t>(v);
                else
                    binder << std::to_string(v);
            },
            [&](const LazyOrm::SignedIntegerVariant &number) {
                const std::int64_t v = std::visit([](auto n) { return static_cast<std::int64_t>(n); }, number);
                if (pg)
                    binder << std::to_string(v);
                else
                    binder << v;
            },
            [&](const LazyOrm::SignedFloatingPointVariant &number) {
                std::visit(
                    [&](auto n) {
                        using T = decltype(n);
                        if constexpr (std::is_same_v<T, long double>)
                            binder << decimal(n);
                        else if (pg)
                            binder << decimal(static_cast<double>(n));
                        else
                            binder << static_cast<double>(n);
                    },
                    number);
            },
            [&](bool flag) {
                if (pg)
                    binder << std::string(flag ? "true" : "false");
                else
                    binder << flag;
            },
            [&](const LazyOrm::BlobType &blob) {
                if (blob.empty())
                {
                    bindEmptyBlob(binder, dbms);
                    return;
                }
                std::vector<char> bytes(blob.size());
                for (std::size_t i = 0; i < blob.size(); ++i)
                    bytes[i] = static_cast<char>(blob[i]);
                binder << std::move(bytes);
            },
            [&](const auto &) {
                // Lists are rejected by checkBindable() before a binder exists.
                throw Error(ErrorCode::Internal, "unbindable parameter reached the binder");
            }},
        static_cast<const LazyOrm::DbVariant::Base &>(value));
}

}  // namespace detail
}  // namespace sql
}  // namespace oven
