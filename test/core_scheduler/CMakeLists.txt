# Unit test of the core scheduler (src/main/athrill_core_scheduler.c), without a target:
#   cmake -S test/core_scheduler -B build-scheduler-test
#   cmake --build build-scheduler-test && ctest --test-dir build-scheduler-test --output-on-failure
cmake_minimum_required(VERSION 3.16)
project(athrill_core_scheduler_test C)

get_filename_component(ATHRILL_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(CMAKE_C_STANDARD 11)
add_executable(athrill_core_scheduler_test core_scheduler_test.c "${ATHRILL_ROOT}/src/main/athrill_core_scheduler.c")
target_include_directories(athrill_core_scheduler_test PRIVATE "${ATHRILL_ROOT}/src/inc" "${ATHRILL_ROOT}/src/main")
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(athrill_core_scheduler_test PRIVATE -O2 -g -Wall -Wextra)
endif()
enable_testing()
add_test(NAME athrill-core-scheduler COMMAND athrill_core_scheduler_test)
