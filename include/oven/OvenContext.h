#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace oven {

namespace detail {
class RuntimeState;
struct ContextAccess;
}  // namespace detail

namespace sql {
class Database;
}
namespace redis {
class Client;
}

/// Lightweight, copyable, non-owning handle to one runtime generation of an
/// Oven. Query objects (e.g. LazyOrm) store it to reach the executor.
///
///  - Obtainable only from an initialized Oven (Oven::context()).
///  - Valid while that runtime accepts operations; shutdown invalidates it.
///  - Bound to exactly one runtime generation: after shutdown and a new
///    initialize(), old contexts stay invalid forever.
///  - Copies refer to the same generation.
///  - Never extends the lifetime of Oven's runtime infrastructure.
class OvenContext
{
  public:
    OvenContext() noexcept = default;

    /// True while the referenced runtime exists and accepts operations.
    /// A true result can be outdated immediately afterwards (concurrent
    /// shutdown); submission re-checks atomically.
    bool valid() const noexcept;
    explicit operator bool() const noexcept
    {
        return valid();
    }

    /// Runtime generation this context belongs to (0 = empty context).
    std::uint64_t generation() const noexcept
    {
        return mGeneration;
    }

    /// Handle to a named relational database (independent of LazyOrm).
    sql::Database database(std::string name) const;

    /// Handle to a named Redis instance (requires OVEN_HAS_REDIS).
    redis::Client redis(std::string name) const;

    friend bool operator==(const OvenContext &a, const OvenContext &b) noexcept
    {
        return a.mGeneration == b.mGeneration;
    }
    friend bool operator!=(const OvenContext &a, const OvenContext &b) noexcept
    {
        return !(a == b);
    }

  private:
    friend class Oven;
    friend struct detail::ContextAccess;

    OvenContext(std::weak_ptr<detail::RuntimeState> runtime,
                std::uint64_t generation) noexcept
        : mRuntime(std::move(runtime)), mGeneration(generation)
    {
    }

    std::weak_ptr<detail::RuntimeState> mRuntime;
    std::uint64_t mGeneration = 0;
};

}  // namespace oven
