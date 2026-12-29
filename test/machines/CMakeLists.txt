# Tests of the shared time of several machines (docs/multi-instance.md). They need no CPU:
#   cmake -S test/machines -B build-machines && cmake --build build-machines && ctest --test-dir build-machines
cmake_minimum_required(VERSION 3.16)
project(athrill_machines_test LANGUAGES C CXX)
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

# athrill3's side of the device bus, with a small bus for tests. With that of athrill-device:
#   build-machines/athrill_device_bus_test <athrill_device_bus library>
add_library(athrill_bus_check MODULE athrill_bus_check.cpp)
set_target_properties(athrill_bus_check PROPERTIES PREFIX "" SUFFIX ".so")
add_executable(athrill_device_bus_test athrill_device_bus_test.cpp ../../src/main/machine_modules.cpp
  ../../src/main/snapshot/store.cpp ../../src/main/snapshot/manifest.cpp
  ../../src/main/device_bus_host.cpp ../../src/main/physics_host.cpp ../../src/main/athrill_conductor.cpp
  ../../src/lib/shared_library.c)
foreach(target athrill_bus_check athrill_device_bus_test)
  target_compile_features(${target} PRIVATE cxx_std_17)
  target_compile_options(${target} PRIVATE -Wall -Wextra)
  target_include_directories(${target} PRIVATE ../../src/main ../../src/inc ../../src/lib)
  target_link_libraries(${target} PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
endforeach()
add_test(NAME athrill_device_bus_test COMMAND athrill_device_bus_test $<TARGET_FILE:athrill_bus_check>)
set_tests_properties(athrill_device_bus_test PROPERTIES TIMEOUT 120)

# athrill3's side of the physics, with a small world for tests
add_library(athrill_physics_check MODULE athrill_physics_check.cpp)
set_target_properties(athrill_physics_check PROPERTIES PREFIX "" SUFFIX ".so")
add_executable(athrill_physics_test athrill_physics_test.cpp ../../src/main/machine_modules.cpp
  ../../src/main/snapshot/store.cpp ../../src/main/snapshot/manifest.cpp
  ../../src/main/device_bus_host.cpp ../../src/main/physics_host.cpp ../../src/main/athrill_conductor.cpp
  ../../src/lib/shared_library.c)
foreach(test athrill_device_bus_test athrill_physics_test)
	target_sources(${test} PRIVATE ../../src/main/test/test_file.cpp ../../src/main/test/test_run.cpp
		../../src/main/process_copy.cpp ../../src/main/test/test_copies.cpp
		../../src/main/test/test_report.cpp)
	if(WIN32)
		target_sources(${test} PRIVATE ../../src/lib/winsock_wrapper/winsock_wrapper.c)
		target_link_libraries(${test} PRIVATE ws2_32)
	else()
		target_sources(${test} PRIVATE ../../src/main/console_server.cpp)
	endif()
endforeach()
foreach(target athrill_physics_check athrill_physics_test)
  target_compile_features(${target} PRIVATE cxx_std_17)
  target_compile_options(${target} PRIVATE -Wall -Wextra)
  target_include_directories(${target} PRIVATE ../../src/main ../../src/inc ../../src/lib)
  target_link_libraries(${target} PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
endforeach()
add_test(NAME athrill_physics_test
  COMMAND athrill_physics_test $<TARGET_FILE:athrill_physics_check> $<TARGET_FILE:athrill_bus_check>)
set_tests_properties(athrill_physics_test PROPERTIES TIMEOUT 60)
