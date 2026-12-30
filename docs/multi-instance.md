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
version of the interface (7). CPU modules are for macOS and Linux.

## Run

To send console input and check replies in virtual time, use [a test file with `athrill3 --test`](test-files.md).

```bash
build-stm32/athrill3 \
  --machine -c1 -m stm32/memory.txt -d stm32/device.txt --console-log stm32/console.txt stm32/firmware.elf \
  --machine --cpu build-armv8a/athrill-cpu-armv8a.so -c1 -m linux/memory.txt -d linux/device.txt \
    --console-log linux/console.txt linux/linux.elf
```

A machine without `--cpu` has the CPU of `athrill3` itself. All machines run through the same CPU module interface.
On Windows the machines use the CPU of `athrill3` itself.

| Options | CPUs | Time |
|---|---|---|
| none of the options below | the same for all | the machines do not wait for each other |
| `--cpu <module>` in a machine's group | any | shared, 1 ms |
| `--max-delay-usec <usec>` before the first `--machine` | any | shared, with this delay; 0: they do not wait |
| `--time <module>` before the first `--machine` | any | shared by the time module, 1 ms |
| `--device-bus <module> --bus-config <json>` before the first `--machine` | any | shared, 1 ms |
| `--bus <name>=<other>` in a machine's group, with `--device-bus` | any | shared, 1 ms |
| `--physics <module>` before the first `--machine` | any | shared, 1 ms |
| `--physics-cycle-usec <usec>` with `--physics` | any | shared, 1 ms |
| `--save` or `--restore` before the first `--machine` ([snapshots](snapshot.md)) | any | shared, 1 ms; a single machine too |

With any of these options, `--max-delay-usec` sets the delay for all machines. The default is 1000 us.

- Every machine runs in a thread of its own. One that ends leaves the others running.
- If one machine cannot be created, none runs.
- Without `-t` a machine runs until Ctrl+C, which stops all; the exit status is then 0. Else it is the first
  status of the machines that is not 0, in their order.
- By default the consoles share standard output. `--console-log <file>` records one machine's console.
- On POSIX, one machine may use the keyboard with `--console stdio`. With `--console-port <port>` or
  `--console-port=<port>` before the first `--machine`, every console is reachable over TCP. Use `--console tcp`
  for a machine that should keep its output for the client. It requires `--console-port`.
