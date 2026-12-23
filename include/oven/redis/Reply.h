#pragma once

#include <string>
#include <vector>

namespace oven {
namespace redis {

enum class ReplyType
{
    Nil,
    Integer,
    String,
    Status,
    Array,
    Error
};

/// Owning copy of a Redis reply. Unlike the upstream reply (a view into
/// hiredis memory valid only inside the callback) it can be stored, moved
/// across threads and outlive the callback.
class Reply
{
  public:
    Reply() = default;  // Nil

    static Reply nil();
    static Reply integer(long long value);
    static Reply string(std::string value);
    static Reply status(std::string value);
    static Reply error(std::string value);
    static Reply array(std::vector<Reply> elements);

    ReplyType type() const noexcept
    {
        return mType;
    }
    bool isNil() const noexcept
    {
        return mType == ReplyType::Nil;
    }

    /// String, Status and Error replies. Throws Error(RedisError) otherwise.
    const std::string &asString() const;
    /// Integer replies. Throws Error(RedisError) otherwise.
    long long asInteger() const;
    /// Array replies. Throws Error(RedisError) otherwise.
    const std::vector<Reply> &asArray() const;

    /// Human-readable rendering for logs and diagnostics.
    std::string toDisplayString() const;

  private:
    ReplyType mType = ReplyType::Nil;
    long long mInteger = 0;
    std::string mString;
    std::vector<Reply> mElements;
};

}  // namespace redis
}  // namespace oven
