include(FetchContent)

FetchContent_Declare(
  Catch2
  GIT_REPOSITORY https://github.com/catchorg/Catch2.git
  GIT_TAG v3.16.1
  GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(Catch2)

add_executable(itchbook_tests
  test_endian.cpp
  test_flat_map.cpp
  test_histogram.cpp
  test_itch.cpp
  test_matching_engine.cpp
  test_order_book.cpp
  test_replay.cpp
  test_spsc_queue.cpp)
target_link_libraries(itchbook_tests PRIVATE
  itchbook::itchbook itchbook_options Catch2::Catch2WithMain)

# Sanitizer runtimes must be linked into Catch2 as well, or the test binary
# mixes instrumented and uninstrumented standard-library containers.
if(ITCHBOOK_SANITIZE)
  foreach(target Catch2 Catch2WithMain)
    target_compile_options(${target} PRIVATE -fsanitize=${ITCHBOOK_SANITIZE})
    target_link_options(${target} PRIVATE -fsanitize=${ITCHBOOK_SANITIZE})
  endforeach()
endif()

list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)
include(Catch)
catch_discover_tests(itchbook_tests)
