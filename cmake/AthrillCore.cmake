include_guard(GLOBAL)

enable_language(CXX)

option(ATHRILL_ENABLE_HAKONIWA "Enable Hakoniwa lockstep asset support" OFF)
option(ATHRILL_ENABLE_GDB_RSP "Enable the GDB remote serial protocol server (target must provide register access)" OFF)
option(ATHRILL_ENABLE_MULTI_INSTANCE "Use thread-local machine bindings" OFF)
if(ATHRILL_ENABLE_MULTI_INSTANCE)
    if(ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE)
        if(NOT ATHRILL_TARGET_HAS_INITIAL_MPU_MAP)
            message(FATAL_ERROR
                "ATHRILL_ENABLE_MULTI_INSTANCE requires the target to define athrill_initial_mpu_address_map")
        endif()
        add_compile_definitions(ATHRILL_ENABLE_MULTI_INSTANCE ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE)
    else()
        message(STATUS "Athrill: this target supports one machine per process")
    endif()
endif()

# The target also as a library, for an athrill3 of another target that runs machines
# with different CPUs in one process (docs/multi-instance.md): athrill_add_cpu_module().
option(ATHRILL_BUILD_CPU_MODULE "Also build the target as a CPU module for the athrill3 of other targets" OFF)
if(ATHRILL_BUILD_CPU_MODULE)
    if(WIN32 OR NOT ATHRILL_ENABLE_MULTI_INSTANCE OR NOT ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE)
        message(FATAL_ERROR "ATHRILL_BUILD_CPU_MODULE needs macOS or Linux, ATHRILL_ENABLE_MULTI_INSTANCE=ON "
            "and a target that supports it")
    endif()
    # Each module has a copy of the core: they must not see each other's symbols.
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    set(CMAKE_C_VISIBILITY_PRESET hidden)
    set(CMAKE_CXX_VISIBILITY_PRESET hidden)
    set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
endif()

set(ATHRILL_ADDRESS_WIDTH "32" CACHE STRING "Athrill bus address width (32 or 64)")
set_property(CACHE ATHRILL_ADDRESS_WIDTH PROPERTY STRINGS 32 64)
if(NOT ATHRILL_ADDRESS_WIDTH STREQUAL "32" AND
   NOT ATHRILL_ADDRESS_WIDTH STREQUAL "64")
    message(FATAL_ERROR
        "ATHRILL_ADDRESS_WIDTH must be 32 or 64 (got: ${ATHRILL_ADDRESS_WIDTH})")
endif()

# A thread for each core of a machine, with DEBUG_FUNC_PARALLEL_CORES 1
# (src/main/athrill_core_parallel.h). A target that can do it sets
# ATHRILL_TARGET_SUPPORTS_PARALLEL_CORES; with the option OFF nothing is built.
option(ATHRILL_ENABLE_PARALLEL_CORES "Offer to run the cores of a machine in threads of their own" OFF)
if(ATHRILL_ENABLE_PARALLEL_CORES)
    if(NOT ATHRILL_TARGET_SUPPORTS_PARALLEL_CORES OR ATHRILL_ENABLE_MULTI_INSTANCE OR WIN32)
        message(FATAL_ERROR "ATHRILL_ENABLE_PARALLEL_CORES needs a target that supports it, one machine and POSIX threads")
    endif()
    add_compile_definitions(ATHRILL_ENABLE_PARALLEL_CORES)
endif()

# Polling loops fast, with DEVICE_CONFIG_POLL_FAST_FORWARD 1 (docs/poll-fast-forward.md).
# A target that can do it sets ATHRILL_TARGET_SUPPORTS_POLL_FAST_FORWARD; with the
# option OFF nothing is built.
option(ATHRILL_ENABLE_POLL_FAST_FORWARD "Offer to fast-forward loops that poll a device register" OFF)
if(ATHRILL_ENABLE_POLL_FAST_FORWARD)
    if(NOT ATHRILL_TARGET_SUPPORTS_POLL_FAST_FORWARD)
        message(FATAL_ERROR "ATHRILL_ENABLE_POLL_FAST_FORWARD needs a target that supports it")
    endif()
    add_compile_definitions(ATHRILL_ENABLE_POLL_FAST_FORWARD)
