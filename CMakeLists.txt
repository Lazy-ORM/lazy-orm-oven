cmake_minimum_required(VERSION 3.20)
project(lazy-orm-oven VERSION 0.1.0 LANGUAGES CXX)

# Guard against the lazy-orm-cpp <-> lazy-orm-oven circular inclusion: when
# lazy-orm-cpp is configured from here it must not add this project again.
set(LAZY_ORM_OVEN_CONFIGURING ON)

set(OVEN_IS_TOP_LEVEL OFF)
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    set(OVEN_IS_TOP_LEVEL ON)
endif()

# lazy-variant's public headers (Result.h) use C++20 concepts, so every
# translation unit that sees the public result type is C++20. Oven's core,
# routing, configuration and Redis headers stay C++17-compatible.
if(NOT CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 20)
endif()
if(CMAKE_CXX_STANDARD LESS 20)
    message(FATAL_ERROR "lazy-orm-oven requires C++20 (lazy-variant's public headers use C++20 concepts)")
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# -----------------------------------------------------------------------------
# Options
# -----------------------------------------------------------------------------
option(OVEN_WITH_SQLITE3 "Build the SQLite3 driver (Drogon ORM)" ON)
option(OVEN_WITH_POSTGRESQL "Build the PostgreSQL driver (Drogon ORM)" ON)
option(OVEN_WITH_MARIADB "Build the MariaDB/MySQL driver (Drogon ORM)" ON)
option(OVEN_WITH_REDIS "Build the Redis module (Drogon NoSQL)" ON)
option(OVEN_WITH_LAZYORM "Build the direct lazy-orm-cpp integration" ON)
option(OVEN_WITH_JSON_CONFIG "Build the JSON configuration loader (jsoncpp)" ON)
option(OVEN_WITH_YAML_CONFIG "Build the YAML configuration loader (yaml-cpp)" ON)
option(OVEN_BUILD_TESTS "Build lazy-orm-oven tests" ${OVEN_IS_TOP_LEVEL})

# Static on purpose: lazy-orm-cpp and lazy-orm-oven reference each other, and
# CMake only permits cyclic dependencies between static libraries.
set(OVEN_LIBRARY_TYPE STATIC)

# Before anything that uses CMAKE_INSTALL_*.
include(GNUInstallDirs)

include(cmake/OvenUpstream.cmake)
include(cmake/OvenLazyOrm.cmake)

# -----------------------------------------------------------------------------
# Generated feature header (public)
# -----------------------------------------------------------------------------
foreach(feature SQLITE3 POSTGRESQL MARIADB REDIS LAZYORM)
    if(OVEN_WITH_${feature})
        set(OVEN_HAS_${feature} 1)
    else()
        set(OVEN_HAS_${feature} 0)
    endif()
