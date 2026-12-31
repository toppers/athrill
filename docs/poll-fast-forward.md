# Fast-forward of polling loops

Firmware often waits in a loop that reads a device register until a bit changes, for example until the UART has room
for the next character. The CPU is not asleep then, so clock skipping (`DEBUG_FUNC_ENABLE_SKIP_CLOCK`) does not help,
and Athrill executes every turn. With this option it counts the turns at once, up to the next moment at which something
can change. **The simulated results are the same**: registers, clocks, instruction counts, the times of interrupts, the
console and the files of a [snapshot](snapshot.md).

It is off by default, in the build and in the run:

| | |
| --- | --- |
| Build | `-DATHRILL_ENABLE_POLL_FAST_FORWARD=ON`. Without it nothing is compiled in. CMake stops if the target does not support it. |
| Run | `DEVICE_CONFIG_POLL_FAST_FORWARD 1` in the device configuration. |

At the end the target prints `POLL FAST FORWARD loops=<times> clocks=<clocks>` on stderr. In a build with
the option, the setting is not compared when a snapshot is restored: a run saved with it can go on without it, and the
other way round.

It is not the tick skip of the devices (`ATHRILL_DEVICE_ENABLE_TICK_SKIP`), which leaves out calls to device models, nor
clock skipping, which jumps while the CPU sleeps.

## Why the results are the same

Athrill executes instructions in batches. Within a batch only the CPU's own instructions change the machine. The next
event of a device, the end of the run (`-t`), the time to save, the time that several machines share and console input
all come between batches. The turns are only counted up to the end of the batch, so none of them is passed. The debugger
executes without batches, so nothing is counted at once there.

A loop is counted when one whole turn, executed instruction by instruction in this batch,

- came back to the same instruction with every register as it was;
- only loaded, calculated and jumped: no store, no access to a CSR, no trap;
- read only device registers whose model calls `stable_read` of athrill-device: reading has no effect, and the value
  stays until the next event or write.

Everything else is executed as before. That includes a loop that counts down a limit, one that calls a function that
saves registers on the stack, and one that reads a register whose model does not make this promise. With more than one
core the option is off by default. A target that runs its cores one at a time within a round can enable it.
While one core has its turn, no other core executes, so the memory that the loop reads cannot change.
With several cores and `DEBUG_FUNC_PARALLEL_CORES 1` the option stays off and Athrill warns.

## For a target

Set `ATHRILL_TARGET_SUPPORTS_POLL_FAST_FORWARD` before including `cmake/AthrillCore.cmake`, find the loop, and count its
turns with `athrill_poll_fast_forward_clocks()` ([header](../src/inc/athrill_poll_fast_forward.h)). The hook `stable_read`
is a good place to start from: a loop that does not read such a register costs nothing. athrill-target-riscv does it for
the ESP32-C3.

With `ATHRILL_TARGET_MULTI_CORE_BATCH`, define `ATHRILL_TARGET_POLL_FAST_FORWARD_MULTI_CORE` in `cpu_config.h`
to allow this with several cores. With several running cores, count only whole turns up to and including the
last clock at which this core may read devices (`order_limit` of `cpu_supply_clocks_in_order`). The ESP32-S3
uses this rule.
