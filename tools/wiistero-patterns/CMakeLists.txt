# Desktop build of the relocated Wiistero patterns (tests + example). Not part of the 3DS game build.
#   cmake -S tools/wiistero-patterns -B build-patterns -DWIISTERO_DIR=<path to a Wiistero checkout>
#   cmake --build build-patterns && ctest --test-dir build-patterns --output-on-failure
cmake_minimum_required(VERSION 3.21)
project(glimmerdeep_wiistero_patterns LANGUAGES C CXX)

set(WIISTERO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../netlib/wiistero" CACHE PATH "Wiistero checkout (desktop build)")
set(WIISTERO_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(WIISTERO_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(WIISTERO_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(WIISTERO_BUILD_HARDWARE_TEST OFF CACHE BOOL "" FORCE)
add_subdirectory(${WIISTERO_DIR} wiistero-build)

enable_testing()
add_executable(test_patterns test_patterns.cpp)
target_link_libraries(test_patterns PRIVATE wiistero)
target_include_directories(test_patterns PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME patterns COMMAND test_patterns)

add_executable(patterns_example example_main.cpp)
target_link_libraries(patterns_example PRIVATE wiistero)
target_include_directories(patterns_example PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
