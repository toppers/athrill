# Snapshots: save a running simulation and go on from it later

Status: in work. The common part and the ARM926 are built. Issue: toppers/athrill#141. The device models' side is
`docs/design/snapshot.md` in athrill-device.

A snapshot is a directory with the state of all machines, the buses between them and the physics at one moment
of virtual time. Athrill can start from it again later, as often as you like, also on another computer.

```sh
athrill3 --save 12500ms:ready --machine -c1 -m memory.txt -d device.txt program.elf
athrill3 --restore ready      --machine -c1 -m memory.txt -d device.txt program.elf
```

The second command behaves from 12.5 s on as the first one did.

## Commands

| Where | Form | Meaning |
|---|---|---|
| before the first `--machine` | `--save <time>:<directory>` | Save at the first shared boundary at or after the time, then go on. May be given several times |
| before the first `--machine` | `--restore <directory>` | Start from the snapshot. The machines are given as for the run that saved |
| before the first `--machine` | `--noise-seed <number>` | With `--restore`: all noise goes on with this seed |
| before the first `--machine` | `--noise-seed <name>=<number>` | Only the noise of that name, as `kind` `noise` in `snapshot.json`. May be given several times |
| test file | `save "directory"` | A step: save at this boundary, then the next step |
| test file | `options --restore <directory>` | All steps start at the restored moment |

A time is a whole number with `us`, `ms` or `s`, as in [test files](test-files.md). Both need machines that share
their time, so `--machine` or `--test`. A single `--machine` gets the built-in conductor when one of them is given.

**A run with a save or restore opens the SD card image read-only.** The program's writes go to a private file
for each machine. Only a snapshot keeps them after the run. Keep the original image unchanged for as long as
you need the snapshot. You can move it and set the new path in the device configuration.

A snapshot is never changed after it was made. `--save` to a directory that exists is an error.
If a save asked for with `--save` or `save` is refused, Athrill prints all reasons. A test fails at that step.
With `--save` the machines go on, and the exit status is 1 at the end.

## Before you give a snapshot away

Memory and changed disk blocks can contain typed text, keys, passwords and file contents. Give a snapshot and
the image it needs only to people who may have all of it. Keep them out of public repositories and CI artifacts
unless the machine was made for that.

## The moment

The snapshot is taken in the conductor's boundary callback at time `C`, while all machines wait:

```text
bus.work(C)  ->  physics.work(C)  ->  test steps of C  ->  SAVE  ->  the next window is allowed
```

At this point each machine has finished every clock before `C`. For the clock at `C` it has not yet taken console input,
ticked a device or executed an instruction (`cpuemu_thread_run_nodbg`). The copies of named tests start at the same point.

A restored run starts with the window after `C` already allowed. Machines then do the clock at `C` once, and the
callback of `C` is not run a second time.

What is under way at `C` is saved as values: the bytes left, the time of the next step, frames waiting for delivery.
Nothing is finished early, and nothing is waited for, with one exception: physics steps that a worker thread already
computes are completed, and their unread results are saved.

## Two phases

**Save**

1. *Ask.* Every part says whether it can be saved. Nothing is written. If any part cannot, all reasons are printed
   together and the run goes on.
2. *Save.* The parts write into `<directory>.partial`, `snapshot.json` comes last. Then the directory gets its name.
   On an error it is removed.

**Restore**

1. `snapshot.json` is read, and the size and SHA-256 of every file are checked.
2. The machine count and window must match before Athrill makes the machines.
3. The machines are built and started as usual, but told that they are being restored. A part then does not open
   outputs, start physics steps or send. Each machine opens its configured disk image read-only and creates
   its own empty file for changes.
4. Athrill compares the two sets of `must_match` tables. It prints all differences together.
5. *Check.* Each part reads its values and checks them. The host compares each disk image with the
   size and SHA-256 in its device's part. Nothing is changed yet. All reasons are printed together.
6. *Load.* Every part takes its values. No interrupt, callback, byte or write to a register happens.
7. *Loaded.* All values are in. Every part makes what it derives from its own values and opens its outputs.
8. The machines run.

## The directory

```text
ready/
  snapshot.json
  0/cpu.bin  0/clock.bin  0/console.bin  0/memory-map.bin  0/c0000000.mem
  0/runtime.bin  0/part-6.bin  0/part-7.bin
  bus.bin  test.bin
```

The file name follows from the machine, kind, name and position of the part. Athrill checks it on restore.
For `part-6.bin`, the 6 counts from zero across all machines and then the shared parts. Noise counts too.

