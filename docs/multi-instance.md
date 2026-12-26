# Several machines in one process

`athrill3 --machine ... --machine ...` runs several machines side by side. They may have different CPUs, of 32 and 64
bits: for example a flight controller (STM32) and a Linux computer (Armv8-A). Any number of each may run.

This document has two parts: [how to use it](#use), and [the design](#design) with what is decided but not built yet.

# Use

## Build

A target needs `ATHRILL_ENABLE_MULTI_INSTANCE=ON`. With `ATHRILL_BUILD_CPU_MODULE=ON` it also builds its CPU module,
`athrill-cpu-<target>.so`, which the `athrill3` of another target can load.

```bash
cmake -S athrill-target-stm32 -B build-stm32 -DCMAKE_BUILD_TYPE=Release -DATHRILL_ENABLE_JIT=ON \
  -DATHRILL_DEVICE_ENABLE_TICK_SKIP=ON -DATHRILL_ENABLE_MULTI_INSTANCE=ON
cmake --build build-stm32 --parallel
cmake -S athrill-target-armv8a -B build-armv8a -DCMAKE_BUILD_TYPE=Release -DATHRILL_ENABLE_JIT=ON \
  -DATHRILL_ENABLE_MULTI_INSTANCE=ON -DATHRILL_BUILD_CPU_MODULE=ON
cmake --build build-armv8a --parallel
```

Build all of them from one checkout of the core: `athrill3` refuses a module with another core version or another
version of the interface. CPU modules are for macOS and Linux.

## Run

```bash
build-stm32/athrill3 \
  --machine -c1 -m stm32/memory.txt -d stm32/device.txt --console-log stm32/console.txt stm32/firmware.elf \
  --machine --cpu build-armv8a/athrill-cpu-armv8a.so -c1 -m linux/memory.txt -d linux/device.txt \
    --console-log linux/console.txt linux/linux.elf
```

A machine without `--cpu` has the CPU of `athrill3` itself. Which `athrill3` starts them does not matter.

| Options | CPUs | Time |
|---|---|---|
| only `--machine` | the same for all | the machines do not wait for each other, as before |
| `--cpu <module>` in a machine's group | any | shared, 1 ms |
| `--max-delay-usec <usec>` before the first `--machine` | any | shared, with this delay; 0: they do not wait |

- Every machine runs in a thread of its own. One that ends leaves the others running.
- If one machine cannot be created, none runs.
- Without `-t` a machine runs until Ctrl+C, which stops all; the exit status is then 0. Else it is the first
  status of the machines that is not 0, in their order.
- All consoles are shown on standard output, mixed. `--console-log <file>` has one machine's alone. One machine may
  use the keyboard, with `--console stdio`.
- `--console tcp` and `--console-port` work without the options of the table's last two lines only.
- There is one working directory: files that a configuration names without a directory are looked for there, for all
  machines.
- The machine index that devices see (`ATHRILL_MACHINE_INDEX`) counts from 0 for each kind of CPU.

# Design

```text
athrill-conductor        the time: how far each machine may run
AthrillMachine x N       stm32, armv8a, ...          each in a thread, behind the interface of a CPU module
athrill-device           device models
External Physical Interface                          (planned)
Gazebo | Robot Runtime | Hakoniwa Drone
```

Principles
- The core knows no target and no simulator. What differs is loaded at the start.
- A run gives the same result every time, however fast the threads of the host are.
- What exists goes on as before. New behaviour is an option.

| Part | State |
|---|---|
| Machines of different CPUs | built |
| Shared time | built |
| Types for time and clocks | in the new code; the rest follows (#122) |
| One way to run several machines instead of two | planned (#123) |
| External Physical Interface | planned (hakoniwalab/athrill-device#224) |
| Lookahead | the rule for devices is decided (hakoniwalab/athrill-device#225), not built |

The whole plan is #119.

## CPU modules

The core is built for one address width (`ATHRILL_ADDRESS_WIDTH`), and each target gives it types and functions of the
same names. So two targets cannot be linked into one program. A CPU module is a shared library with a target and its own
copy of the core, and shows one symbol only. `athrill3` gets a table of functions from it: create, start, run, stop,
destroy ([athrill_cpu_module.h](../src/inc/athrill_cpu_module.h)). Nothing in it depends on the address width. The CPU
of `athrill3` itself has the same table, without a library. Behind the table is an `AthrillMachine`, so nothing is added
where instructions run.

A target takes part when it supports several machines (`ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE`) and calls
`athrill_add_cpu_module()` of `cmake/AthrillCore.cmake`.

## Shared time

`athrill-conductor` ([athrill_conductor.cpp](../src/main/athrill_conductor.cpp)) cuts time into windows as long as the
greatest delay. Every machine may run to the end of the window that the slowest one is in:

```text
allowed = (slowest / window + 1) * window

windows      |---- 1 ms ----|---- 1 ms ----|
machine A    ==============>| waits
machine B    ========>                          the slowest
allowed                     ^ when B is here, it moves on by a window
```

- Machines stop at the ends of windows only. "The slowest machine's time + 1 ms" would keep the delay too, but where a
  machine stops would depend on the threads, and no run would repeat.
- There is no thread for the conductor. The machine that arrives last moves the time on, and wakes the others.
- Inside a window a machine asks nobody: it compares its clock with the time it was allowed
  (`MachineClock::wait_for_shared_time()`), and no batch of instructions, no skip and no JIT block goes past it.
- At the end of a window a machine waits before its devices and its CPU do anything. So the devices see all that the
  others did up to then.
- A waiting machine looks again for a moment before it sleeps, as the others are mostly near.
- A machine that ends is not waited for.

The delay is a trade. Runs with different delays differ from each other; runs with the same delay are the same.
Measured on an Apple M2 Pro:

| Delay | Two Linux machines with ROS 2, 30 s | PX4 with Gazebo, and Linux, 48 s |
|---|---|---|
| 0 (they do not wait) | 3.84 s | - |
| 1 ms | 4.14 s | 38.8 s |
| 100 us | 4.36 s | 45.2 s |
| 10 us | 5.72 s | 51.3 s |

Moving the time itself takes 0.3 us for two machines, and 13 to 16 us for eight, as each arrival looks at all of them.
The rest of the cost is not examined yet.

`--time <module>` loads a library that does this in place of `athrill3`, for example to share the time with other
programs ([athrill_time_module.h](../src/inc/athrill_time_module.h)).

## Time and clocks

CPUs of different frequencies share the time since the start, not a count of clocks. The two have types of their own:

| Type | What it is | Who uses it |
|---|---|---|
| `AthrillSimTime` | nanoseconds since the start, 64 bits (584 years) | everything that machines share |
| `CpuClock` | the clock of one CPU, with its frequency | the machine itself |

- Only `CpuClock` converts. A time is always made from the whole count of clocks, never added up, so rounding does not
  grow.
- It converts whole microseconds and the rest apart. A product of the whole count would overflow after 214 days of
  simulated time at 1 GHz.
- A window is a whole number of microseconds and a frequency a whole number of MHz, so the end of a window is a whole
  clock of every machine.

## Lookahead

Not built yet. The fixed window makes a machine wait although often nobody has anything to tell it. The aim: machines run
in parallel until one could hear from another. Then a short delay would cost little.

Inside a machine Athrill already works like this. A batch of instructions goes as far as nothing can happen from outside:
to the next event of a device, the end of the run, or the time allowed (`MachineClock::batch_budget()`). Between machines
the question is: when can something from another machine arrive, at the earliest?

A machine cannot know that nothing will come, and going back in time is no way out: a simulator and files cannot go back.
So the senders have to promise. A device that sends knows its schedule:

| The device | The earliest time at which something leaves the machine |
|---|---|
| is sending | the end of the current frame |
| is idle, and the CPU runs | now and the shortest frame: the next instruction may write |
| is idle, and the CPU sleeps | the time the CPU wakes up and the shortest frame; but something that arrives may wake it earlier |

For example a character takes about 87 us at 115200 baud, and about 11 us at 921600.

This holds only if a register write does not send. Hence the rule for devices whose data leaves the machine
(hakoniwalab/athrill-device#225):

1. A register write only books a transmission.
2. The device sends from its tick, at the end of the frame, and gives that time with the data.
3. It can always tell the earliest time at which something may leave.
4. It never sends earlier than it told. This is checked.

The rule is an option for parallel and distributed simulation, off by default. Without it all devices work as today, and
the fixed window is used. The interface to the conductor stays the same: it returns the time up to which a machine may
run. Exchange with a simulator counts as communication too.

## Not there yet

- A connection between machines goes through the devices that connect separate processes, and does not repeat exactly.
- Each simulator is connected in its own way.

# Test

```bash
cmake -S test/machines -B build-machines && cmake --build build-machines && ctest --test-dir build-machines
python3 test/machines/run.py --host <athrill3> --stm32 <athrill-cpu-stm32.so> --armv8a <athrill-cpu-armv8a.so> \
  --time-check build-machines/athrill_time_check.so
```

The first tests the shared time and the conversion of clocks without CPUs. The second compares several machines with
separate runs, with their clocks together and without, looks whether every machine stops exactly at the shared time (at
different frequencies, with the JIT, batches and skipped clocks), ends and breaks single machines while others run, and checks
Ctrl+C and the messages for wrong command lines.
