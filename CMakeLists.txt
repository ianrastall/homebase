cmake_minimum_required(VERSION 3.28)
project(OpenChessDb VERSION 0.1.0 LANGUAGES C CXX)

option(OCDB_BUILD_GUI "Build the Qt desktop application" ON)
option(OCDB_REQUIRE_MSVC_1452 "Require the production MSVC 14.52 toolset" OFF)

if(OCDB_REQUIRE_MSVC_1452 AND NOT (CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND MSVC_VERSION EQUAL 1952))
    message(FATAL_ERROR "This preset requires MSVC 14.52. Open the x64 developer environment with vcvars64.bat -vcvars_ver=14.52 before configuring.")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Older CMake releases still use the preview switch for MSVC's C++23 mode.
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND MSVC_VERSION GREATER_EQUAL 1952)
    set(CMAKE_CXX23_STANDARD_COMPILE_OPTION "/std:c++23")
endif()

function(ocdb_set_warnings target)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        target_compile_options(${target} PRIVATE /W4 /utf-8 "$<$<COMPILE_LANGUAGE:CXX>:/permissive-;/Zc:__cplusplus>")
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

include(CTest)

add_subdirectory(core)
add_subdirectory(core_c)
add_subdirectory(cli)

if(OCDB_BUILD_GUI)
    find_package(Qt6 6.12 REQUIRED COMPONENTS Core Gui Widgets Svg)
    if(Qt6_VERSION VERSION_GREATER_EQUAL 6.13)
        message(FATAL_ERROR "Homebase requires a Qt 6.12.x kit. Found Qt ${Qt6_VERSION}.")
    endif()
    add_subdirectory(services)
    add_subdirectory(viewmodels)
    add_subdirectory(app)
endif()

if(BUILD_TESTING)
    find_package(Catch2 3 CONFIG REQUIRED)
    add_subdirectory(tests)
endif()