```json
{
  "format": 1,
  "time_ns": 12500000000,
  "window_ns": 1000000,
  "must_match": {
    "system": "macos-arm64",
    "bus": "...",
    "bus config": "..."
  },
  "machines": [{
    "must_match": {
      "arch": "arm926",
      "core": "...",
      "target": "...",
      "program": "...",
      "memory map": "...",
      "device tree": "...",
      "setting DEBUG_FUNC_ENABLE_SKIP_CLOCK": "1"
    },
    "parts": [
      {"kind": "cpu", "name": "", "type": "arm926", "version": 1, "file": "0/cpu.bin", "size": 11242, "sha256": "..."},
      {"kind": "clock", "name": "", "type": "athrill", "version": 1, "file": "0/clock.bin", "size": 41, "sha256": "..."},
      {"kind": "console", "name": "", "type": "athrill", "version": 1, "file": "0/console.bin", "size": 8, "sha256": "..."},
      {"kind": "memory-map", "name": "", "type": "athrill", "version": 1, "file": "0/memory-map.bin", "size": 12, "sha256": "..."},
      {"kind": "memory", "name": "0xc0000000", "type": "blocks", "version": 1, "file": "0/c0000000.mem", "size": 82088, "sha256": "..."},
      {"kind": "runtime", "name": "", "type": "athrill-device", "version": 1, "file": "0/runtime.bin", "size": 210, "sha256": "..."},
      {"kind": "device", "name": "/soc/serial@1d0c000", "type": "ti,am1808-uart", "version": 1, "file": "0/part-6.bin", "size": 97, "sha256": "..."},
      {"kind": "device", "name": "/soc/mmc/sd-card", "type": "zephyr,sdmmc-disk", "version": 1, "file": "0/part-7.bin", "size": 177, "sha256": "..."},
      {"kind": "noise", "name": "/body/gyro", "type": "...", "version": 1, "values": {"seed": 7, "drift": 0.0125}}
    ]
  }],
  "parts": [
    {"kind": "bus", "name": "", "type": "athrill-device-bus", "version": 1, "file": "bus.bin", "size": 340, "sha256": "..."},
    {"kind": "test", "name": "", "type": "athrill", "version": 1, "file": "test.bin", "size": 32, "sha256": "..."}
  ],
  "outside": [
    {"kind": "network", "need": "a connection"}
  ]
}
```

| Member | Meaning |
|---|---|
| `time_ns`, `window_ns` | The conductor's: the boundary `C` and the length of a window |
| `must_match` | What has to be the same. Each value is text. Files are given by their SHA-256 |
| `machines` | One entry per machine, in command line order. Each has its own `must_match` and `parts` |
| `parts` | The state of one machine or, at the top level, the shared state. Kind and name together are unique there |
| `outside` | What has to be there on restore. This is for people. An entry shared by all machines omits `machine` |

Each machine gives its architecture, core and target versions, program, memory map and device tree.
A device setting has the name `setting <key>`. Host paths, ports and addresses are left out.
The shared table gives the system. With a bus it also gives `bus` and `bus config`.
With physics it gives `physics` and `physics cycle` in ns. Only the entries in use are present.

Strings copy bytes from 0x80 up as they are. A Unicode escape can only give a byte below 0x80.

The snapshot has no date and no path, so two saves of the same state are the same, byte for byte.

### Values

A part's file is its values in the order of its function, without names or padding. Integers are little endian and
have a fixed width, a boolean is one byte with 0 or 1, and floating-point numbers are their IEEE 754 bits.
A list is its count and then its elements. A noise part has named `values` in the JSON, so that people can
read and change it. An integer above 2^53 is a string of its hexadecimal digits, and so is a floating-point
number that is not finite.

A test saves a shared part `test` of type `athrill`, version 1. It starts with the current `limit` in ns.
For each machine it has the console output after the last match, the unfinished line and the number of
bytes of that line already recorded. Each string has its length first, then its bytes. All numbers are u64.
A run without `--test` skips this part. A test can also start from a snapshot without it.

### Memory and disks

A memory `blocks` file has the size of the region and only those blocks of 4096 bytes that are not all zero:

```text
u64 size    { u64 offset   block } ...
```

The blocks are in increasing order. Each has 4096 bytes or the remaining bytes of the region.
The file ends after the last block. On loading, Athrill clears the gaps and the end of the region.

