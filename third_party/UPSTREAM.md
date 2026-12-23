# Upstream dependencies

## Drogon

Oven executes SQL and Redis through the official Drogon repository, included as
one Git submodule. Oven's public headers never include Drogon or Trantor.

| | |
|---|---|
| Repository | https://github.com/drogonframework/drogon |
| Path | `third_party/drogon` |
| Pinned tag | `v1.9.14` (`3aae769cc405cf5abb9d477675c6430924f02c7c`) |
| Trantor | Drogon's submodule `trantor`, v1.5.29 (`78e480f5e138acdc05f76c55a2716718cd846364`) |
| Local changes | none |

```bash
git submodule update --init --recursive
```

v1.9.14 rather than v1.9.13: the previously vendored standalone extractions
were taken from `ac4fbf02` (after v1.9.13), which v1.9.14 contains, and v1.9.14
also fixes ORM and Redis defects (client initialization, MySQL teardown while
connecting, SQLite reuse after a failed commit, Redis `POLLERR` spinning).

### Enabled components

`cmake/OvenUpstream.cmake` sets Drogon's own options:

- ON: `BUILD_ORM`; `BUILD_MYSQL` (MariaDB client), `BUILD_POSTGRESQL`,
  `BUILD_SQLITE`, `BUILD_REDIS`, following `OVEN_WITH_*`. A missing client
  library is a configure error.
- OFF: `BUILD_CTL`, `BUILD_EXAMPLES`, `BUILD_TESTING`, `BUILD_DOC`,
  `BUILD_BROTLI`, `BUILD_YAML_CONFIG`, `USE_SPDLOG`, `BUILD_SHARED_LIBS`.
- `USE_SUBMODULE=ON`: no installed Trantor is used.
- `TRANTOR_USE_TLS` defaults to `none` (database drivers and hiredis do not use
  Trantor's TLS). c-ares follows Trantor's default: used when installed.

### HTTP framework

Drogon has one library target, `drogon`, containing ORM, Redis and the HTTP
framework, so the framework is compiled. Oven links it PRIVATE and uses none of
its HTTP API. It is nevertheless **linked into applications**: Drogon's
`DbClientImpl.cc` and `DbClientLockFree.cc` include `<drogon/drogon.h>`, whose
plugin and filter headers register classes statically and pull those objects
(and what they depend on) out of the static library.

Replacing those two includes with `<trantor/utils/Logger.h>` removed the HTTP
objects in an experiment (SQLite test binary 6.9 MB to 4.4 MB). It is not
applied: the build works without it, and this project keeps Drogon unmodified.

### Licenses

Keep these with any redistribution:

- Drogon: MIT, `drogon/LICENSE`.
- Trantor: BSD 3-Clause, `drogon/trantor/License`; the hash implementations in
  `drogon/trantor/trantor/utils/crypto/` carry their own notices.

### Upstream limitations relevant to Oven

Recorded instead of patched:

- Oven does not use column type metadata (v1.9.14 adds some for MariaDB/MySQL);
  non-NULL values are delivered as exact driver text/bytes.
- SQLite `REAL` values are rendered with `std::to_string` (6 decimals).
- SQLite TEXT parameters are bound NUL-terminated (embedded NUL bytes are cut;
  use blob parameters for binary data).
- SQLite results report zero columns (and no column names) when they contain
  no rows.
- Destroying a `DbClient`/`RedisClient` on one of its own event-loop threads
  self-joins and terminates; Oven defers such releases (`Graveyard`).
- Commands still queued when a client is destroyed are dropped without a
  callback; Oven reports `OperationAborted` for them.

### Updating

```bash
git -C third_party/drogon fetch --tags
git -C third_party/drogon checkout <tag>
git -C third_party/drogon submodule update --init trantor
```

Then rebuild, run `ctest`, and update the table above.

## LazyOrm and LazyVariant

| | |
|---|---|
| lazy-orm-cpp | https://github.com/Lazy-ORM/lazy-orm-cpp at `third_party/lazy-orm-cpp` |
| Pinned | `v1.2.0` (`3248d6ac6d2e914a6ff786f1ecbd1f99b944a77f`) |
| lazy-variant | lazy-orm-cpp's submodule `lazy-variant` (`4a9fca85aca9eb01adadf8e6ef0d33d189024854`) |
| License | MIT, `lazy-orm-cpp/LICENSE` and `lazy-orm-cpp/lazy-variant/LICENSE` |
| Local changes | none in Oven; see below |

Oven adds lazy-orm-cpp with `add_subdirectory()` and links `lazyorm::lazyorm`;
the two static libraries depend on each other. lazy-variant's URL comes from
lazy-orm-cpp's `.gitmodules` (`https://github.com/mmjvox/lazy-variant`).

### Integration

The integration belongs to lazy-orm-cpp (`LAZYORM_WITH_OVEN`, off by default);
Oven turns it on and builds both. Oven carries no patch for it.

**The pin above must be moved** to the first lazy-orm-cpp commit that contains
the integration: `v1.2.0` does not, and configuring against it fails.

```bash
git -C third_party/lazy-orm-cpp fetch
git -C third_party/lazy-orm-cpp checkout <commit>
git -C third_party/lazy-orm-cpp submodule update --init --recursive
```
