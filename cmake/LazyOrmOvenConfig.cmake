# Package config for the installed combined build. Consumers use
# find_package(lazyorm), which includes this; the two libraries reference each
# other, so this package is not meant to be found on its own.
include(CMakeFindDependencyMacro)
# Drogon's FindFilesystem.cmake leaves CMAKE_CXX_STANDARD set to "" if the
# consumer never defined it, which breaks generation.
if(NOT DEFINED CMAKE_CXX_STANDARD)
    set(_lazyorm_oven_no_standard TRUE)
endif()
find_dependency(Drogon CONFIG PATHS "${CMAKE_CURRENT_LIST_DIR}/../Drogon" NO_DEFAULT_PATH)
if(_lazyorm_oven_no_standard)
    unset(CMAKE_CXX_STANDARD)
    unset(_lazyorm_oven_no_standard)
endif()
include("${CMAKE_CURRENT_LIST_DIR}/LazyOrmOvenTargets.cmake")
# The generated targets file reports lazyorm::lazyorm as missing and marks this
# package not found. lazyormConfig.cmake defines it right after including us.
unset(LazyOrmOven_FOUND)
unset(LazyOrmOven_NOT_FOUND_MESSAGE)