The memory map gives the regions and the heap layout. The part `memory-map` says which regions have
memory behind them. It also holds the heap bitmaps and free counts, and the last regions found for
reads and writes. With overlapping regions these hints decide which one an access gets.

The card's part (`zephyr,sdmmc-disk`, version 1) has its usual values followed by the image size,
the 64 characters of its SHA-256 and the changes:

```text
u64 image size   64 characters   u64 count   { u64 unit   4096 bytes } ...
```

The first write to a unit copies its 4096 bytes into the machine's sparse file at the same offset. From then
on the machine reads and writes that unit there. The numbers start at zero and strictly increase in the
snapshot. A write counts even if the bytes equal the image or are all zero. Reset keeps the changes.
A restore puts them in a fresh file, so its next save includes the changes from both runs.

The host refuses a save if the image was replaced or its size or modification time changed since opening,
or if a read or write of the disk failed earlier in the run.
On restore a missing image or a mismatch names the setting and path. Two machines can share the same image.

### Only the difference to an earlier snapshot

*Not in the first version, which refuses a part with `base`.*

Memory can refer to another snapshot. Such a part has one more member:

```json
{"kind": "memory", "name": "0x0", "type": "blocks", "version": 1, "file": "0/0.mem", "size": 52440, "sha256": "...",
 "base": {"snapshot": "../booted", "sha256": "..."}}
```

`snapshot` is relative to this snapshot's directory, and `sha256` is that of the base's `snapshot.json`, which in turn has
those of its files. The part of the same machine, kind and name is meant. The file then has every block that
differs from the base, also one that is now zero. A block that is not in the file is the base's.

- Differences are found by comparing with the base while saving. Writes are not counted during the run.
- The base has no `base` itself. All other parts are always complete.
- A base that is missing, was changed, or has no such part or another size is refused by name.
- `--save-base <directory>` before `--save` asks for it. `athrill3 --join-snapshot <directory> <new directory>` makes a
  snapshot without a base, to give away.

### Time for large memories and disks

Measured on an Apple Silicon Mac with 1 GiB of random data, in seconds. The computer had other work at that time.

| Step | s per GiB |
|---|---|
| Write a `blocks` file from memory | 2.1 |
| SHA-256 of a file, the portable code of the first version | 4.9 |
| Look for zeros in empty memory | 0.2 |
| Check a `blocks` file and read it into memory | 0.5 |
| SHA-256 of a file with the CPU's instructions for it (OpenSSL) | 0.6 |

These are timings for individual steps. With the portable hash, a 4 GiB image takes about 20 s to hash
the first time. The process reuses the hash for the same path, size and modification time. Each save
writes only the marked units of the disk. A restore checks the image and reads those units.

For larger boards the next steps are to use the CPU's SHA-256 instructions where available, hash a
part while writing it and save only the difference in memory, as above.

Restoring once and copying the process for each test, as `--test` does, needs none of this again.

## What makes a snapshot complete

- Every device in the machine's device tree has a part. A model with nothing to save says so with version 0.
  A model that says nothing is an error.
- On restore every part has to be present and used. Only the shared test part is optional.
- Lines and links have two ends, and each end saves what it saw last. Neither is worked out from the other.

### Several cores

At the boundary all cores have done every clock before `C`, but they do not have the same clock: one may be further. There is
no "next core" to save. The scheduler takes the core that is furthest behind and, among equals, decides by its fixed rule, so
these values are enough. They are in `clock`: for each core the clock of its next instruction, whether it sleeps, and
whether it waits (`AthrillCoreScheduler`).

A core's exclusive monitor (valid, address, size and the data that the load found) is in `cpu`. It has a pointer to the host's
memory, which is looked up again from the address. The limit up to which a core may do ordered accesses is set anew before each
run of a core and is not saved. The same holds for flags that are only used inside a run, so the ask step checks that they are
clear.

### Made again

What the program cannot see is made again: decoded instructions, JIT code, lookup tables, the order of ticks.
How long a core runs at a time must not depend on the JIT, or the cores' order would change with empty JIT code.
This was tried on the Armv8-A target before its state is written. The blocks of all four cores were thrown away after every
round, after every 7th and after every 1000th, and the runs compared with one that keeps them and one without the JIT.
The clock, the order of the cores, their registers and their exclusive monitors were the same in each of the 23929352 and 2581813
rounds of two test programs (`smp`, `order`). Memory was not compared directly, and Linux was not tried.

