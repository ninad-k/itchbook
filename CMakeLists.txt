cmake_minimum_required(VERSION 3.22)

project(itchbook
  VERSION 0.1.0
  DESCRIPTION "Limit order book and NASDAQ ITCH 5.0 market-data replay engine"
  LANGUAGES CXX)

option(ITCHBOOK_BUILD_TESTS "Build unit tests" ON)
option(ITCHBOOK_BUILD_TOOLS "Build command-line tools and benchmarks" ON)
option(ITCHBOOK_BUILD_PYTHON "Build the Python bindings" OFF)
option(ITCHBOOK_WERROR "Treat compiler warnings as errors" OFF)
set(ITCHBOOK_SANITIZE "" CACHE STRING "Sanitizers to enable, e.g. address,undefined or thread")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Warning and sanitizer flags live on an interface target so that every
# first-party target gets them and third-party code does not.
add_library(itchbook_options INTERFACE)
if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  target_compile_options(itchbook_options INTERFACE /W4 /permissive-)
  if(ITCHBOOK_WERROR)
    target_compile_options(itchbook_options INTERFACE /WX)
  endif()
else()
  target_compile_options(itchbook_options INTERFACE -Wall -Wextra -Wpedantic -Wshadow)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    # At -O3 GCC reports false positives from inside libstdc++'s inlined
    # std::vector growth path (GCC bug 100366 and relatives). The same code is
    # clean under AddressSanitizer, which checks real bounds at run time.
    target_compile_options(itchbook_options INTERFACE -Wno-array-bounds -Wno-stringop-overflow)
  endif()
  if(ITCHBOOK_WERROR)
    target_compile_options(itchbook_options INTERFACE -Werror)
  endif()
endif()

if(ITCHBOOK_SANITIZE)
  target_compile_options(itchbook_options INTERFACE
    -fsanitize=${ITCHBOOK_SANITIZE} -fno-omit-frame-pointer -fno-sanitize-recover=all)
  target_link_options(itchbook_options INTERFACE -fsanitize=${ITCHBOOK_SANITIZE})
endif()

find_package(Threads REQUIRED)

add_library(itchbook STATIC
  src/book_builder.cpp
  src/clock.cpp
  src/generator.cpp
  src/mapped_file.cpp
  src/matching_engine.cpp
  src/order_book.cpp
  src/replay.cpp)
add_library(itchbook::itchbook ALIAS itchbook)
target_include_directories(itchbook PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(itchbook PUBLIC Threads::Threads PRIVATE itchbook_options)
set_target_properties(itchbook PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(ITCHBOOK_BUILD_TOOLS)
  add_subdirectory(tools)
endif()

if(ITCHBOOK_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

if(ITCHBOOK_BUILD_PYTHON)
  add_subdirectory(python)
endif()
