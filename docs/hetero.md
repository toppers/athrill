# Machines with different CPUs in one process: athrill3-hetero

`athrill3 --machine ... --machine ...` runs several machines of one target. `athrill3-hetero` runs machines of
different targets, with 32-bit and 64-bit CPUs side by side: for example a flight controller (STM32) and a Linux
computer (Armv8-A). Any number of each may run.

```text
athrill3-hetero
 |- machine 0: AthrillMachine, 32 bits (STM32)
 |- machine 1: AthrillMachine, 64 bits (Armv8-A)
 |- machine 2: AthrillMachine, 32 bits (STM32)
 `- ...
```

## Build

A target builds its CPU module, `athrill-cpu-<target>.so`, next to its `athrill3`. The host needs no target.

```bash
cmake -S athrill-target-stm32 -B build-stm32 -DCMAKE_BUILD_TYPE=Release -DATHRILL_ENABLE_JIT=ON -DATHRILL_DEVICE_ENABLE_TICK_SKIP=ON -DATHRILL_ENABLE_MULTI_INSTANCE=ON -DATHRILL_BUILD_CPU_MODULE=ON
cmake --build build-stm32 --parallel
cmake -S athrill-target-armv8a -B build-armv8a -DCMAKE_BUILD_TYPE=Release -DATHRILL_ENABLE_JIT=ON -DATHRILL_ENABLE_MULTI_INSTANCE=ON -DATHRILL_BUILD_CPU_MODULE=ON
cmake --build build-armv8a --parallel
cmake -S athrill/src/hetero -B build-hetero
cmake --build build-hetero
```

Build all of them from one checkout of the core: the host refuses a module with another core version or another
version of the interface. macOS and Linux.

## Run

Each machine has the options of `athrill3 --machine`, and `--cpu` with its module:

```bash
build-hetero/athrill3-hetero \
  --machine --cpu build-stm32/athrill-cpu-stm32.so -c1 -m stm32/memory.txt -d stm32/device.txt --console-log stm32/console.txt --log stm32/log.txt stm32/firmware.elf \
  --machine --cpu build-armv8a/athrill-cpu-armv8a.so -c1 -m linux/memory.txt -d linux/device.txt --console-log linux/console.txt --log linux/log.txt linux/linux.elf
```

- Every machine runs in a thread of its own. One that ends leaves the others running.
- If one machine cannot be created, none runs.
- Without `-t` a machine runs until Ctrl+C, which stops all; the exit status is then 0. Else it is the first
  status of the machines that is not 0, in their order.
- All consoles are shown on standard output, mixed. `--console-log <file>` has one machine's alone. One machine may
  use the keyboard, with `--console stdio`. `--console tcp` and `--console-port` are not available.
- There is one working directory: files that a configuration names without a directory are looked for there, for all
  machines.
- The machine index that devices see (`ATHRILL_MACHINE_INDEX`) counts from 0 for each kind of CPU.

## Keep the clocks together

The machines share one time: none is behind another by more than 1 ms, or `--max-delay <usec>` before the first
`--machine`. `athrill3-hetero` cuts time into windows of this length. Each machine runs to the end of a window and waits
there until all have reached it, so where it waits is the same in every run. A machine that ends is not waited for.

With `--max-delay 0` the machines do not wait for each other: each runs as fast as it can, or in real time with
`DEBUG_FUNC_REAL_TIME 1`.

The machines share the time since the start (`AthrillSimTime`), not a count of clocks: their CPUs may have different
frequencies. Only a machine's `CpuClock` turns one into the other. With frequencies of whole MHz the end of a window is
a whole clock of each.

`--time <module>` loads a library that keeps the clocks together in place of `athrill3-hetero`, for example to share the
time with other programs. The interface is [athrill_time_module.h](../src/inc/athrill_time_module.h).

## What is not there yet

A connection between machines goes through the devices that connect separate processes, and does not repeat exactly.

## How it works

The core is built for one address width (`ATHRILL_ADDRESS_WIDTH`), and each target gives it types and functions of the
same names. So a module is a shared library with the target and its own copy of the core, and shows one symbol only.
The host loads it and gets a table of functions: create, start, run, stop, destroy
([athrill_cpu_module.h](../src/inc/athrill_cpu_module.h)). Nothing in it depends on the address width. Behind the table
is the same `AthrillMachine` that `athrill3 --machine` uses, so nothing is added where instructions run.

A target takes part when it supports several machines (`ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE`) and calls
`athrill_add_cpu_module()` of `cmake/AthrillCore.cmake`.

## Test

```bash
python3 test/hetero/run.py --host <athrill3-hetero> --stm32 <athrill-cpu-stm32.so> --armv8a <athrill-cpu-armv8a.so>
```

`athrill_conductor_test` and `athrill_cpu_clock_test`, targets of `src/hetero`, test the shared time without CPUs. `run.py` compares four machines
with separate runs, also with their clocks together, ends and breaks single machines while others run, and checks Ctrl+C and
the messages for wrong command lines.