The ARM926's TLB is saved. The program can change a page table without telling the TLB, and then sees the old entry.

## What is refused

Each message names the machine, the part and the reason.

On save:

- machines without a common time, `--time` with another conductor, cores in threads of their own
  (`DEBUG_FUNC_PARALLEL_CORES`), the debugger
- a machine that has ended, failed or been asked to stop
- a CPU, device model, bus, physics or sensor library without save and restore
- physics or a simulator in another process, and shared memory with one
- calls into a library of the host (`DEVICE_CONFIG_HOST_FUNCTION_LIBRARY`)

On restore, also:

- another format, version of a part, system, core, target or library
- other machines, inputs, settings, `--max-delay-usec` or `--physics-cycle-usec`
- a missing or additional part, a member that this version does not know, a wrong size or SHA-256, a value out of its
  range

Network, consoles over TCP or the terminal, screens over VNC and sound do not stop a save. One line tells that they
are outside. After a restore they begin as new connections: to the program it looks as if the cable had been
pulled and put back. Files that a device writes, such as a recording, begin anew. Bytes for a program that come from
outside after the restore can make its run differ, as in any run.

## Interfaces

`athrill_state.h` has the types that all parts share. It is from athrill-device, and athrill3 has a copy, as with
the bus and the physics. Its functions and how a device model uses them are described there.

One function handles all steps, so that the save and the restore cannot differ in order. `AthrillStateIo` has the
values of one part and is described with the device models.

```c
typedef enum {
	ATHRILL_STATE_ASK,	/* can it be saved? */
	ATHRILL_STATE_SAVE,
	ATHRILL_STATE_CHECK,	/* read and compare, change nothing */
	ATHRILL_STATE_LOAD,	/* take the values, no effect on others */
	ATHRILL_STATE_LOADED	/* everybody has them: make what follows from them, open outputs */
} AthrillStateMode;

typedef struct {
	uint32_t abi;
	uint32_t struct_size;
	AthrillStateMode mode;
	void *context;
	/* The values of a part, until end(). NULL: nothing to do for it, it was refused or the mode is LOADED. */
	const AthrillStateIo *(*begin)(void *context, const char *kind, const char *name, const char *type,
		uint32_t version);
	void (*end)(void *context);
	/* A region of memory. data NULL: it has none now. */
	void (*memory)(void *context, uint64_t start, uint8_t *data, uint64_t size);
	/* The part cannot be saved or restored. */
	void (*refuse)(void *context, const char *kind, const char *name, const char *reason);
	void (*outside)(void *context, const char *kind, const char *need);
} AthrillStateParts;
```

| Who | Interface | A version without it |
|---|---|---|
| CPU module | `AthrillCpuModule`, ABI 8, three functions below | is not loaded: host and module come from one core anyway |
| CPU, in a target | `void target_state(const AthrillStateParts *parts)`, with `ATHRILL_TARGET_HAS_STATE` | builds, and is refused by name |
| Devices of a machine | `athrill_device_state(runtime, parts)` | is refused |
| Bus | another symbol of the module, `athrill_device_bus_state` | works, and is refused |
| Physics | another symbol of the module, `athrill_physics_state` | works, and is refused |
| Conductor | inside athrill3: `resume_conductor(conductor, boundary)` | another one (`--time`) is refused |

```c
	/* After create, before load, for a run with snapshots. The private directory lasts until destroy. */
	void (*snapshots)(AthrillCpuMachine *machine, const char *directory, int restoring);
	/* At a boundary with the machine waiting, or after start and before run. */
	void (*state)(AthrillCpuMachine *machine, const AthrillStateParts *parts);

	/* After load. The host hashes the bytes if contents is nonzero. */
	void (*identity)(const AthrillCpuMachine *machine, void *context,
		void (*item)(void *context, const char *name, const void *value, size_t size, int contents));

/* In AthrillStateIo, called from the part's fields in every mode */
	void (*disk)(void *context, const char *setting, const char *path);

/* athrill_physics_state, athrill_device_bus_state */
typedef void (*AthrillPhysicsState)(const AthrillStateParts *parts);
typedef void (*AthrillDeviceBusState)(AthrillDeviceBus *bus, const AthrillStateParts *parts);
```

`athrill3` alone knows the directory, JSON and SHA-256. A CPU module goes through its machine in a fixed order:
`cpu`, `clock`, `console`, `memory-map`, `memory`, then the devices. After the machines come the bus, the physics and the test.

