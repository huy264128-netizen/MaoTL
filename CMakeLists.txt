cmake_minimum_required(VERSION 3.25)
project(MaoTL LANGUAGES CXX)

include(FetchContent)
FetchContent_Declare(asio
    URL https://codeload.github.com/chriskohlhoff/asio/tar.gz/refs/tags/asio-1-38-2
    URL_HASH SHA256=9f2648fa483e58a6bf848d970ee0ea650ca19ed7769dfa520ed4f7b8d27af1db
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(asio)
find_package(Threads REQUIRED)

file(GLOB_RECURSE MAOTL_SOURCES CONFIGURE_DEPENDS
"${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_library(MaoTL ${MAOTL_SOURCES})
add_library(MaoTL::MaoTL ALIAS MaoTL)

target_compile_features(MaoTL PUBLIC cxx_std_26)
target_include_directories(MaoTL PUBLIC include)
target_include_directories(MaoTL SYSTEM PUBLIC "${asio_SOURCE_DIR}/include")
target_compile_definitions(MaoTL PUBLIC ASIO_STANDALONE)
target_link_libraries(MaoTL PUBLIC Threads::Threads)
if(WIN32)
    target_link_libraries(MaoTL PUBLIC ws2_32 mswsock)
endif()

target_compile_options(MaoTL PUBLIC
    $<$<CXX_COMPILER_ID:GNU>:-freflection>
    $<$<CXX_COMPILER_ID:Clang>:-freflection-latest>
    $<$<CXX_COMPILER_ID:Clang>:-fexpansion-statements>
    $<$<CXX_COMPILER_ID:MSVC>:/Zc:__cplusplus /utf-8>
)

if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_CXX_EXTENSIONS OFF)

    add_executable(MaoTL_test
        tests/main.cpp
        tests/collision.cpp
        tests/serde.cpp
        tests/list.cpp
        tests/list_ranges.cpp
        tests/cmd_channel.cpp
        tests/rpc.cpp
        tests/dynamic_reflection.cpp
        tests/network.cpp
        tests/atomic_bitset.cpp
    )
    target_link_libraries(MaoTL_test PRIVATE MaoTL::MaoTL)
    target_compile_options(MaoTL_test PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra>
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
    )
endif()
