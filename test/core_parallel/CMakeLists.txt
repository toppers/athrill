# Unit test of the cores in threads (src/main/athrill_core_parallel.c), without a target:
#   cmake -S test/core_parallel -B build-parallel-test
#   cmake --build build-parallel-test && ctest --test-dir build-parallel-test --output-on-failure
# With -DTHREAD_SANITIZER=ON the compiler's checks look for data races too.
cmake_minimum_required(VERSION 3.16)
project(athrill_core_parallel_test C)

get_filename_component(ATHRILL_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(CMAKE_C_STANDARD 11)
option(THREAD_SANITIZER "Look for data races" OFF)
find_package(Threads REQUIRED)
add_executable(athrill_core_parallel_test core_parallel_test.c "${ATHRILL_ROOT}/src/main/athrill_core_parallel.c")
target_include_directories(athrill_core_parallel_test PRIVATE "${ATHRILL_ROOT}/src/inc" "${ATHRILL_ROOT}/src/main")
target_compile_options(athrill_core_parallel_test PRIVATE -O2 -g -Wall -Wextra)
target_link_libraries(athrill_core_parallel_test PRIVATE Threads::Threads)
if(THREAD_SANITIZER)
    target_compile_options(athrill_core_parallel_test PRIVATE -fsanitize=thread)
    target_link_options(athrill_core_parallel_test PRIVATE -fsanitize=thread)
endif()
enable_testing()
add_test(NAME athrill-core-parallel COMMAND athrill_core_parallel_test)