endforeach()
configure_file(cmake/Features.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/oven/Features.h" @ONLY)

# -----------------------------------------------------------------------------
# Core library
# -----------------------------------------------------------------------------
set(OVEN_SOURCES
    src/core/Error.cpp
    src/core/Dbms.cpp
    src/core/AdmissionGate.cpp
    src/core/CallbackScope.cpp
    src/core/Graveyard.cpp
    src/core/RuntimeState.cpp
    src/core/Oven.cpp
    src/core/OvenContext.cpp
    src/config/Config.cpp
    src/routing/DatabaseRouter.cpp
    src/sql/SqlDatabase.cpp
    src/sql/DatabaseManager.cpp
    src/sql/ParameterBinder.cpp
    src/sql/ResultAdapter.cpp
    src/sql/ExecutionEngine.cpp
    src/sql/Database.cpp
    src/sql/Transaction.cpp
)

if(OVEN_WITH_REDIS)
    list(APPEND OVEN_SOURCES
        src/redis/Reply.cpp
        src/redis/RedisInstance.cpp
        src/redis/RedisManager.cpp
        src/redis/RedisClient.cpp
    )
endif()

if(OVEN_WITH_LAZYORM)
    list(APPEND OVEN_SOURCES
        src/lazy/LazyQueryInspector.cpp
        src/lazy/QueryBinding.cpp
    )
endif()

add_library(lazy-orm-oven ${OVEN_LIBRARY_TYPE} ${OVEN_SOURCES})
add_library(LazyOrmOven::oven ALIAS lazy-orm-oven)

target_include_directories(lazy-orm-oven
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/generated>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)

target_compile_features(lazy-orm-oven PUBLIC cxx_std_20)
set_target_properties(lazy-orm-oven PROPERTIES POSITION_INDEPENDENT_CODE ON EXPORT_NAME oven)

# lazy-variant's Result is the public result type. Upstream (Drogon, Trantor)
# and lazy-orm-cpp are implementation details: PRIVATE. Trantor is reached
# through Drogon's own (public) dependency on it, never named here.
target_link_libraries(lazy-orm-oven
    PUBLIC
        lazyvariant::lazyvariant
    PRIVATE
        Drogon::Drogon)

# BUILD_INTERFACE: lazyorm is exported by its own package, which also links back
# to this library. The installed usage requirement is added by
# LazyOrmOvenConfig.cmake once both target files are loaded, so that neither
# exported target file refers to the other.
if(OVEN_WITH_LAZYORM)
    target_link_libraries(lazy-orm-oven PRIVATE $<BUILD_INTERFACE:lazyorm::lazyorm>)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(lazy-orm-oven PRIVATE -Wall -Wextra)
endif()

# -----------------------------------------------------------------------------
# Optional configuration loaders (the core never depends on JSON or YAML)
# -----------------------------------------------------------------------------
if(OVEN_WITH_JSON_CONFIG)
    # jsoncpp is already a hard dependency of Drogon, which resolves it
    # (directory-scoped Jsoncpp_lib) and links it publicly. Use exactly that
    # jsoncpp instead of resolving a second one.
    add_library(lazy-orm-oven-json ${OVEN_LIBRARY_TYPE} src/config/JsonConfig.cpp)
    add_library(LazyOrmOven::json ALIAS lazy-orm-oven-json)
    set_target_properties(lazy-orm-oven-json PROPERTIES EXPORT_NAME json)
    target_include_directories(lazy-orm-oven-json PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(lazy-orm-oven-json PUBLIC lazy-orm-oven PRIVATE Drogon::Drogon)
    set_target_properties(lazy-orm-oven-json PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

if(OVEN_WITH_YAML_CONFIG)
    find_package(yaml-cpp CONFIG QUIET)
    if(yaml-cpp_FOUND)
        add_library(lazy-orm-oven-yaml ${OVEN_LIBRARY_TYPE} src/config/YamlConfig.cpp)
        add_library(LazyOrmOven::yaml ALIAS lazy-orm-oven-yaml)
        set_target_properties(lazy-orm-oven-yaml PROPERTIES EXPORT_NAME yaml)
        target_include_directories(lazy-orm-oven-yaml PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        if(TARGET yaml-cpp::yaml-cpp)
            target_link_libraries(lazy-orm-oven-yaml PUBLIC lazy-orm-oven PRIVATE yaml-cpp::yaml-cpp)
        else()
            target_link_libraries(lazy-orm-oven-yaml PUBLIC lazy-orm-oven PRIVATE yaml-cpp)
        endif()
        set_target_properties(lazy-orm-oven-yaml PROPERTIES POSITION_INDEPENDENT_CODE ON)
    else()
        message(STATUS "lazy-orm-oven: yaml-cpp not found, YAML configuration loader disabled")
        set(OVEN_WITH_YAML_CONFIG OFF)
    endif()
endif()

message(STATUS "lazy-orm-oven: SQLite3=${OVEN_WITH_SQLITE3} PostgreSQL=${OVEN_WITH_POSTGRESQL} "
               "MariaDB=${OVEN_WITH_MARIADB} Redis=${OVEN_WITH_REDIS} LazyOrm=${OVEN_WITH_LAZYORM} "
               "JSON=${OVEN_WITH_JSON_CONFIG} YAML=${OVEN_WITH_YAML_CONFIG}")

# -----------------------------------------------------------------------------
# Install (headers, libraries, package config)
# -----------------------------------------------------------------------------
set(OVEN_INSTALL_CMAKEDIR "${CMAKE_INSTALL_LIBDIR}/cmake/LazyOrmOven")
set(OVEN_INSTALL_TARGETS lazy-orm-oven)
set(OVEN_HAS_JSON_LOADER 0)
set(OVEN_HAS_YAML_LOADER 0)
if(TARGET lazy-orm-oven-json)
    list(APPEND OVEN_INSTALL_TARGETS lazy-orm-oven-json)
    set(OVEN_HAS_JSON_LOADER 1)
endif()
if(TARGET lazy-orm-oven-yaml)
    list(APPEND OVEN_INSTALL_TARGETS lazy-orm-oven-yaml)
    set(OVEN_HAS_YAML_LOADER 1)
endif()
# Whether lazy-variant is built (and so installed) here, or an installed one
# was picked up by an enclosing build.
get_target_property(_oven_variant_imported lazyvariant::lazyvariant IMPORTED)
if(_oven_variant_imported)
    set(OVEN_BUNDLED_VARIANT 0)
else()
    set(OVEN_BUNDLED_VARIANT 1)
endif()

install(DIRECTORY include/oven DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/generated/oven/Features.h"
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/oven)
install(TARGETS ${OVEN_INSTALL_TARGETS} EXPORT LazyOrmOvenTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(EXPORT LazyOrmOvenTargets
    FILE LazyOrmOvenTargets.cmake
    NAMESPACE LazyOrmOven::
    DESTINATION ${OVEN_INSTALL_CMAKEDIR})
include(CMakePackageConfigHelpers)
configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/LazyOrmOvenConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/LazyOrmOvenConfig.cmake"
    INSTALL_DESTINATION "${OVEN_INSTALL_CMAKEDIR}"
)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/LazyOrmOvenConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/LazyOrmOvenConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/LazyOrmOvenConfigVersion.cmake"
    DESTINATION ${OVEN_INSTALL_CMAKEDIR})

if(OVEN_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

set(LAZY_ORM_OVEN_CONFIGURING OFF)
