# athrill3-hetero (docs/hetero.md). It has no CPU, so it is built by itself:
#   cmake -S src/hetero -B build-hetero && cmake --build build-hetero
cmake_minimum_required(VERSION 3.16)
project(athrill3_hetero LANGUAGES C CXX)
if(WIN32)
  message(FATAL_ERROR "athrill3-hetero is for macOS and Linux")
endif()
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
include(GNUInstallDirs)
find_package(Threads REQUIRED)

add_executable(athrill3-hetero athrill3_hetero.cpp athrill_conductor.cpp ../lib/shared_library.c)
target_compile_features(athrill3-hetero PRIVATE cxx_std_17)
target_compile_options(athrill3-hetero PRIVATE -Wall -Wextra)
target_include_directories(athrill3-hetero PRIVATE ../inc ../lib)
target_link_libraries(athrill3-hetero PRIVATE Threads::Threads ${CMAKE_DL_LIBS})

# Built by its name only: cmake --build build-hetero --target athrill_conductor_test
add_executable(athrill_conductor_test EXCLUDE_FROM_ALL ../../test/hetero/athrill_conductor_test.cpp athrill_conductor.cpp)
target_compile_features(athrill_conductor_test PRIVATE cxx_std_17)
target_compile_options(athrill_conductor_test PRIVATE -Wall -Wextra)
target_include_directories(athrill_conductor_test PRIVATE . ../inc)
target_link_libraries(athrill_conductor_test PRIVATE Threads::Threads)
add_executable(athrill_cpu_clock_test EXCLUDE_FROM_ALL ../../test/hetero/cpu_clock_test.cpp)
target_compile_features(athrill_cpu_clock_test PRIVATE cxx_std_17)
target_compile_options(athrill_cpu_clock_test PRIVATE -Wall -Wextra)
target_include_directories(athrill_cpu_clock_test PRIVATE ../main/machine ../inc)

install(TARGETS athrill3-hetero RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
