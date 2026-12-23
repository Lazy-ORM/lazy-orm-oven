# Integrates the official Drogon repository (third_party/drogon submodule).
#
# Drogon builds its ORM, Redis client and HTTP framework into one library
# target, `drogon` (alias Drogon::Drogon), and brings its own Trantor submodule
# (target `trantor`). Oven links it PRIVATE and includes only drogon/orm,
# drogon/nosql and trantor headers, in .cpp files and private headers. Drogon
# is built static, so an application only pulls in the objects it references.
# No upstream file is modified; everything below uses Drogon's own options.
# See third_party/UPSTREAM.md.

include_guard(GLOBAL)

set(OVEN_DROGON_DIR "${CMAKE_CURRENT_LIST_DIR}/../third_party/drogon")

# Trantor's TLS provider only serves Trantor's own TcpClient/TcpServer, which
# Oven never uses: database drivers do TLS themselves (libpq, libmysqlclient)
# and Redis goes through hiredis. Default to no TLS provider, which also drops
# the OpenSSL build dependency. Users may still override the cache entry.
if(NOT DEFINED TRANTOR_USE_TLS)
    set(TRANTOR_USE_TLS "none" CACHE STRING "TLS provider for trantor (Oven default: none)")
endif()

# A function, so that the generically named options set here (BUILD_TESTING,
# BUILD_SHARED_LIBS, ...) stay local to Drogon and do not leak into the parent.
function(oven_add_drogon)
    foreach(required CMakeLists.txt trantor/CMakeLists.txt)
        if(NOT EXISTS "${OVEN_DROGON_DIR}/${required}")
            message(FATAL_ERROR "third_party/drogon/${required} not found; "
                                "run `git submodule update --init --recursive`.")
        endif()
    endforeach()
    if(TARGET drogon OR TARGET trantor)
        message(FATAL_ERROR "A `drogon` or `trantor` target already exists; "
                            "lazy-orm-oven builds its own pinned copy.")
    endif()

    # Trantor predates CMP0077; without this its option() calls would discard
    # the plain variables set below.
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)

    set(BUILD_ORM ON)
    set(BUILD_MYSQL ${OVEN_WITH_MARIADB})
    set(BUILD_POSTGRESQL ${OVEN_WITH_POSTGRESQL})
    set(BUILD_SQLITE ${OVEN_WITH_SQLITE3})
    set(BUILD_REDIS ${OVEN_WITH_REDIS})

    set(BUILD_CTL OFF)
    set(BUILD_EXAMPLES OFF)
    set(BUILD_TESTING OFF)
    set(BUILD_DOC OFF)
    set(BUILD_BROTLI OFF)
    set(BUILD_YAML_CONFIG OFF)
    set(USE_SPDLOG OFF)
    set(CMAKE_DISABLE_FIND_PACKAGE_Doxygen ON)

    # Drogon's own Trantor submodule, never an installed one.
    set(USE_SUBMODULE ON)

    # Static, so there is exactly one copy of Trantor's thread-local event-loop
    # state and unreferenced HTTP framework objects are not linked.
    set(BUILD_SHARED_LIBS OFF)

    add_subdirectory("${OVEN_DROGON_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/upstream/drogon")

    set_target_properties(drogon trantor PROPERTIES POSITION_INDEPENDENT_CODE ON)

    # Drogon silently skips a driver whose client library is missing; Oven
    # would then report a driver it does not have, so fail here instead.
    get_target_property(linked drogon LINK_LIBRARIES)
    foreach(check
            "MARIADB|MySQL_lib|unofficial::libmariadb"
            "POSTGRESQL|pg_lib|pg_lib"
            "SQLITE3|SQLite3_lib|unofficial::sqlite3::sqlite3"
            "REDIS|Hiredis_lib|Hiredis_lib")
        string(REPLACE "|" ";" check "${check}")
        list(GET check 0 feature)
        list(GET check 1 first)
        list(GET check 2 second)
        if(OVEN_WITH_${feature} AND NOT first IN_LIST linked AND NOT second IN_LIST linked)
            message(FATAL_ERROR "OVEN_WITH_${feature} is ON but Drogon did not find its client library")
        endif()
    endforeach()
endfunction()

oven_add_drogon()