On a restore the host calls the physics module's `open` and `ready`, but not `work(0)`.

A library that computes ahead has to know of the restore **before** it is made, as it otherwise starts its first step at
once. So the word is passed on from the outside to the inside, always before the call that makes something:

| Who is told | How |
|---|---|
| A CPU module | `snapshots` with `restoring` set before `load` |
| A device model | the host functions `restoring()` and `changes_directory()`, valid from `create` on |
| A physics module | an optional symbol, `athrill_physics_restoring`, called before `open` |
| A library that a device model or a physics module uses | an argument or a call of its own before it makes a world, a vehicle or a sensor |

It then loads its models and makes its objects, but starts no step, draws no random number that is visible later and sends
nothing. A library that cannot be told may finish its first step, if that has no effect outside, and has all of its values
replaced by `LOAD`. It must be idle then. A library that can do neither refuses.

### Inside a machine

| Part | Has |
|---|---|
| `cpu` | The target's: registers, system registers, TLB, interrupt inputs, halt and wait, the target's interrupt controller |
| `clock` | The present clock, the interval to the next interrupt, halt and skip flags, each core's clock, a clock of the next pacing or progress report relative to the present one |
| `console` | Bytes that wait for the program, with their clocks, and those without a clock yet |
| `memory-map`, `memory` | As above. Device regions belong to the devices |

`configure_cpu()` writes the start address into the CPU. It is called before the check, and `run()` does not call it again.
Real-time pacing starts anew at the restored clock.

### Physics that is ahead of the CPU or behind it

There can be two lists, each with its times: results that the CPU has not seen yet, and commands that the physics has
not used yet. Either may be empty, depending on the kind of physics, and is not assumed to be so at a boundary. The part
that owns a list saves it. The state of the world itself is a part `world`, from the library that has it.

### Sensors and noise

A measured value follows from the true value, the time and the noise. A sensor has two parts:

- `sensor`, a file: the time of the next measurement, the held value, the present state of its random generators, the
  seed they were made from, offsets drawn at the start, and the history of a delay or a filter.
- `noise`, readable in the JSON: only the seed and the present drift.

The generators are put back at once and not by drawing again. A sensor library without these functions is refused.

`--noise-seed` gives the noise another seed on restore. The world, the machines and all values up to the moment are then
the same, and only the noise from there on differs. The drift goes on from its present value. A name that the snapshot
does not have is an error. The sensor sees that the seed is not that of its generators, and starts them anew on LOADED.
Offsets drawn at the start stay.

Generators of another C++ standard library go on with other numbers, so the sensor saves its name and refuses another.

## Normal runs

Without a save or restore the SD card opens the image for reading and writing as usual. A block access
checks for a changes file once and uses the same system calls as before. The conductor gets no extra
callback. With `--save` there is one comparison at each boundary.

## Tests

The strongest check needs no knowledge of the parts:

```text
A: start ------------------ save at T1 ------------ save at T2
B:                  restore T1 -------------------- save at T2
```

Both snapshots of T2 have to be equal, file by file, and so do the record of B and the part of A's record after T1.
A difference names the part in which it begins.

| Test | Shows |
|---|---|
| Program without a robot: T1 at 100 consecutive boundaries, `--max-delay-usec 1` | No moment is special |
| Restore, then save at the same moment | The same files |
| Ten restores | The same record |
| Moments in a transfer, see athrill-device | A line's two ends fit |
| Two machines on a bus with a frame under way | It arrives once |
| Another input after a restore | Only that run changes. The snapshot stays as it was |
| Copied to another directory, and another computer of the same system | Nothing depends on the place |
| JIT and tick skipping on and off, with empty JIT after the restore | They cannot be seen |
| Each byte of each file changed, a file cut off, a part removed, another version | Refused, with the part's name |
| A model without the functions | Refused before anything is written, together with the other reasons |
| Record and speed of runs without a snapshot, before and after | Nothing changed |

A tool compares the members of each state's structs with its function and fails if one is missing, see athrill-device.

## Later

- The difference in memory to an earlier snapshot, as above.
- A tool that compares two snapshots and names the first part and value in which they differ. The files have no names,
  so it asks the parts: `AthrillStateIo` gets the name of each value.
- `boot.py` for the Raspberry Pi saves and restores. It prepares the entry for ssh, and tells how to log in when that
  works again.

## Not covered

Snapshots for other versions or systems, simulators in processes of their own, connections of the host, a difference to a
difference, saving on a key press.
