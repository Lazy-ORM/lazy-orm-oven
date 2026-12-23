#include <oven/Error.h>
#include <oven/redis/Reply.h>

namespace oven {
namespace redis {

Reply Reply::nil()
{
    return Reply();
}

Reply Reply::integer(long long value)
{
    Reply reply;
    reply.mType = ReplyType::Integer;
    reply.mInteger = value;
    return reply;
}

Reply Reply::string(std::string value)
{
    Reply reply;
    reply.mType = ReplyType::String;
    reply.mString = std::move(value);
    return reply;
}

Reply Reply::status(std::string value)
{
    Reply reply = string(std::move(value));
    reply.mType = ReplyType::Status;
    return reply;
}

Reply Reply::error(std::string value)
{
    Reply reply = string(std::move(value));
    reply.mType = ReplyType::Error;
    return reply;
}

Reply Reply::array(std::vector<Reply> elements)
{
    Reply reply;
    reply.mType = ReplyType::Array;
    reply.mElements = std::move(elements);
    return reply;
}

const std::string &Reply::asString() const
{
    if (mType != ReplyType::String && mType != ReplyType::Status && mType != ReplyType::Error)
        throw Error(ErrorCode::RedisError, "the Redis reply is not a string");
    return mString;
}

long long Reply::asInteger() const
{
    if (mType != ReplyType::Integer)
        throw Error(ErrorCode::RedisError, "the Redis reply is not an integer");
    return mInteger;
}

const std::vector<Reply> &Reply::asArray() const
{
    if (mType != ReplyType::Array)
        throw Error(ErrorCode::RedisError, "the Redis reply is not an array");
    return mElements;
}

std::string Reply::toDisplayString() const
{
    switch (mType)
    {
        case ReplyType::Nil: return "(nil)";
        case ReplyType::Integer: return "(integer) " + std::to_string(mInteger);
        case ReplyType::String: return "\"" + mString + "\"";
        case ReplyType::Status: return mString;
        case ReplyType::Error: return "(error) " + mString;
        case ReplyType::Array:
        {
            std::string out = "[";
            for (std::size_t i = 0; i < mElements.size(); ++i)
            {
                if (i)
                    out += ", ";
                out += mElements[i].toDisplayString();
            }
            return out + "]";
        }
    }
    return {};
}

}  // namespace redis
}  // namespace oven
