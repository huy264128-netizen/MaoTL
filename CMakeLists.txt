cmake_minimum_required(VERSION 3.25)
project(MaoTL LANGUAGES CXX)

file(GLOB_RECURSE MAOTL_SOURCES CONFIGURE_DEPENDS
"${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_library(MaoTL ${MAOTL_SOURCES})
add_library(MaoTL::MaoTL ALIAS MaoTL)

target_compile_features(MaoTL PUBLIC cxx_std_26)
target_include_directories(MaoTL PUBLIC include)

target_compile_options(MaoTL PUBLIC
    $<$<CXX_COMPILER_ID:GNU>:-freflection>
    $<$<CXX_COMPILER_ID:Clang>:-freflection-latest>
    $<$<CXX_COMPILER_ID:Clang>:-fexpansion-statements>
    $<$<CXX_COMPILER_ID:MSVC>:/Zc:__cplusplus /utf-8>
)

if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_CXX_EXTENSIONS OFF)

    add_executable(MaoTL_test tests/main.cpp)
    target_link_libraries(MaoTL_test PRIVATE MaoTL::MaoTL)
    target_compile_options(MaoTL_test PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra>
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
    )
endif()
