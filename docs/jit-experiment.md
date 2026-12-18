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
test/jit/mutation_check.sh build-jit-test   # the tests must catch 9 deliberate faults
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
- refusal of invalid descriptions

Results on 2026-11-09 with sljit 23d64b7:

- macOS arm64: 104,739 checks pass.
- Ubuntu 22.04 x86-64 container: the same checks pass. On this host a missing division guard would kill the process.
- Mutation check: 9 of 9 faults caught.
- The STM32 target built against this core with the option OFF: 694 of 694 ctest pass.

## RISC-V target integration (completed)

The RV64 target now uses the common JIT builder and cache. The core integration
was merged in [athrill #94](https://github.com/toppers/athrill/pull/94), and the
RISC-V integration in
[athrill-target-riscv #19](https://github.com/hakoniwalab/athrill-target-riscv/pull/19).

- Integer ALU and shifts, AUIPC, loads and stores through the PMP-permitted
  memory window, branches, JAL/JALR and FLW/FSW are translated into host code.
  Other instructions use the existing interpreter functions.
- Blocks use direct chaining and an indirect PC table.
- The optional JIT is compiled with `ATHRILL_ENABLE_JIT=ON` and enabled per
  run with `DEVICE_CONFIG_RISCV_JIT 1` (0 or absent selects the interpreter).
- [The RISC-V differential test](https://github.com/hakoniwalab/athrill-target-riscv/blob/main/test/jit_diff_test.c)
  compares the interpreter and JIT on the same architectural hart state,
  emulated clock and memory. The integration PR reports that seven deliberate
  mutations were caught.

### Build and test the RISC-V integration

With compatible checkouts of the core, the RISC-V target, athrill-device and
sljit in sibling directories, run from the workspace root (see the
[target build instructions](https://github.com/hakoniwalab/athrill-target-riscv#checkout-and-build)):

```bash
cmake -S athrill-target-riscv -B build/riscv-jit \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON \
  -DATHRILL_ENABLE_JIT=ON -DATHRILL_SLJIT_DIR="$PWD/sljit"
cmake --build build/riscv-jit --parallel
ctest --test-dir build/riscv-jit -R '^athrill-jit-diff$' --output-on-failure
```

### Recorded PX4 Erbium measurement (2026-11-10)

Source: the [RISC-V integration PR](https://github.com/hakoniwalab/athrill-target-riscv/pull/19)
and the [target README at its merge commit](https://github.com/hakoniwalab/athrill-target-riscv/blob/784cc67b683e9587d250af38733b00c849b43829/README.md#faster-a-block-jit).
The reported host was an Apple M2 Pro (macOS arm64), using the same PX4
`aifoundry_erbium_mavlink` firmware binary for 15 virtual seconds with the JIT
off and on. The target documentation specifies sljit commit `23d64b7`.

| Mode | Host time | Real-time factor |
| --- | ---: | ---: |
| Interpreter | 9.7 s | 1.55 |
| JIT | 3.3 s | 4.5 |

Both runs reported identical guest console bytes and 1,493,367,748 retired
instructions (emulator instruction count; this is not a claim about the guest
`minstret` CSR, which reads zero in the Erbium compatibility mode).
The exact historical command line, full configuration, ELF hash and latency
samples were not retained in these records. The measurements are historical
results, not a new benchmark or a claim of complete flight-log equivalence.

For a repeatable comparison, use the [Erbium guide](https://github.com/hakoniwalab/athrill-target-riscv/blob/main/docs/px4-erbium.md)
to prepare the MAVLink firmware ELF and board files (use a JIT-capable core
rather than the older core in that guide). With the Release build above,
the same binary and board/input configuration, no real-time pacing or
external input, run both modes for 3,000,000,000 emulated clocks (15 s at
200 MHz); change only the runtime JIT flag:

```bash
cp athrill-target-riscv/test/erbium/device_config.txt erbium-jit-base.txt
echo "DEVICE_CONFIG_DEVICE_TREE athrill-device/boards/erbium/erbium.dtb" >> erbium-jit-base.txt
elf=PX4/build/aifoundry_erbium_mavlink/aifoundry_erbium_mavlink.elf
mem=athrill-target-riscv/test/erbium/memory.txt

for mode in 0 1; do
  cp erbium-jit-base.txt "erbium-jit-${mode}.txt"
  echo "DEVICE_CONFIG_RISCV_JIT ${mode}" >> "erbium-jit-${mode}.txt"
  time build/riscv-jit/athrill3 -c1 -m "$mem" \
    -d "erbium-jit-${mode}.txt" -t 3000000000 "$elf" \
    > "erbium-jit-${mode}.stdout" 2> "erbium-jit-${mode}.stderr"
done
```

This is a rerun recipe based on the documented target setup, not a transcript
of the historical measurement. Check the expected timeout, compare the guest
console bytes separately from simulator diagnostics, compare the emulator's
retired instruction counts, and calculate RTF as virtual time divided by wall
time. Record the exact source revisions, compiler, ELF hash, configuration
and individual timings with any new result.

### Verification scope and remaining work

- The recorded Erbium run establishes equality of console output and retired
  instruction counts for that case; the differential test covers the
  architectural state, clock and memory for its test cases.
- An independent comparison of complete PX4 flight logs (including ULog), the
  guest `minstret` CSR, and additional RISC-V host/firmware configurations was
  not reported by the original Erbium benchmark. Do not infer these results
  from the console comparison. The original RISC-V report covers Apple
  Silicon; other host configurations require their own evidence.
- The JIT remains optional and off by default. The target must supply guards
  and maintain the guest's exact instruction, exception and clock semantics.
