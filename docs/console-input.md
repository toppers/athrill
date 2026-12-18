# Console input from the terminal

Targets that support terminal input can use the same terminal for guest console output
and input. Athrill reads stdin when all of these conditions hold.

1. Athrill runs outside the interactive debugger (`-i` and `-g` use debugger mode).
2. Stdin is a terminal available to Athrill. Redirected files and pipes are unaffected.
3. The target returns `TRUE` from `target_console_input_supported()`.
4. [`DEVICE_CONFIG_CONSOLE_STDIN`](configuration.md#console-input) is nonzero. It defaults to `1`.

Athrill reads one character at a time as it becomes available and leaves echo to the
guest. Tab and arrow-key sequences reach the guest as input bytes. On POSIX, Athrill
uses termios to disable canonical input, echo, and input translation while keeping
Ctrl+C as an interrupt. On Windows, Athrill disables line input and echo, keeps
processed input for Ctrl+C, and enables virtual terminal input for key sequences.
When stdout is a console, Athrill also enables virtual terminal processing on it,
so the classic console host interprets the guest shell's line editing sequences
(`ESC[K`, cursor moves) as Windows Terminal does.
Athrill restores the saved terminal modes on normal exit, the `-t` limit, errors that
exit the process, and Ctrl+C. On POSIX the SIGTERM shutdown path also restores it.

## Clock stamps and buffering

A reader thread puts bytes in a lock-free ring shared with the CPU thread. If the
ring fills, the reader waits for space before reading again. The reader never
accesses the Athrill clock. In the non-debugger loop, before ticking devices, the CPU
thread moves the pending bytes into its own buffer and stamps them with the current
emulated clock. With no pending input, the loop only loads a relaxed atomic flag.

The stamped buffer holds up to 4 KB of input bytes plus their clock stamps. It drops
the oldest unread byte when full. The CPU thread calls `target_console_input_arrived()`
after stamping a batch so the target can request a UART tick even when it normally
skips ticks. The console UART is the sole consumer. Its host operation uses
`cpuemu_console_input_read(since, &byte)` on the CPU thread, which discards bytes
stamped before `since`, then returns and consumes the oldest remaining byte if one
is available.

## The UART receiver's start clock

The console UART model records its start clock each time the receiver becomes enabled
with UE and RE both set. When the receiver is enabled, RDR is free, and a character
time has passed, the model reads using that start clock. This discards input stamped
before the receiver was ready and spaces accepted bytes one character time apart.
Re-enabling the receiver establishes a new start clock. Debugger serial input keeps
its existing queue and reaches the receiver first.

Targets that implement both console input hooks set `ATHRILL_TARGET_HAS_CONSOLE_INPUT`
to `ON` before including `AthrillCore.cmake`. Otherwise the core supplies hooks that
report console input as unsupported and ignore arrival notifications.

## Several machines in one process

On POSIX, in builds with `ATHRILL_ENABLE_MULTI_INSTANCE=ON`, keyboard input in a
`--machine` run goes to the machine started with `--console stdio`. With
`--console-port <port>` before the first `--machine`, every machine's console can
be reached with `athrill-console --port <port> --machine-id <n>`.

The TCP attach protocol uses one line, `machine <n>` followed by a newline, with
an `ok` or `error: ...` reply. One client per machine can be attached at a time.

## Future replay

A future input log could record each byte and its emulated clock stamp. Feeding those
bytes back at the recorded clocks would replay the typed session.