endif()

# Link-time optimisation lets the compiler inline across Athrill's static
# libraries (CPU, bus, MPU, devices); about 13% faster on the V850E2M
# target. Enabled when the toolchain supports it (MSVC uses /GL and /LTCG).
option(ATHRILL_ENABLE_LTO "Enable link-time optimisation when supported" ON)
if(ATHRILL_ENABLE_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT _athrill_ipo_supported OUTPUT _athrill_ipo_output
        LANGUAGES C CXX)
    if(_athrill_ipo_supported)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
    else()
        message(WARNING "Athrill: link-time optimisation is not supported here: ${_athrill_ipo_output}")
    endif()
endif()

get_filename_component(ATHRILL_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(ATHRILL_SRC_DIR "${ATHRILL_ROOT}/src")
set(ATHRILL_APL_DIR "${ATHRILL_ROOT}/apl")

foreach(_athrill_required_path
        "${ATHRILL_SRC_DIR}/inc/std_types.h"
        "${ATHRILL_SRC_DIR}/main/main.cpp"
        "${ATHRILL_SRC_DIR}/cpu/cpu.h")
    if(NOT EXISTS "${_athrill_required_path}")
        message(FATAL_ERROR
            "Invalid Athrill source tree: required path not found: "
            "${_athrill_required_path}")
    endif()
endforeach()

set(ATHRILL_BASE_INCLUDE_DIRS
    "${ATHRILL_SRC_DIR}/inc"
    "${ATHRILL_SRC_DIR}/lib"
    "${ATHRILL_SRC_DIR}/osdep"
)

# Experimental JIT (src/main/jit): the target-independent block builder and
# block cache over sljit (https://github.com/zherczeg/sljit, BSD-2-Clause).
# A target adds ${ATHRILL_JIT_SOURCES} to its executable and uses
# athrill_jit.h; with the option OFF nothing is built and nothing changes.
option(ATHRILL_ENABLE_JIT "Enable the experimental JIT (needs an sljit checkout)" OFF)
set(ATHRILL_SLJIT_DIR "${ATHRILL_ROOT}/../sljit" CACHE PATH "sljit checkout (its sljit_src directory is used)")
set(ATHRILL_JIT_SOURCES)
if(ATHRILL_ENABLE_JIT)
    get_filename_component(ATHRILL_SLJIT_DIR "${ATHRILL_SLJIT_DIR}" ABSOLUTE)
    if(NOT EXISTS "${ATHRILL_SLJIT_DIR}/sljit_src/sljitLir.c")
        message(FATAL_ERROR
            "ATHRILL_ENABLE_JIT needs sljit: ${ATHRILL_SLJIT_DIR}/sljit_src/sljitLir.c not found "
            "(set ATHRILL_SLJIT_DIR)")
    endif()
    set(ATHRILL_JIT_SOURCES
        "${ATHRILL_SRC_DIR}/main/jit/athrill_jit.c"
        "${ATHRILL_SRC_DIR}/main/jit/athrill_jit_memory.c"
        "${ATHRILL_SLJIT_DIR}/sljit_src/sljitLir.c")
    list(APPEND ATHRILL_BASE_INCLUDE_DIRS
        "${ATHRILL_SRC_DIR}/main/jit"
        "${ATHRILL_SLJIT_DIR}/sljit_src")
endif()

set(ATHRILL_WINDOWS_COMPAT_INCLUDE_DIR
    "${ATHRILL_SRC_DIR}/osdep/windows/include")

if(WIN32)
    set(ATHRILL_OSDEP_SOURCE
        "${ATHRILL_SRC_DIR}/osdep/windows/osdep_windows.c")
else()
    set(ATHRILL_OSDEP_SOURCE
        "${ATHRILL_SRC_DIR}/osdep/posix/osdep_posix.c")
endif()

set(ATHRILL_HAKONIWA_LIBRARIES)
set(ATHRILL_HAKONIWA_RPATH)
if(ATHRILL_ENABLE_HAKONIWA)
    find_package(hakoniwa-core CONFIG REQUIRED)
    set(ATHRILL_HAKONIWA_SOURCE
        "${ATHRILL_SRC_DIR}/hakoniwa/athrill_hakoniwa.cpp")
    set(ATHRILL_HAKONIWA_LIBRARIES
        hakoniwa-core::assets
        hakoniwa-core::shakoc)
    find_library(ATHRILL_HAKONIWA_PDU_ENDPOINT
        NAMES hakoniwa_pdu_endpoint
        PATHS "${CMAKE_PREFIX_PATH}/lib"
        REQUIRED)
    list(APPEND ATHRILL_HAKONIWA_LIBRARIES "${ATHRILL_HAKONIWA_PDU_ENDPOINT}")
    get_target_property(_athrill_hakoniwa_library
        hakoniwa-core::assets IMPORTED_LOCATION_NOCONFIG)
    if(_athrill_hakoniwa_library)
        get_filename_component(ATHRILL_HAKONIWA_RPATH
            "${_athrill_hakoniwa_library}" DIRECTORY)
    endif()
else()
    set(ATHRILL_HAKONIWA_SOURCE
        "${ATHRILL_SRC_DIR}/hakoniwa/athrill_hakoniwa_disabled.cpp")
endif()

set(ATHRILL_MAIN_SOURCES
	"${ATHRILL_SRC_DIR}/main/machine_cli.cpp"
	"${ATHRILL_SRC_DIR}/main/machine_group.cpp"
	"${ATHRILL_SRC_DIR}/main/machine/athrill_machine.cpp"
	"${ATHRILL_SRC_DIR}/main/machine/machine_state.cpp"
	"${ATHRILL_SRC_DIR}/main/cpuemu.cpp"
	"${ATHRILL_SRC_DIR}/main/console_input.cpp"
	"${ATHRILL_SRC_DIR}/main/console_input_buffer.c"
	"${ATHRILL_SRC_DIR}/main/athrill_host_function.c"
	"${ATHRILL_SRC_DIR}/main/athrill_idle_spin_halt.c"
	"${ATHRILL_SRC_DIR}/main/athrill_core_scheduler.c"
    "${ATHRILL_OSDEP_SOURCE}"
    "${ATHRILL_SRC_DIR}/main/option/argument_parser.c"
    "${ATHRILL_SRC_DIR}/main/option/option.c"
    "${ATHRILL_HAKONIWA_SOURCE}"
    "${ATHRILL_SRC_DIR}/debugger/executor/cpu_control/dbg_cpu_callback.c"
    "${ATHRILL_SRC_DIR}/debugger/executor/cpu_control/dbg_cpu_control.c"
    "${ATHRILL_SRC_DIR}/debugger/executor/cpu_control/dbg_cpu_thread_control.c"
)
if(ATHRILL_ENABLE_PARALLEL_CORES)
    list(APPEND ATHRILL_MAIN_SOURCES "${ATHRILL_SRC_DIR}/main/athrill_core_parallel.c")
endif()
if(ATHRILL_ENABLE_POLL_FAST_FORWARD)
    list(APPEND ATHRILL_MAIN_SOURCES "${ATHRILL_SRC_DIR}/main/athrill_poll_fast_forward.c")
endif()
if(ATHRILL_ENABLE_MULTI_INSTANCE AND ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE)
	if(NOT WIN32)
		list(APPEND ATHRILL_MAIN_SOURCES
			"${ATHRILL_SRC_DIR}/main/console_endpoint.cpp"
			"${ATHRILL_SRC_DIR}/main/console_server.cpp")
	endif()
	list(APPEND ATHRILL_MAIN_SOURCES
		"${ATHRILL_SRC_DIR}/main/process_copy.cpp"
		"${ATHRILL_SRC_DIR}/main/test/test_copies.cpp"
		"${ATHRILL_SRC_DIR}/main/machine_modules.cpp"
		"${ATHRILL_SRC_DIR}/main/snapshot/store.cpp"
		"${ATHRILL_SRC_DIR}/main/snapshot/manifest.cpp"
		"${ATHRILL_SRC_DIR}/main/test/test_file.cpp"
		"${ATHRILL_SRC_DIR}/main/test/test_run.cpp"
		"${ATHRILL_SRC_DIR}/main/test/test_report.cpp"
		"${ATHRILL_SRC_DIR}/main/athrill_conductor.cpp"
		"${ATHRILL_SRC_DIR}/main/device_bus_host.cpp"
		"${ATHRILL_SRC_DIR}/main/physics_host.cpp"
		"${ATHRILL_SRC_DIR}/main/athrill_cpu_module.cpp")
endif()
if(NOT ATHRILL_TARGET_HAS_CONSOLE_INPUT)
    list(APPEND ATHRILL_MAIN_SOURCES
        "${ATHRILL_SRC_DIR}/main/target_console_input_disabled.c")
endif()
if(ATHRILL_ENABLE_GDB_RSP)
    list(APPEND ATHRILL_MAIN_SOURCES
        "${ATHRILL_SRC_DIR}/debugger/rsp/gdb_rsp.c")
endif()

set(ATHRILL_MAIN_ENTRY_SOURCE "${ATHRILL_SRC_DIR}/main/main.cpp")

set(ATHRILL_CUI_SOURCES
    "${ATHRILL_SRC_DIR}/lib/cui/cui_ops.c"
    "${ATHRILL_SRC_DIR}/lib/cui/stdio/cui_ops_stdio.c"
    "${ATHRILL_SRC_DIR}/lib/cui/udp/cui_ops_udp.c"
    "${ATHRILL_SRC_DIR}/debugger/interaction/front/parser/dbg_parser_config.c"
    "${ATHRILL_SRC_DIR}/debugger/interaction/front/parser/dbg_parser.c"
    "${ATHRILL_SRC_DIR}/debugger/interaction/front/parser/concrete_parser/dbg_std_parser.c"
    "${ATHRILL_SRC_DIR}/debugger/executor/concrete_executor/dbg_std_executor.c"
    "${ATHRILL_SRC_DIR}/debugger/executor/concrete_executor/util/dbg_print_data_type.c"
)

set(ATHRILL_DEVICE_COMMON_SOURCES
    "${ATHRILL_SRC_DIR}/device/peripheral/serial/fifo/serial_fifo.c"
)

set(ATHRILL_DEVICE_THREAD_SOURCES
    "${ATHRILL_SRC_DIR}/device/peripheral/athrill_mpthread.c"
)

set(ATHRILL_DEVICE_EXDEV_SOURCES
    "${ATHRILL_SRC_DIR}/device/peripheral/athrill_device.c"
)

set(ATHRILL_DEVICE_EXDEV_POSIX_SOURCES
    "${ATHRILL_SRC_DIR}/device/peripheral/athrill_syscall_device.c"
)

set(ATHRILL_BUS_SOURCES
    "${ATHRILL_SRC_DIR}/bus/bus.c"
)

set(ATHRILL_LOADER_SOURCES
    "${ATHRILL_SRC_DIR}/lib/symbol_ops.c"
    "${ATHRILL_SRC_DIR}/lib/dwarf/elf_section.c"
    "${ATHRILL_SRC_DIR}/lib/dwarf/elf_dwarf_line.c"
    "${ATHRILL_SRC_DIR}/lib/dwarf/elf_dwarf_loc.c"
    "${ATHRILL_SRC_DIR}/lib/dwarf/elf_dwarf_info.c"
    "${ATHRILL_SRC_DIR}/lib/dwarf/elf_dwarf_abbrev.c"
    "${ATHRILL_SRC_DIR}/lib/dwarf/elf_dwarf_util.c"
    "${ATHRILL_SRC_DIR}/lib/dwarf/elf_dwarf_info_ops.c"
    "${ATHRILL_SRC_DIR}/lib/dwarf/file_address_mapping.c"
    "${ATHRILL_SRC_DIR}/lib/dwarf/data_type/elf_dwarf_data_type.c"
    "${ATHRILL_SRC_DIR}/lib/dwarf/data_type/elf_dwarf_base_type.c"
    "${ATHRILL_SRC_DIR}/lib/dwarf/data_type/elf_dwarf_typedef_type.c"
    "${ATHRILL_SRC_DIR}/lib/dwarf/data_type/elf_dwarf_pointer_type.c"
    "${ATHRILL_SRC_DIR}/lib/dwarf/data_type/elf_dwarf_struct_type.c"
    "${ATHRILL_SRC_DIR}/lib/dwarf/data_type/elf_dwarf_enum_type.c"
    "${ATHRILL_SRC_DIR}/lib/dwarf/data_type/elf_dwarf_array_type.c"
    "${ATHRILL_SRC_DIR}/lib/dwarf/data_type/elf_dwarf_variable_type.c"
    "${ATHRILL_SRC_DIR}/lib/dwarf/data_type/elf_dwarf_subprogram_type.c"
)

set(ATHRILL_MPU_SOURCES
    "${ATHRILL_SRC_DIR}/device/mpu/mpu.c"
    "${ATHRILL_SRC_DIR}/device/mpu/mpu_malloc.c"
    "${ATHRILL_SRC_DIR}/device/mpu/loader/loader.c"
    "${ATHRILL_SRC_DIR}/lib/loader/elf_image_check.c"
)

set(ATHRILL_STD_COMMON_SOURCES
    "${ATHRILL_SRC_DIR}/lib/shared_library.c"
    "${ATHRILL_SRC_DIR}/lib/comm_buffer.c"
    "${ATHRILL_SRC_DIR}/lib/hash.c"
    "${ATHRILL_SRC_DIR}/lib/token.c"
    "${ATHRILL_SRC_DIR}/lib/file.c"
    "${ATHRILL_SRC_DIR}/lib/winsock_wrapper/winsock_wrapper.c"
    "${ATHRILL_SRC_DIR}/lib/udp/udp_comm.c"
    "${ATHRILL_SRC_DIR}/lib/tcp/tcp_socket.c"
    "${ATHRILL_SRC_DIR}/lib/tcp/tcp_client.c"
    "${ATHRILL_SRC_DIR}/lib/tcp/tcp_connection.c"
    "${ATHRILL_SRC_DIR}/lib/tcp/tcp_server.c"
)

set(ATHRILL_STD_POSIX_SOURCES)

set(ATHRILL_MROS_SRC_DIR
    "${ATHRILL_SRC_DIR}/device/peripheral/mros-dev/mros-src")
set(ATHRILL_MROS_DEVICE_DIR
    "${ATHRILL_SRC_DIR}/device/peripheral/mros-dev/mros-athrill")
set(ATHRILL_MROS_ROS_VERSION "kinetic")

set(ATHRILL_MROS_INCLUDE_DIRS
    "${ATHRILL_MROS_SRC_DIR}/api"
    "${ATHRILL_MROS_SRC_DIR}/inc"
    "${ATHRILL_MROS_SRC_DIR}/os/target/os_asp"
    "${ATHRILL_MROS_SRC_DIR}/protocol/cimpl"
    "${ATHRILL_MROS_SRC_DIR}/node/cimpl"
    "${ATHRILL_MROS_SRC_DIR}/topic/cimpl"
    "${ATHRILL_MROS_SRC_DIR}/comm/cimpl/target/lwip"
    "${ATHRILL_MROS_SRC_DIR}/comm/cimpl"
    "${ATHRILL_MROS_SRC_DIR}/packet/cimpl"
    "${ATHRILL_MROS_SRC_DIR}/packet/template/version/${ATHRILL_MROS_ROS_VERSION}"
    "${ATHRILL_MROS_SRC_DIR}/packet/cimpl/version/${ATHRILL_MROS_ROS_VERSION}"
    "${ATHRILL_MROS_SRC_DIR}/transfer/cimpl"
    "${ATHRILL_MROS_DEVICE_DIR}/api"
    "${ATHRILL_MROS_DEVICE_DIR}/config"
    "${ATHRILL_MROS_DEVICE_DIR}/config/os/target/os_asp"
    "${ATHRILL_MROS_DEVICE_DIR}/target"
    "${ATHRILL_MROS_DEVICE_DIR}/target/os"
    "${ATHRILL_MROS_DEVICE_DIR}/device"
)

set(ATHRILL_MROS_SOURCES
    "${ATHRILL_MROS_SRC_DIR}/comm/cimpl/mros_comm_socket_cimpl.c"
    "${ATHRILL_MROS_SRC_DIR}/comm/cimpl/mros_comm_tcp_client_cimpl.c"
    "${ATHRILL_MROS_SRC_DIR}/comm/cimpl/mros_comm_tcp_client_factory_cimpl.c"
    "${ATHRILL_MROS_SRC_DIR}/comm/cimpl/mros_comm_tcp_server_cimpl.c"
    "${ATHRILL_MROS_SRC_DIR}/comm/cimpl/target/lwip/mros_comm_cimpl.c"
    "${ATHRILL_MROS_SRC_DIR}/lib/mros_memory.c"
    "${ATHRILL_MROS_SRC_DIR}/lib/mros_wait_queue.c"
    "${ATHRILL_MROS_SRC_DIR}/lib/mros_name.c"
    "${ATHRILL_MROS_SRC_DIR}/node/cimpl/mros_node_cimpl.c"
    "${ATHRILL_MROS_SRC_DIR}/os/mros_exclusive_area.c"
    "${ATHRILL_MROS_SRC_DIR}/os/target/os_asp/mros_os.c"
    "${ATHRILL_MROS_SRC_DIR}/packet/cimpl/version/${ATHRILL_MROS_ROS_VERSION}/mros_packet_decoder_cimpl.c"
    "${ATHRILL_MROS_SRC_DIR}/packet/cimpl/version/${ATHRILL_MROS_ROS_VERSION}/mros_packet_encoder_cimpl.c"
    "${ATHRILL_MROS_SRC_DIR}/protocol/cimpl/mros_protocol_client_rpc_cimpl.c"
    "${ATHRILL_MROS_SRC_DIR}/protocol/cimpl/mros_protocol_operation_cimpl.c"
    "${ATHRILL_MROS_SRC_DIR}/protocol/cimpl/mros_protocol_publish_cimpl.c"
    "${ATHRILL_MROS_SRC_DIR}/protocol/cimpl/mros_protocol_server_proc_cimpl.c"
    "${ATHRILL_MROS_SRC_DIR}/protocol/cimpl/mros_protocol_slave_cimpl.c"
    "${ATHRILL_MROS_SRC_DIR}/protocol/cimpl/mros_protocol_subscribe_cimpl.c"
    "${ATHRILL_MROS_SRC_DIR}/protocol/cimpl/mros_protocol_master_cimpl.c"
    "${ATHRILL_MROS_SRC_DIR}/topic/cimpl/mros_topic_cimpl.c"
    "${ATHRILL_MROS_SRC_DIR}/topic/cimpl/mros_topic_connector_cimpl.c"
    "${ATHRILL_MROS_SRC_DIR}/topic/cimpl/mros_topic_connector_factory_cimpl.c"
    "${ATHRILL_MROS_SRC_DIR}/transfer/cimpl/mros_topic_data_publisher_cimpl.c"
    "${ATHRILL_MROS_SRC_DIR}/transfer/cimpl/mros_topic_data_subscriber_cimpl.c"
    "${ATHRILL_MROS_DEVICE_DIR}/api/ros_cimpl.c"
    "${ATHRILL_MROS_DEVICE_DIR}/device/athrill_mros_device.c"
    "${ATHRILL_MROS_DEVICE_DIR}/config/mros_sys_config.c"
    "${ATHRILL_MROS_DEVICE_DIR}/config/os/target/os_asp/mros_os_config.c"
    "${ATHRILL_MROS_DEVICE_DIR}/target/os/os_asp.c"
    "${ATHRILL_MROS_DEVICE_DIR}/target/os/mros_exclusive_ops_linux.c"
    "${ATHRILL_MROS_DEVICE_DIR}/target/lwip/lwip_linux.c"
)

function(athrill_apply_common_settings target_name)
    if(NOT TARGET "${target_name}")
        message(FATAL_ERROR
            "athrill_apply_common_settings: target does not exist: ${target_name}")
    endif()

    target_include_directories("${target_name}" PRIVATE
        ${ATHRILL_BASE_INCLUDE_DIRS})
    target_compile_definitions("${target_name}" PRIVATE
        ATHRILL_ADDRESS_WIDTH=${ATHRILL_ADDRESS_WIDTH})
    if(ATHRILL_ENABLE_GDB_RSP)
        target_compile_definitions("${target_name}" PRIVATE
            ATHRILL_ENABLE_GDB_RSP)
    endif()
    if(ATHRILL_ENABLE_JIT)
        # SLJIT_DEBUG 0: sljit's own assertions off (as in a release build of sljit)
        target_compile_definitions("${target_name}" PRIVATE
            ATHRILL_ENABLE_JIT SLJIT_HAVE_CONFIG_PRE=1 SLJIT_CONFIG_AUTO=1
            SLJIT_DEBUG=0 SLJIT_VERBOSE=0)
    endif()
    if(MSVC)
        target_compile_features("${target_name}" PRIVATE c_std_11 cxx_std_17)
        target_compile_options("${target_name}" PRIVATE
            /utf-8
            /W4
            $<$<CONFIG:Release>:/O2>
        )
        target_compile_definitions("${target_name}" PRIVATE
            _CRT_SECURE_NO_WARNINGS
        )
    elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_features("${target_name}" PRIVATE c_std_99 cxx_std_17)
        set_target_properties("${target_name}" PROPERTIES C_EXTENSIONS ON)
        target_compile_options("${target_name}" PRIVATE
            -g
            -Wall
            -Wunknown-pragmas
            $<$<COMPILE_LANGUAGE:C>:-Wimplicit-int>
            -Wtrigraphs
            -O3
        )
    endif()

    if(APPLE)
        target_compile_definitions("${target_name}" PRIVATE
            OS_LINUX
            OS_MAC
            SUPRESS_DETECT_WARNING_MESSAGE
        )
    elseif(UNIX)
        target_compile_definitions("${target_name}" PRIVATE
            OS_LINUX
            SUPRESS_DETECT_WARNING_MESSAGE
        )
    elseif(NOT WIN32)
        message(FATAL_ERROR
            "Unsupported Athrill host platform: ${CMAKE_SYSTEM_NAME}")
    endif()

    if(WIN32)
        target_include_directories("${target_name}" PRIVATE
            "${ATHRILL_WINDOWS_COMPAT_INCLUDE_DIR}")
    endif()
endfunction()

# athrill_add_cpu_module(<name> <library>...): <name>.so, from the libraries
# athrill3 is linked with. The target adds its include directories itself.
function(athrill_add_cpu_module name)
    include(GNUInstallDirs)
    add_library("${name}" MODULE "${ATHRILL_SRC_DIR}/main/athrill_cpu_module.cpp")
    set_target_properties("${name}" PROPERTIES PREFIX "")
    if(APPLE)
        target_link_libraries("${name}" PRIVATE ${ARGN})
    else()
        # GNU ld reads a static library once: the libraries need each other.
        target_link_libraries("${name}" PRIVATE -Wl,--start-group ${ARGN} -Wl,--end-group)
        # What the libraries come with (libstdc++, sljit) stays inside, and nothing is left open.
        target_link_options("${name}" PRIVATE -Wl,--exclude-libs,ALL -Wl,--no-undefined)
    endif()
    install(TARGETS "${name}" LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}")
endfunction()

if(ATHRILL_ENABLE_MULTI_INSTANCE AND UNIX)
    include(GNUInstallDirs)
    add_executable(athrill-console "${ATHRILL_SRC_DIR}/console_client/athrill_console.cpp")
    athrill_apply_common_settings(athrill-console)
    install(TARGETS athrill-console RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
endif()
