// Compiled as C++17: Oven's core, routing, configuration and Redis headers
// must not require C++20 (only lazy-variant's Result.h does).

#include <oven/Config.h>
#include <oven/DatabaseRouter.h>
#include <oven/Dbms.h>
#include <oven/Error.h>
#include <oven/Features.h>
#include <oven/Oven.h>
#include <oven/OvenContext.h>
#include <oven/config/JsonConfig.h>
#include <oven/config/YamlConfig.h>
#include <oven/redis/RedisClient.h>
#include <oven/redis/Reply.h>

static_assert(__cplusplus >= 201703L && __cplusplus < 202002L, "this check must compile as C++17");

namespace {
[[maybe_unused]] void useHeaders()
{
    oven::OvenConfig config;
    oven::DatabaseRouter router(config.routing.mode);
    (void)router;
}
}  // namespace
