#include <oven/config/JsonConfig.h>

#include "config/ConfigSchema.h"

#include <json/json.h>

#include <fstream>
#include <memory>
#include <sstream>

namespace oven {
namespace config {

namespace {

struct JsonAdapter
{
    using Node = Json::Value;

    static bool isMap(const Node &node)
    {
        return node.isObject();
    }
    static bool isList(const Node &node)
    {
        return node.isArray();
    }
    static std::vector<std::string> keys(const Node &node)
    {
        return node.getMemberNames();
    }
    static Node member(const Node &node, const std::string &key)
    {
        return node[key];
    }
    static std::size_t size(const Node &node)
    {
        return node.size();
    }
    static Node element(const Node &node, std::size_t index)
    {
        return node[static_cast<Json::ArrayIndex>(index)];
    }
    static std::optional<std::string> string(const Node &node)
    {
        if (!node.isString())
            return std::nullopt;
        return node.asString();
    }
    static std::optional<std::uint64_t> unsignedInteger(const Node &node)
    {
        if (!node.isUInt64())
            return std::nullopt;
        return node.asUInt64();
    }
    static std::optional<double> number(const Node &node)
    {
        if (!node.isNumeric())
            return std::nullopt;
        return node.asDouble();
    }
};

}  // namespace

OvenConfig parseJson(const std::string &text)
{
    Json::CharReaderBuilder builder;
    builder["collectComments"] = false;
    builder["allowComments"] = true;
    builder["rejectDupKeys"] = true;
    std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    Json::Value root;
    std::string errors;
    if (!reader->parse(text.data(), text.data() + text.size(), &root, &errors))
        throw Error(ErrorCode::InvalidConfiguration, "invalid JSON configuration: " + errors);
    return detail::ConfigSchemaReader<JsonAdapter>().read(root);
}

OvenConfig loadJsonFile(const std::string &path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        throw Error(ErrorCode::InvalidConfiguration, "cannot open configuration file '" + path + "'");
    std::ostringstream content;
    content << file.rdbuf();
    return parseJson(content.str());
}

}  // namespace config
}  // namespace oven
