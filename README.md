athrill
=======

Athrill is a CPU emulator. 
Athrill was developed to easily execute and debug embedded programs on virtual microcomputer. 
You can evaluate bare metal programs or embedded control programs running on real-time OS. 

Athrill started in the TOPPERS project with the V850. Version 3
(`athrill3`, from v3.0.0) is a CPU-independent core in C++, with one
repository per target; the C generation ends with v1.2.1.
Athrill supports seven instruction sets:

| Target repository | Instruction set | What runs on it |
| --- | --- | --- |
| [athrill-target-v850e2m](https://github.com/toppers/athrill-target-v850e2m) | V850E2M | TOPPERS real-time OS programs |
| [athrill-target-rh850f1x](https://github.com/toppers/athrill-target-rh850f1x) | RH850 (F1x) | programs for the RH850/F1x microcontrollers |
| [athrill-target-riscv](https://github.com/hakoniwalab/athrill-target-riscv) | RISC-V (RV64IMFC, RV32IMC) | the unmodified AtomVM on an ESP32-C3; PX4 on the AIFoundry Erbium board, a board target in upstream PX4 |
| [athrill-target-stm32](https://github.com/hakoniwalab/athrill-target-stm32) | Armv7-M (Cortex-M7) | the unmodified PX4 firmware of Pixhawk 4 (`px4_fmu-v5`), flown from QGroundControl |
| [athrill-target-armv8a](https://github.com/hakoniwalab/athrill-target-armv8a) | Armv8-A (Cortex-A53, Cortex-A72, Cortex-A76) | the Raspberry Pi OS of an SD card on a Raspberry Pi Zero 2 W, 4 and 5 |
| [athrill-target-arm926](https://github.com/hakoniwalab/athrill-target-arm926) | Armv5TE (ARM926EJ-S) | programs for the LEGO MINDSTORMS EV3, such as unmodified EV3RT on TOPPERS/HRP3 with its memory protection |
| [athrill-target-xtensa](https://github.com/hakoniwalab/athrill-target-xtensa) | Xtensa LX7 | the unmodified AtomVM on an ESP32-S3 with its two cores |

Athrill runs on a virtual clock (one clock per instruction, idle time
skipped), so a run repeats exactly from the same inputs, and it can run in
lockstep with the [Hakoniwa](https://github.com/toppers/hakoniwa)
co-simulation environment (`--hakoniwa`).

An optional block JIT (`-DATHRILL_ENABLE_JIT=ON`, built on [sljit](https://github.com/zherczeg/sljit)) gives the
targets a common block builder and cache; a target translates its own instructions into it. The output stays
bit-identical: PX4 runs about 1.8 times faster on the STM32 target (RTF 3.2 to 3.5 with tick skip) and 2.9 times
faster on the RISC-V target (RTF 4.5). The targets' READMEs have the measurements.

Machines with different CPUs, 32-bit and 64-bit, run side by side in one process with
[`athrill3 --machine`](docs/multi-instance.md).
Use [`athrill3 --test` with a console test file](docs/test-files.md) to send input, check replies and report results to CI. Named tests can share one start.
[Snapshots](docs/snapshot.md) save a running simulation and go on from it later (EV3, Pixhawk 4 and 6C, for now).

**Demo: [PX4 and a Linux computer with a 3D LiDAR](docs/px4-lidar-demo.md).** Unmodified PX4 firmware on one virtual
computer, ROS 2 on Linux on another, and a drone in a simulated world with a LiDAR, all in one process: how to run it with
Gazebo, how it is built, and how fast it is.

Command-line options, memory maps, and core device parameters are described in the
[configuration reference](docs/configuration.md).

# Table of Contents
-----------------
  * [Requirements](#requirements)
  * [Install](#install)
  * [License](#license)

# Requirements
------------
Athrill requires the following to run:

  * OS
    * macOS (arm64)
    * Linux (x64, arm64)
    * Windows 11 (x64; [Zig](https://ziglang.org) or Visual Studio 2022, see the README of the target)
  * Build tools
    * CMake 3.16 or later
    * A C11 and C++17 compiler (AppleClang, GCC, Clang, Zig, or MSVC)

Athrill uses the following editors for source debugging:

  * Editor
    * [Linux]
      * geany
    * [Windows]
      * Sakura Editor

# Install
-----
This repository holds the CPU-independent core. The `athrill3` executable is built with CMake from a target repository, which pulls in this core through `cmake/AthrillCore.cmake`. For the V850E2M target:

```
git clone https://github.com/toppers/athrill.git
git clone https://github.com/toppers/athrill-target-v850e2m.git
cmake -S athrill-target-v850e2m -B athrill-target-v850e2m/build -DCMAKE_BUILD_TYPE=Release
cmake --build athrill-target-v850e2m/build
```

The target finds this repository as the sibling `../athrill` checkout. To use a checkout somewhere else, add `-DATHRILL_SOURCE_DIR=<path to athrill>` to the first `cmake` command.

Running `athrill3` without arguments displays its usage:

	Usage:athrill -m<memory config file> [OPTION]... <load_file>
	-i                             : execute on the interaction mode. if -i is not set, execute on the background mode.
	-r                             : execute on the remote mode. this option is valid on the interaction mode.
	-t<timeout>                    : set program end time using <timeout> clocks. this option is valid on the background mode.
	-m<memory config file>         : set athrill memory configuration. rom, ram region is configured on your system.


# License
-------
Athrill is licensed under the TOPPERS License Agreement. The copyright notice and the whole text are in [LICENSE](LICENSE).
