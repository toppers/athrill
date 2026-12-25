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

add_executable(athrill3-hetero athrill3_hetero.cpp ../lib/shared_library.c)
target_compile_features(athrill3-hetero PRIVATE cxx_std_17)
target_compile_options(athrill3-hetero PRIVATE -Wall -Wextra)
target_include_directories(athrill3-hetero PRIVATE ../inc ../lib)
target_link_libraries(athrill3-hetero PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
install(TARGETS athrill3-hetero RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
