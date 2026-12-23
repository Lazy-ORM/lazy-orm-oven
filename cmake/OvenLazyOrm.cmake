# Resolves lazy-orm-cpp (when OVEN_WITH_LAZYORM) and lazy-variant (always).
#
# lazy-orm-cpp is the third_party/lazy-orm-cpp submodule and owns the only
# lazy-variant checkout (its own `lazy-variant` submodule). Exactly one
# lazy-variant may exist in the build: lazy-orm-cpp's query types and Oven's
# result conversion must agree on DbVariant's layout (ODR). Targets that already
# exist are reused (e.g. when lazy-orm-cpp is the top-level project).

include_guard(GLOBAL)

set(OVEN_LAZYORM_DIR "${CMAKE_CURRENT_LIST_DIR}/../third_party/lazy-orm-cpp")

# A function, so that the settings below stay local.
function(oven_add_lazyorm)
    set(hint "run `git submodule update --init --recursive`")
    # Use the pinned submodules, never an installed lazyvariant.
    set(CMAKE_DISABLE_FIND_PACKAGE_lazyvariant ON)

    if(OVEN_WITH_LAZYORM AND NOT TARGET lazyorm)
        if(NOT EXISTS "${OVEN_LAZYORM_DIR}/CMakeLists.txt")
            message(FATAL_ERROR "third_party/lazy-orm-cpp not found; ${hint}.")
        endif()
        file(STRINGS "${OVEN_LAZYORM_DIR}/CMakeLists.txt" integration REGEX "LAZYORM_WITH_OVEN")
        if(NOT integration)
            message(FATAL_ERROR
                "The checked-out third_party/lazy-orm-cpp has no Oven integration "
                "(LAZYORM_WITH_OVEN). Run `git submodule update --init --recursive`.")
        endif()
        if(BUILD_SHARED_LIBS)
            message(FATAL_ERROR
                "The combined lazy-orm-cpp + lazy-orm-oven build requires static libraries "
                "(the two projects reference each other).")
        endif()
        # A normal variable, not a cache entry: nothing stays behind when the
        # build directory is reconfigured differently.
        set(LAZYORM_WITH_OVEN ON)
        add_subdirectory("${OVEN_LAZYORM_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/lazy-orm-cpp")
    endif()

    if(OVEN_WITH_LAZYORM AND TARGET lazyorm)
        # Added by the enclosing build, or by us just now.
        get_target_property(links lazyorm LINK_LIBRARIES)
        # The entry is wrapped in $<BUILD_INTERFACE:...>.
        if(NOT links MATCHES "LazyOrmOven::oven")
            message(FATAL_ERROR
                "The `lazyorm` target was configured without the Oven integration. "
                "Set LAZYORM_WITH_OVEN=ON before adding it, or set OVEN_WITH_LAZYORM=OFF.")
        endif()
    endif()

    if(NOT TARGET lazyvariant::lazyvariant AND NOT TARGET lazyvariant)
        if(NOT EXISTS "${OVEN_LAZYORM_DIR}/lazy-variant/CMakeLists.txt")
            message(FATAL_ERROR "third_party/lazy-orm-cpp/lazy-variant not found; ${hint}.")
        endif()
        add_subdirectory("${OVEN_LAZYORM_DIR}/lazy-variant"
                         "${CMAKE_CURRENT_BINARY_DIR}/lazy-variant")
    endif()
endfunction()

oven_add_lazyorm()

if(NOT TARGET lazyvariant::lazyvariant)
    add_library(lazyvariant::lazyvariant ALIAS lazyvariant)
endif()
