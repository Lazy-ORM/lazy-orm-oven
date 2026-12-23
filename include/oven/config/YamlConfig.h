#pragma once

// Optional YAML adapter (target LazyOrmOven::yaml, built when yaml-cpp is
// available). Same schema and key names as oven/config/JsonConfig.h.

#include <oven/Config.h>

#include <string>

namespace oven {
namespace config {

/// Parses YAML text. Throws Error(InvalidConfiguration).
OvenConfig parseYaml(const std::string &text);

/// Reads and parses a YAML file.
OvenConfig loadYamlFile(const std::string &path);

}  // namespace config
}  // namespace oven
