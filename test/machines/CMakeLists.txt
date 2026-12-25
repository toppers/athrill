# Tests of the shared time of several machines (docs/multi-instance.md). They need no CPU:
#   cmake -S test/machines -B build-machines && cmake --build build-machines && ctest --test-dir build-machines
cmake_minimum_required(VERSION 3.16)
project(athrill_machines_test LANGUAGES CXX)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
find_package(Threads REQUIRED)
enable_testing()

add_executable(athrill_conductor_test athrill_conductor_test.cpp ../../src/main/athrill_conductor.cpp)
add_executable(athrill_cpu_clock_test cpu_clock_test.cpp)
foreach(test athrill_conductor_test athrill_cpu_clock_test)
  target_compile_features(${test} PRIVATE cxx_std_17)
  target_compile_options(${test} PRIVATE -Wall -Wextra)
  target_include_directories(${test} PRIVATE ../../src/main ../../src/main/machine ../../src/inc)
  target_link_libraries(${test} PRIVATE Threads::Threads)
  add_test(NAME ${test} COMMAND ${test})
endforeach()

# For run.py --time-check: looks whether the machines keep the shared time
add_library(athrill_time_check MODULE athrill_time_check.cpp ../../src/main/athrill_conductor.cpp)
set_target_properties(athrill_time_check PROPERTIES PREFIX "" SUFFIX ".so")
target_compile_features(athrill_time_check PRIVATE cxx_std_17)
target_compile_options(athrill_time_check PRIVATE -Wall -Wextra)
target_include_directories(athrill_time_check PRIVATE ../../src/main ../../src/inc)
target_link_libraries(athrill_time_check PRIVATE Threads::Threads)
