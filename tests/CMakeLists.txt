find_package(Catch2 3 CONFIG QUIET)
if(NOT Catch2_FOUND)
    include(FetchContent)
    FetchContent_Declare(Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG v3.5.2)
    FetchContent_MakeAvailable(Catch2)
    list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
endif()
include(Catch)

function(oven_add_test name)
    cmake_parse_arguments(ARG "" "RESOURCE_LOCK" "SOURCES;LIBS" ${ARGN})
    set(lock)
    if(ARG_RESOURCE_LOCK)
        set(lock RESOURCE_LOCK ${ARG_RESOURCE_LOCK})
    endif()
    add_executable(${name} ${ARG_SOURCES})
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(${name} PRIVATE lazy-orm-oven Catch2::Catch2WithMain ${ARG_LIBS})
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${name} PRIVATE -Wall -Wextra)
    endif()
    # Each executable is one process: Oven allows one active instance per
    # process, so tests inside a file run sequentially by design.
    catch_discover_tests(${name} TEST_PREFIX "${name}: "
        PROPERTIES SKIP_RETURN_CODE 4 ${lock}
                   ENVIRONMENT "OVEN_TEST_TMPDIR=${CMAKE_CURRENT_BINARY_DIR}")
endfunction()

oven_add_test(oven_lifecycle_tests SOURCES lifecycle_tests.cpp)
oven_add_test(oven_router_tests SOURCES router_tests.cpp)
oven_add_test(oven_sql_sqlite_tests SOURCES sql_sqlite_tests.cpp)
oven_add_test(oven_concurrency_tests SOURCES concurrency_tests.cpp)
if(OVEN_WITH_LAZYORM)
    oven_add_test(oven_sql_server_tests SOURCES sql_server_tests.cpp LIBS lazyorm::lazyorm)
else()
    oven_add_test(oven_sql_server_tests SOURCES sql_server_tests.cpp)
endif()

set(_oven_config_libs)
set(_oven_config_defs)
if(TARGET lazy-orm-oven-json)
    list(APPEND _oven_config_libs lazy-orm-oven-json)
    list(APPEND _oven_config_defs OVEN_TEST_JSON=1)
endif()
if(TARGET lazy-orm-oven-yaml)
    list(APPEND _oven_config_libs lazy-orm-oven-yaml)
    list(APPEND _oven_config_defs OVEN_TEST_YAML=1)
endif()
oven_add_test(oven_config_tests SOURCES config_tests.cpp LIBS ${_oven_config_libs})
target_compile_definitions(oven_config_tests PRIVATE ${_oven_config_defs})

if(OVEN_WITH_LAZYORM)
    oven_add_test(oven_coroutine_tests SOURCES coroutine_tests.cpp LIBS lazyorm::lazyorm)
else()
    oven_add_test(oven_coroutine_tests SOURCES coroutine_tests.cpp)
endif()

if(OVEN_WITH_LAZYORM)
    oven_add_test(oven_lazyorm_tests SOURCES lazyorm_tests.cpp LIBS lazyorm::lazyorm)
endif()

if(OVEN_WITH_REDIS)
    # The Redis tests share keys on one server: never run two at once.
    oven_add_test(oven_redis_tests SOURCES redis_tests.cpp RESOURCE_LOCK redis)
endif()

# Oven's core, routing, configuration and Redis headers must stay usable
# from C++17 translation units (only lazy-variant's Result needs C++20).
add_library(oven_cxx17_header_check OBJECT cxx17_headers.cpp)
target_include_directories(oven_cxx17_header_check PRIVATE
    $<TARGET_PROPERTY:lazy-orm-oven,INTERFACE_INCLUDE_DIRECTORIES>)
set_target_properties(oven_cxx17_header_check PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
