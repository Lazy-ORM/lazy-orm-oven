#pragma once

#include <cctype>
#include <string_view>

namespace oven {
namespace detail {

/// Database/Redis instance names: non-empty, no whitespace, no '.'.
inline bool isValidInstanceName(std::string_view name) noexcept
{
    if (name.empty())
        return false;
    for (unsigned char c : name)
        if (std::isspace(c) || c == '.' || std::iscntrl(c))
            return false;
    return true;
}

/// Physical table/schema names are spliced into generated SQL by LazyOrm
/// without quoting, so configuration may only contain plain identifiers.
inline bool isValidSqlIdentifier(std::string_view name) noexcept
{
    if (name.empty() || std::isdigit(static_cast<unsigned char>(name.front())))
        return false;
    for (unsigned char c : name)
        if (!(std::isalnum(c) || c == '_' || c == '$'))
            return false;
    return true;
}

}  // namespace detail
}  // namespace oven
