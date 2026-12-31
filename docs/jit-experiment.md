# JIT experiment and target integration

The block JIT is an optional, experimental capability integrated into the
Athrill core and supported by the STM32 and RISC-V targets. It is not built
unless `ATHRILL_ENABLE_JIT=ON`.

## What the core provides

The core part is `src/main/jit/athrill_jit.h`. It is target-independent and uses
[sljit](https://github.com/zherczeg/sljit) (BSD-2-Clause). It has two parts:

- **Block builder.** A target describes one block of guest instructions with these operations:
  - `mov`, `movs` and `alu` (add, sub, mul, and, or, xor, shifts, div and rem) on CPU-structure fields, context fields, host variables and immediates
  - `jump_if` with labels
  - `call` of a C function, with its int result kept
  - `count`, which counts the executed instructions
  - `exit` and `exit_if`

  The builder turns the block into one host function. The target can emit native operations or call its existing execute function (call-threaded), and it can mix the two within one block.
- **Table lookup.** `athrill_jit_look_up()` finds the entry of an address in a direct-mapped table of the target, compares its tag and gives the value to add for the host's address. A target with address translation uses it for its TLB.
- **Near entry.** A link between two blocks that need no new entry check can go round it (`athrill_jit_near_entry()`, `athrill_jit_chain_link_near()`).
- **Direct links** (macOS on arm64). A linked exit is one branch instruction, written into the exit when the link is made and taken out when it goes. Elsewhere, and when the block is more than 128 MB away, the exit jumps through its slot in memory, which does the same but costs more: see "Direct links" below. `-DATHRILL_JIT_DIRECT_LINKS=0` as a compile definition turns them off.
- **Block cache.** It holds compiled blocks by (pc, key). A block is dropped when the target's generation for that code changes. When the cache is full, it is flushed.

## What the target keeps

The target keeps everything that defines the guest:

- semantics: flags, shift ranges, division by zero, traps
- where a block ends
- clock and counter rules
- precise state: pc and clock are up to date before a call and at an exit
- the dispatch loop, with its budget

The core only guarantees that the host never traps:

- Division must be guarded by the target. The builder refuses an immediate divisor of 0, or of −1 for a signed division.
- Shift counts are masked by (width − 1), as in RISC-V. An Arm target must guard register shifts of 32..255 itself.

## Build and test

```bash
cmake -S test/jit -B build-jit-test -DATHRILL_SLJIT_DIR=../sljit
cmake --build build-jit-test
ctest --test-dir build-jit-test --output-on-failure
```

```bash
test/jit/mutation_check.sh build-jit-test   # the tests must catch every deliberate fault: 20 on macOS arm64, 13 elsewhere
```

The unit tests (`test/jit/jit_test.c`) compare every result with an independent C reference:

- alu for all operations and operand kinds, 32-bit and 64-bit
- mov widening
- all conditions
- `exit_if`
- `call` and its result
- the RISC-V division rules written with guards
- a toy target: an interpreter and a JIT with native and call-threaded instructions give identical state, clock and counts under many budgets, including traps in the middle of a block
- the cache
- linked blocks, the table for branches to a register, and the near entry
- links under change: 24 random blocks whose links are made, moved and taken away between runs and by a call from the running block, while blocks are freed and made again; every step must go where a table says; alone and with four machines in threads of their own
- the lookup in a table (a target's TLB) before a memory access
- refusal of invalid descriptions

Results on 2026-11-09 with sljit 23d64b7:

- macOS arm64: 104,739 checks pass.
- Ubuntu 22.04 x86-64 container: the same checks pass. On this host a missing division guard would kill the process.
- Mutation check: 9 of 9 faults caught.
- The STM32 target built against this core with the option OFF: 694 of 694 ctest pass.

On macOS arm64 the tests run three times: with direct links, with every link through its slot (`athrill-jit-slots`), and with a branch that reaches 8 KB only, so that both kinds are mixed (`athrill-jit-reach`).

## Code memory

Athrill supplies sljit with space for generated code. It takes memory from
the host in multiples of 64 KiB and aligns each block to 8 bytes. The pool
keeps a list for each size range and a bitmap showing which lists have room.
An allocation checks up to four blocks in its own range. If none fits, it
takes the first block in the next larger range with space.

Freeing a block joins it with any free neighbours. A whole chunk goes back
to the host if the remaining chunks would still hold more than one and a
half times the space in use. After the last free, one chunk stays ready.
On arm64 Macs, each thread can write code after allocation and run it after
sljit finishes writing or the thread frees a block.

The `athrill-jit-code-memory` test checks for overlap and damaged contents
across four threads. With 100,000 holes, the search took six steps on macOS
arm64. The limit is nine, counting four candidates, four bitmap words and
one larger block.

## Direct links

An exit has a NOP before the jump through its slot. Linking replaces the NOP by a branch to the block, and unlinking puts the NOP back. The Arm architecture allows these two instructions to be exchanged while another processor may run them. macOS lets a thread either write or run code pages, so each change switches the calling thread to writing and back; unlinking many exits does it once.

Measured on 2026-12-26 on a Mac: PX4 on a Pixhawk 4 and Linux with ROS 2 on four Armv8-A cores, in one process, each in a thread of its own, flying a drone among eight stops for 82 virtual seconds.

| | Through the slot | Direct |
|---|---|---|
| 82 virtual seconds, 1 run each | 59.8 s | 50.0 s |
| 24 virtual seconds, median of 3 alternating runs | 16.46 s | 14.15 s |
| Host cycles, 24 virtual seconds | 78 G | 67 G |
| Host instructions, 24 virtual seconds | 213 G | 212 G |

The consoles, the SD card, the F-RAM, the traffic between the two machines and the LiDAR data were the same in both. The host executes as many instructions as before, in fewer cycles. Before the change, about 40% of the samples in PX4's translated code were at the first instructions after a jump to another block.

Not done: Linux on arm64 and x86-64 hosts, which still jump through the slot.

## RISC-V target integration

The RV64 target uses the common JIT builder and cache. The core part was merged
in [athrill #94](https://github.com/toppers/athrill/pull/94) and the RISC-V part
in [athrill-target-riscv #19](https://github.com/hakoniwalab/athrill-target-riscv/pull/19).

- Integer ALU and shifts, AUIPC, loads and stores through the PMP-permitted
  memory window, branches, JAL/JALR and FLW/FSW become host code. Other
  instructions call the existing interpreter functions.
- Blocks use direct chaining and an indirect PC table.
- Build with `ATHRILL_ENABLE_JIT=ON` and turn it on per run with
  `DEVICE_CONFIG_RISCV_JIT 1` (0 or absent selects the interpreter).
- [The differential test](https://github.com/hakoniwalab/athrill-target-riscv/blob/main/test/jit_diff_test.c)
  (ctest `athrill-jit-diff`) runs the interpreter and the JIT on the same hart
  state, clock and memory and compares them. Seven deliberate faults were caught.

Result recorded in athrill-target-riscv #19 on 2026-11-10 (Apple M2 Pro, the
same PX4 `aifoundry_erbium_mavlink` ELF, 15 virtual seconds, sljit 23d64b7):

| Mode | Host time | Real-time factor |
| --- | ---: | ---: |
| Interpreter | 9.7 s | 1.55 |
| JIT | 3.3 s | 4.5 |

Both runs printed the same guest console bytes and retired the same
1,493,367,748 instructions (counted by the emulator). Full flight logs were not
compared.
