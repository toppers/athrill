cmake_minimum_required(VERSION 3.16)
project(athrill_snapshot LANGUAGES C CXX)
find_package(Threads REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
enable_testing()

set(main ../../src/main)
add_executable(snapshot_cpu cpu.cpp
  ${main}/test/test_file.cpp ${main}/test/test_run.cpp ${main}/test/test_report.cpp
  ${main}/process_copy.cpp ${main}/test/test_copies.cpp
  ${main}/machine_modules.cpp ${main}/snapshot/store.cpp ${main}/snapshot/manifest.cpp
  ${main}/machine_cli.cpp ${main}/athrill_conductor.cpp
  ${main}/device_bus_host.cpp ${main}/physics_host.cpp ../../src/lib/shared_library.c)
target_compile_definitions(snapshot_cpu PRIVATE ATHRILL_ENABLE_MULTI_INSTANCE ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE)
target_link_libraries(snapshot_cpu PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
  target_sources(snapshot_cpu PRIVATE ../../src/lib/winsock_wrapper/winsock_wrapper.c)
  target_link_libraries(snapshot_cpu PRIVATE ws2_32)
else()
  target_sources(snapshot_cpu PRIVATE ${main}/console_server.cpp)
endif()
add_library(snapshot_world MODULE world.cpp)
add_library(no_state MODULE world.cpp)
target_compile_definitions(no_state PRIVATE NO_STATE)
add_executable(sha256 sha256.cpp)
add_test(NAME sha256 COMMAND sha256)
foreach(target snapshot_cpu snapshot_world no_state sha256)
  target_compile_features(${target} PRIVATE cxx_std_17)
  target_include_directories(${target} PRIVATE ${main} ../../src/inc ../../src/lib)
  if(NOT WIN32)
    target_compile_options(${target} PRIVATE -Wall -Wextra)
  endif()
endforeach()
add_test(NAME snapshot COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/run.py
  $<TARGET_FILE:snapshot_cpu> $<TARGET_FILE:snapshot_world> $<TARGET_FILE:no_state>)
set_tests_properties(snapshot PROPERTIES TIMEOUT 60)

set(core "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set(arm "${core}/../athrill-target-arm926/src")
set(device "${core}/../athrill-device")
set(ATHRILL_ARM_COMMON_DIR "${core}/../athrill-arm-common" CACHE PATH "athrill-arm-common checkout")
set(common "${ATHRILL_ARM_COMMON_DIR}/include")
if(NOT IS_DIRECTORY "${arm}" OR NOT EXISTS "${device}/tools/state_fields.py" OR NOT IS_DIRECTORY "${common}")
  add_test(NAME state-fields COMMAND "${Python3_EXECUTABLE}" -c
    "import sys; print('Skipping state fields: need athrill-target-arm926, athrill-arm-common and athrill-device.'); sys.exit(77)")
else()
  # Use the ARM926 headers and the settings for a machine in a group.
  set(src "${core}/src")
  set(includes "${src}/inc" "${src}/lib" "${src}/osdep" "${src}" "${src}/lib/dwarf"
    "${src}/cpu" "${src}/device/mpu" "${src}/debugger/interaction" "${src}/debugger/interaction/inc"
    "${src}/debugger/executor" "${src}/main" "${common}" "${device}/include"
    "${arm}/cpu" "${arm}/cpu/config" "${arm}/cpu/decoder" "${arm}/cpu/exec" "${arm}/device"
    "${arm}/debugger/interaction/inc" "${src}/bus")
  set(defines ATHRILL_ENABLE_MULTI_INSTANCE ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE ATHRILL_TARGET_HAS_STATE
    ATHRILL_ADDRESS_WIDTH=32 ATHRILL_TARGET_BATCH_CLOCKS=8192U CPUEMU_CLOCK_BUG_FIX SEARCH_REGION_OPTIMIZE
    DISABLE_BUS_ACCESS_LOG OPTIMIZE_USE_ONLY_1CPU MINIMUM_DEVICE_CONFIG DISABLE_DEVICE_VDEV DISABLE_CAN)
  if(WIN32)
    list(APPEND includes "${src}/osdep/windows/include")
  else()
    list(APPEND defines OS_LINUX SUPRESS_DETECT_WARNING_MESSAGE)
    if(APPLE)
      list(APPEND defines OS_MAC)
    endif()
  endif()
  list(TRANSFORM includes PREPEND "-I")
  list(TRANSFORM defines PREPEND "-D")
  set(state_args
    --spec "${core}/docs/spec" ${includes} ${defines}
    --root cpuemu.cpp MachineClock::state MachineClock,DeviceClockType,CpuCoreType,CpuType,AthrillCoreScheduler,AthrillIdleSpinHaltState,AthrillMemHeadType,TargetCpuStateType
    --root console_input.cpp ConsoleInputQueue::state ConsoleInputQueue,ConsoleInputBuffer
    --root machine_state.cpp AthrillMachine::state AthrillMachine,MachineConfig,ProgramStorage,AthrillMachineDeviceBus
    --root machine_state.cpp memory_state MpuAddressMapType,MpuAddressRegionType
    --root mpu_malloc.c mpu_malloc_state MpuMallocState,MallocRegionGroupType,MallocRegionUnitType
    "${src}/main/cpuemu.cpp" "${src}/main/console_input.cpp" "${src}/main/machine/machine_state.cpp"
    "${src}/device/mpu/mpu_malloc.c")
  add_test(NAME state-fields COMMAND "${Python3_EXECUTABLE}" -B "${device}/tools/state_fields.py" ${state_args})
  add_test(NAME state-fields-mutations COMMAND "${Python3_EXECUTABLE}" -B "${device}/tests/test_state_fields.py" ${state_args})
  set_tests_properties(state-fields-mutations PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
endif()
set_tests_properties(state-fields PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
