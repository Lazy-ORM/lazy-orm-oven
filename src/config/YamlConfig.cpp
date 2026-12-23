#include <oven/config/YamlConfig.h>

#include "config/ConfigSchema.h"

#include <yaml-cpp/yaml.h>

namespace oven {
namespace config {

namespace {

struct YamlAdapter
{
    using Node = YAML::Node;

    static bool isMap(const Node &node)
    {
        return node.IsMap();
    }
    static bool isList(const Node &node)
    {
        return node.IsSequence();
    }
    static std::vector<std::string> keys(const Node &node)
    {
        std::vector<std::string> out;
        for (const auto &entry : node)
            out.push_back(entry.first.as<std::string>());
        return out;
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
        return node[index];
    }
    static std::optional<std::string> string(const Node &node)
    {
        if (!node.IsScalar())
            return std::nullopt;
        return node.Scalar();
    }
    static std::optional<std::uint64_t> unsignedInteger(const Node &node)
    {
        std::uint64_t value = 0;
        if (!node.IsScalar() || !YAML::convert<std::uint64_t>::decode(node, value))
            return std::nullopt;
        return value;
    }
    static std::optional<double> number(const Node &node)
    {
        double value = 0;
        if (!node.IsScalar() || !YAML::convert<double>::decode(node, value))
            return std::nullopt;
        return value;
    }
};

}  // namespace

OvenConfig parseYaml(const std::string &text)
{
    YAML::Node root;
    try
    {
        root = YAML::Load(text);
    }
    catch (const YAML::Exception &e)
    {
        throw Error(ErrorCode::InvalidConfiguration, std::string("invalid YAML configuration: ") + e.what());
    }
    return detail::ConfigSchemaReader<YamlAdapter>().read(root);
}

OvenConfig loadYamlFile(const std::string &path)
{
    YAML::Node root;
    try
    {
        root = YAML::LoadFile(path);
    }
    catch (const YAML::Exception &e)
    {
        throw Error(ErrorCode::InvalidConfiguration,
                    "cannot load YAML configuration '" + path + "': " + e.what());
    }
    return detail::ConfigSchemaReader<YamlAdapter>().read(root);
}

}  // namespace config
}  // namespace oven
