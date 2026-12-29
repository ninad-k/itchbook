include(FetchContent)

set(PYBIND11_FINDPYTHON ON)
FetchContent_Declare(
  pybind11
  GIT_REPOSITORY https://github.com/pybind/pybind11.git
  GIT_TAG v3.1.0
  GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(pybind11)

pybind11_add_module(itchbook_python bindings.cpp)
set_target_properties(itchbook_python PROPERTIES OUTPUT_NAME itchbook)
target_link_libraries(itchbook_python PRIVATE itchbook::itchbook)

if(ITCHBOOK_BUILD_TESTS)
  add_test(NAME python_bindings
    COMMAND ${Python_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_bindings.py)
  add_test(NAME python_example
    COMMAND ${Python_EXECUTABLE} ${PROJECT_SOURCE_DIR}/examples/backtest.py --messages 200000)
  set_tests_properties(python_bindings python_example PROPERTIES
    ENVIRONMENT "PYTHONPATH=$<TARGET_FILE_DIR:itchbook_python>")
endif()
