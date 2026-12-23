#pragma once

#include <oven/Oven.h>

#include <chrono>
#include <condition_variable>
#include <coroutine>
#include <cstdlib>
#include <exception>
#include <functional>
#include <future>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace oven_test {

inline std::string tempPath(const std::string &name)
{
    const char *dir = std::getenv("OVEN_TEST_TMPDIR");
    return std::string(dir ? dir : ".") + "/" + name;
}

inline oven::SqlDatabaseConfig sqlite(const std::string &name, const std::string &filename = ":memory:")
{
    oven::SqlDatabaseConfig db;
    db.name = name;
    db.dbms = oven::Dbms::SQLite;
    db.filename = filename;
    return db;
}

/// Polls `condition` until true or timeout.
inline bool waitUntil(const std::function<bool()> &condition,
                      std::chrono::milliseconds timeout = std::chrono::seconds(10))
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!condition())
    {
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
}

/// A one-shot latch usable from callbacks.
class Latch
{
  public:
    void open()
    {
        std::lock_guard<std::mutex> lock(mMutex);
        mOpen = true;
        mCondition.notify_all();
    }
    bool wait(std::chrono::milliseconds timeout = std::chrono::seconds(10))
    {
        std::unique_lock<std::mutex> lock(mMutex);
        return mCondition.wait_for(lock, timeout, [this] { return mOpen; });
    }

  private:
    std::mutex mMutex;
    std::condition_variable mCondition;
    bool mOpen = false;
};

/// Minimal eager coroutine for tests: `Detached f() { ... co_await ...; }`.
struct Detached
{
    struct promise_type
    {
        Detached get_return_object() noexcept
        {
            return {};
        }
        std::suspend_never initial_suspend() noexcept
        {
            return {};
        }
        std::suspend_never final_suspend() noexcept
        {
            return {};
        }
        void return_void() noexcept
        {
        }
        void unhandled_exception() noexcept
        {
            std::terminate();
        }
    };
};

/// Environment-provided server settings ("host:port:user:password:database").
struct ServerSettings
{
    std::string host;
    std::uint16_t port = 0;
    std::string user;
    std::string password;
    std::string database;
};

inline std::optional<ServerSettings> serverFromEnv(const char *variable)
{
    const char *value = std::getenv(variable);
    if (!value || !*value)
        return std::nullopt;
    std::string text(value);
    ServerSettings settings;
    std::string parts[5];
    std::size_t start = 0;
    for (int i = 0; i < 5; ++i)
    {
        const auto end = i == 4 ? std::string::npos : text.find(':', start);
        parts[i] = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (end == std::string::npos)
            break;
        start = end + 1;
    }
    settings.host = parts[0];
    settings.port = parts[1].empty() ? 0 : static_cast<std::uint16_t>(std::stoi(parts[1]));
    settings.user = parts[2];
    settings.password = parts[3];
    settings.database = parts[4];
    return settings;
}

}  // namespace oven_test
