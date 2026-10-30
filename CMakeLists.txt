cmake_minimum_required(VERSION 3.28)
project(ps2emu LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_library(ps2_warnings INTERFACE)
target_compile_options(ps2_warnings INTERFACE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)

add_subdirectory(src)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
