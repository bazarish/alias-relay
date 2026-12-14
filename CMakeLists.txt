# Bazarish project (c) 2026
cmake_minimum_required(VERSION 3.20)
project(bazarish-alias-relay CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT TARGET bazarish_common)
    set(BAZARISH_COMMON_DIR "${CMAKE_CURRENT_SOURCE_DIR}/common" CACHE PATH
        "Path to the bazarish common library repository")
    if(NOT EXISTS "${BAZARISH_COMMON_DIR}/CMakeLists.txt")
        message(FATAL_ERROR "no common library at ${BAZARISH_COMMON_DIR}"
            " - run: git submodule update --init --recursive")
    endif()
    set(BAZARISH_WITH_CLIENT OFF CACHE BOOL "Build the client core library")
    add_subdirectory(${BAZARISH_COMMON_DIR} bazarish-common)
endif()

find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)
find_library(SQLCIPHER_LIBRARY NAMES sqlcipher REQUIRED)
find_path(SQLCIPHER_INCLUDE_DIR NAMES sqlcipher/sqlite3.h REQUIRED)

add_library(bazarish_registry_core STATIC
    src/core/Db.cpp
    src/core/ReadApi.cpp
    src/core/Registry.cpp
    src/core/RequestStats.cpp
)
target_include_directories(bazarish_registry_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/core)
target_include_directories(bazarish_registry_core PRIVATE ${SQLCIPHER_INCLUDE_DIR})
target_link_libraries(bazarish_registry_core PUBLIC Bazarish::Common Threads::Threads ${SQLCIPHER_LIBRARY} OpenSSL::Crypto)
target_compile_options(bazarish_registry_core PRIVATE -Wall -Wextra -Werror)

if(PROJECT_IS_TOP_LEVEL)
    add_library(bazarish_relay_lib STATIC
        src/relay/MasterOverI2p.cpp
        src/relay/Messages.cpp
        src/relay/Mirror.cpp
        src/relay/PublicPage.cpp
        src/relay/RelayKey.cpp
        src/relay/StatusPage.cpp
    )
    target_include_directories(bazarish_relay_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/relay)
    target_link_libraries(bazarish_relay_lib PUBLIC bazarish_registry_core)
    target_compile_options(bazarish_relay_lib PRIVATE -Wall -Wextra -Werror)

    add_executable(bazarish-alias-relay src/relay/Main.cpp)
    target_link_libraries(bazarish-alias-relay PRIVATE bazarish_relay_lib)
    target_compile_options(bazarish-alias-relay PRIVATE -Wall -Wextra -Werror)

    enable_testing()
    function(bazarish_relay_add_test name)
        add_executable(${name} tests/${name}.cpp)
        target_link_libraries(${name} PRIVATE bazarish_relay_lib)
        target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests
            ${BAZARISH_COMMON_DIR}/tests)
        target_compile_options(${name} PRIVATE -Wall -Wextra -Werror)
        add_test(NAME ${name} COMMAND ${name})
    endfunction()
    bazarish_relay_add_test(TestRegistry)
    bazarish_relay_add_test(TestRelay)
    bazarish_relay_add_test(TestReader)
    target_compile_definitions(TestRelay PRIVATE BAZARISH_RELAY_WEB_DIR="${CMAKE_CURRENT_SOURCE_DIR}/web")
endif()
