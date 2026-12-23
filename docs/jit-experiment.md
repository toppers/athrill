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
test/jit/mutation_check.sh build-jit-test   # the tests must catch 13 deliberate faults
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
- the lookup in a table (a target's TLB) before a memory access
- refusal of invalid descriptions

Results on 2026-11-09 with sljit 23d64b7:

- macOS arm64: 104,739 checks pass.
- Ubuntu 22.04 x86-64 container: the same checks pass. On this host a missing division guard would kill the process.
- Mutation check: 9 of 9 faults caught.
- The STM32 target built against this core with the option OFF: 694 of 694 ctest pass.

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