- The TCP console works with all the options above. `--console-port` alone leaves the machines running freely.
  See [console-input.md](console-input.md#several-machines-in-one-process) for how to connect.
- There is one working directory: files that a configuration names without a directory are looked for there, for all
  machines.
- The machine index that devices see (`ATHRILL_MACHINE_INDEX`) counts from 0 for each kind of CPU.

## Connect machines

The UARTs of STM32 and Arm use `athrill-device-bus` to send data between machines. It is a
library that athrill-device builds, and its document tells how to define the buses
([device-bus.md](https://github.com/hakoniwalab/athrill-device/blob/main/docs/device-bus.md)):

```bash
athrill3 --device-bus athrill_device_bus.so --bus-config buses.json \
  --machine --bus telem1=drone1 ... \
  --machine --cpu athrill-cpu-armv8a.so --bus telem1=drone1 ...
```

- The Devicetree of a machine names the bus of a device. Devices with the same name are connected.
- `--bus <name>=<other>` in a machine's group gives its devices another bus. So several machines can have the same
  Devicetree. A name that no device of the machine has is an error.
- Without these options no device is connected to another machine.

## One world for all machines

A vehicle's device usually takes its simulated world on itself, when it needs the next value of a sensor. With
`--physics` athrill3 does that, for all machines together:

```bash
athrill3 --physics libhako_sensor_device_gz.dylib --physics-cycle-usec 1000 \
  --machine ... --machine --cpu athrill-cpu-armv8a.so ...
```

- The library is one of athrill-device's with a world inside, and the same one that the machine's device uses.
- At the start of each cycle the world goes on for the whole cycle, with the commands as they are then. So a sensor's
  value is never late, and a command takes effect at most one cycle late.
- The cycle is a multiple of `--max-delay-usec`, and as long as that unless it is given. With a cycle that is no longer
  than a step of the physics no command is late.
- Every run gives the same result, whatever the cycle is.

# Design

```text
athrill-conductor        the time: how far each machine may run
AthrillMachine x N       stm32, armv8a, ...          each in a thread, behind the interface of a CPU module
athrill-device           device models
External Physical Interface                          in athrill-device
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
| Types for time and clocks | built |
| One way to run several machines | built |
| External Physical Interface | built in athrill-device |
| Connections between machines | built for STM32 and Arm UARTs |

The whole plan is #119.

## CPU modules

The core is built for one address width (`ATHRILL_ADDRESS_WIDTH`), and each target gives it types and functions of the
same names. So two targets cannot be linked into one program. A CPU module is a shared library with a target and its own
copy of the core, and shows one symbol only. `athrill3` gets a table of functions from it: create, load, start, run,
stop, destroy ([athrill_cpu_module.h](../src/inc/athrill_cpu_module.h)). Nothing in it depends on the address width. The CPU
of `athrill3` itself has the same table, without a library. Behind the table is an `AthrillMachine`, so nothing is added
where instructions run. With `--console-port`, the server in `athrill3` uses a second table to reach each console.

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

## Connections between machines

The buses are in the process once, in the library of `--device-bus`. A CPU module has a core of its own, so the machines
reach them only through a table of functions ([athrill_device_bus.h](../src/inc/athrill_device_bus.h)), as they reach
the conductor.

```text
machines            athrill3 and its conductor         buses
create, load, start set_device_bus() before start
make their devices  -------------------------------->  open(): a port for each device
                    all have started ---------------->  ready()
run a window        ------------- send -------------->  kept for each port
reach its end, wait
                    all have come ------------------->  work(): decides who receives what, and when
may go on           <--------------------------------
```

- The work is done by the thread of the machine that comes last, while all others wait. So neither the buses nor the
  machines need a lock, and every run gives the same result.
- The conductor knows nothing of buses: a time module has one function to call at a boundary (`set_boundary()`).
- `--bus` is applied by athrill3 when a device opens its port. Neither the device nor the bus knows of it.
- With `--max-delay-usec 0` the machines do not wait. Then what is sent arrives at once, and runs differ.
- The device runtime of a target gets the buses from `athrill_machine_device_bus()`.

## The physics

The conductor's boundary also takes the world on ([athrill_physics.h](../src/inc/athrill_physics.h)), after the buses.
The world is in a library, as the buses are, but athrill3 only tells it when to go on: vehicles, sensors and commands
stay between a machine's device and the world, in that library.

```text
machines            athrill3 and its conductor         world
                    open() ------------------------->  the devices no longer take it on
create, load, start make the vehicle  -------------->
                    ready(), work(0) --------------->  the first cycle
run a cycle         read its sensors, command ------>
reach its end, wait
                    all have come: work(boundary) -->  the next cycle, with the commands of now
```

In athrill-device, Gazebo, Hakoniwa Drone and Robot Runtime all use the External Physical Interface.

# Test

```bash
cmake -S test/machines -B build-machines && cmake --build build-machines && ctest --test-dir build-machines
python3 test/machines/run.py --host <athrill3> --stm32 <athrill-cpu-stm32.so> --armv8a <athrill-cpu-armv8a.so> \
  --time-check build-machines/athrill_time_check.so
```

The first tests the shared time, the conversion of clocks and athrill3's side of bus and physics, without CPUs. The
second compares several machines with separate runs, with their clocks together and without, looks whether every
machine stops exactly at the shared time (at different frequencies, with the JIT, batches and skipped clocks), ends
and breaks single machines while others run, and checks Ctrl+C and the messages for wrong command lines.
