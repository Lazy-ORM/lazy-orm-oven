# lazy-orm-oven

Oven is LazyOrm's data-access infrastructure: it owns database and Redis
clients, routes queries to named databases, executes them asynchronously and
delivers `LazyOrm::Result` (lazy-variant). [lazy-orm-cpp](https://github.com/Lazy-ORM/lazy-orm-cpp)
builds queries; Oven runs them. Oven is also usable without LazyOrm (plain SQL
statements, Redis).

Status: architectural foundation. See *Scope* below for what is complete.

## Usage

```cpp
#include <oven/Oven.h>
#include "LazyOrm.h"   // lazy-orm-cpp built with LAZYORM_WITH_OVEN

oven::OvenConfig config;
config.databases.push_back({.name = "main", .dbms = oven::Dbms::MariaDB,
                            .host = "127.0.0.1", .database = "app",
                            .user = "app", .password = "secret", .connections = 4});
config.routing.tables.push_back({"active_users", "main", "", "users"});

oven::Oven oven;                 // owned by the application, not a singleton
oven.initialize(config);         // at most one active Oven per process

LazyOrm::LazyOrm query(oven.context());
query[LazyOrm::SELECT] = "active_users";       // logical table, routed to main.users
query << "name" << "age";
query.run([](LazyOrm::Result result) { /* exactly once, on an I/O thread */ });

LazyOrm::Result r = co_await query.run();      // C++20 coroutine form
```

Independent of LazyOrm:

```cpp
auto db = oven.context().database("main");
db.execute({"SELECT name FROM users WHERE id = ?", {42}}, [](LazyOrm::Result r) {});
auto cache = oven.context().redis("cache");
auto value = cache.executeSync({"GET", "key"});      // binary-safe argv commands
```

Configuration can be loaded from JSON (`LazyOrmOven::json`,
`oven/config/JsonConfig.h`, schema documented there) or YAML
(`LazyOrmOven::yaml`); the core never depends on either.

## Error model

- Anything detected before an operation is accepted throws `oven::Error`
  (`ErrorCode`: `InvalidContext`, `ShuttingDown`, `QueryAlreadyRunning`,
  `UnknownTable`, `DbmsMismatch`, `CrossDatabaseQuery`, `InvalidQuery`, ...);
  the callback is then never called.
- Once a call returns, its callback runs exactly once. SQL failures arrive as
  `Result::queryState() == QueryFailed` with `errorMessage()` =
  `"[<ErrorCode>] ..."` (`oven::sql::failureCode()` parses it). Redis failures
  go to the error callback.

## Coroutines and cancellation

A `std::coroutine_handle` owns nothing, so a coroutine suspended in an Oven
`co_await` must not be destroyed while its operation can still complete. To
give up on one, pass an `oven::AwaitCancellation`:

```cpp
oven::AwaitCancellation cancellation;
LazyOrm::Result r = co_await query.run().cancelWith(cancellation);
```

- `cancel()` resumes the coroutine with `OperationAborted`.
- `abandon()` returns `true` if the coroutine is suspended and will never be
  resumed; only then is `destroy()` safe.
- Neither stops the database operation: it keeps its connection, lease and
  query-object slot until it finishes, and `shutdown()` waits for it.

The full contract is in `include/oven/Await.h`. `executeCoro()` of SQL and
Redis works the same way.

## Result values

SQL NULL is `std::monostate`. MariaDB values are typed from column metadata;
PostgreSQL only distinguishes `bytea` (blob) and SQLite nothing, so their other
values are exact text. The mapping and the driver limitations are documented in
`include/oven/sql/Database.h`.

## Architecture

```
 application ──owns──> Oven ──shared_ptr──> detail::RuntimeState (one per generation)
      │                 │                     ├─ AdmissionGate  (accepting flag + active-op counter)
      │            context()                  ├─ Topology (immutable, swapped atomically)
      │                 v                     │    ├─ OvenConfig
      └── LazyOrm ──> OvenContext (weak_ptr)  │    ├─ DatabaseRouter
          query.run()   │                     │    ├─ DatabaseSet: name -> SqlDatabase  -> drogon::orm::DbClient
                        │                     │    └─ RedisSet:    name -> RedisInstance -> drogon::nosql::RedisClient
                        v                     ├─ Graveyard (deferred client destruction)
              QueryBinding::submit            └─ Redis subscriber registry
                        │
     LazyQueryInspector (DBMS from the query's dynamic type, table, LazyOrm-generated SQL)
                        │
     DatabaseRouter -> DatabaseManager::lookup -> ExecutionEngine -> upstream DbClient
                        │                                               │ (pool, loops, timeouts)
     ExecutionLease (admission) ... SqlOperation ── ResultAdapter <──────┘
```

- **Ownership.** `Oven` holds the only owning reference to the runtime;
  `OvenContext` holds a `weak_ptr` plus the generation number. In-flight
  operations hold an `ExecutionLease` (a strong reference plus one count in
  the gate) until their callback has returned.
- **Admission and shutdown.** Submission increments the gate counter and then
  checks the accepting flag (two atomic operations, no lock). `shutdown()`
  clears the flag (all contexts stop working), waits until the counter is
  zero (callbacks included; optional timeout returns `TimedOut` and releases
  nothing), then releases Redis subscribers, Redis clients and SQL clients in
  that order and frees the process-wide slot. Statements of an already
  admitted transaction may still run during the drain.
- **Configuration replacement.** A new configuration is validated, its router
  built and its clients prepared (unchanged entries keep their client and
  pool) before one atomic topology swap. Operations keep the instance they
  were admitted with; retired clients die with their last operation.
- **No duplicate infrastructure.** Each database is exactly one upstream
  `DbClient` (its pool and event loops); Oven adds no executor, worker pool or
  scheduler. Callbacks run on upstream I/O threads.
- **Self-join hazard.** Upstream clients join their own loop threads on
  destruction; if the last reference drops on such a thread, `Graveyard`
  parks it and an application thread destroys it later.

### LazyOrm integration

lazy-orm-cpp and Oven are built together (`LAZYORM_WITH_OVEN`; Oven's CMake
adds the `third_party/lazy-orm-cpp` submodule and enables it). `AbstractLazy` and `JoinAbstract` hold
an `oven::QueryBinding` (context + running flag) and expose `run(callback)`,
`co_await run()`, `setContext()`, `isRunning()`; every concrete query type
gains an `explicit X(const oven::OvenContext&)` constructor. Oven receives the
query object itself and:

1. takes the DBMS from its dynamic type (`MariadbLazy`, `PostgreLazy`,
   `SqliteLazy`, `JoinMariadb`, `JoinPostgre`, `JoinSqlite`; generic `LazyOrm` takes the routed DBMS);
2. routes the logical table(s); a DBMS conflict or cross-database join is an
   error, never a conversion;
3. asks LazyOrm for the parameterized SQL of that dialect, on a copy with the
   physical table name when the mapping renames it.

A query object can run once at a time (`QueryAlreadyRunning`), becomes
runnable again just before its callback, and may be destroyed while running.

## Build

Requires CMake ≥ 3.20, a C++20 compiler (lazy-variant's `Result.h` uses
concepts; Oven's core/router/config/Redis headers stay C++17-compatible),
jsoncpp, hiredis and the client libraries of enabled drivers.

```bash
git clone --recurse-submodules https://github.com/Lazy-ORM/lazy-orm-oven.git
cd lazy-orm-oven
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j && ctest --test-dir build
```

Add `-Dorm_tests=ON` to also build and run LazyOrm's own tests.

Options: `OVEN_WITH_{SQLITE3,POSTGRESQL,MARIADB,REDIS,LAZYORM,JSON_CONFIG,YAML_CONFIG}`,
`OVEN_BUILD_TESTS`. Libraries are static (lazy-orm-cpp
and Oven reference each other). Upstream integration: `third_party/UPSTREAM.md`.

Server integration tests run when these are set (otherwise skipped):
`OVEN_TEST_MARIADB` / `OVEN_TEST_POSTGRES` = `host:port:user:password:database`,
`OVEN_TEST_REDIS` = `host:port` (uses Redis database 15).

## Scope

Implemented: Oven lifecycle and single-active enforcement, runtime
generations and contexts, lease-based admission and draining shutdown,
configuration validation/JSON/YAML/runtime replacement, `DatabaseRouter`
(strict/non-strict, schemas, DBMS conflicts, multi-table validation),
`DatabaseManager`, SQL execution for MariaDB/PostgreSQL/SQLite with
lossless parameter binding and result conversion, LazyOrm `run()` (callback
and coroutine) including joins and raw queries, SQL transactions
(foundation), Redis commands (async/sync/coroutine), MULTI/EXEC and Pub/Sub.

Not yet: `BULK_UPDATE` and `LazyTransaction` execution (multi-statement SQL is
rejected with `InvalidQuery`), typed PostgreSQL/SQLite result values (upstream
exposes no column types for them), Redis coroutine transactions.

After `cmake --install`, consumers use `find_package(lazyorm CONFIG REQUIRED)`
or `find_package(LazyOrmOven CONFIG REQUIRED)`; with LazyOrm integration either
one loads both packages, which must share an install prefix. Link
`lazyorm::lazyorm` to use LazyOrm's headers, `LazyOrmOven::oven` for Oven's, and
`LazyOrmOven::json` / `LazyOrmOven::yaml` for the loaders.
