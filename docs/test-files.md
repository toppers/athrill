# Console tests with athrill3

A test file starts your program, sends input to its console and checks what comes back.
Athrill runs the steps in virtual time on one or more machines.
Build with `ATHRILL_ENABLE_MULTI_INSTANCE=ON` and use `athrill3 --test` in CI for an exit status, a record and a JUnit report.

## Log in to Linux

The examples use sibling checkouts of `athrill`, `athrill-device` and the two targets.
Run the commands from their parent directory. Here the Armv8-A build is in `build-armv8a`
and the STM32 build is in `build-stm32`.

The Armv8-A target's `test/linux/build.sh` makes `build/linux-login.elf` and
`build/board-login.dtb`. Its `test/linux/device-test.txt` selects that board and
enables clock skipping, device tick skipping and the JIT when available.
For your own program, use its memory map, device configuration and ELF on the first line.

`test/linux/login.test` in the Armv8-A target contains the whole test.

```text
machine linux -c1 -m memory.txt -d device-test.txt build/linux-login.elf
limit 30s
wait "athrill login: "
send "root\n"
wait "Password: "
send "athrill\n"
wait "~ # "
send "echo $((40 + 2))\n"
wait "\n42\n"
wait "~ # "
```

The shell echoes the expression. The answer `42` appears only after the shell evaluates it.
The newlines require a line of its own, and the last wait checks that the prompt returns.

```sh
./build-armv8a/athrill3 --test athrill-target-armv8a/test/linux/login.test --record build-armv8a/login.txt --junit build-armv8a/login.xml
```

After the loader and device messages, the last line on standard output is

```text
PASS login.test: 9 steps, 0.384 s of virtual time
```

The count includes `limit` and each `wait` and `send`.

## One start, many tests

In [login.test](../examples/test-files/login.test) Linux boots and logs in once.
The first test checks arithmetic and the second lists the root directory. Each
starts at the same shell prompt.

```sh
./build-armv8a/athrill3 --test athrill/examples/test-files/login.test --jobs 2 --record build-armv8a/record.txt --junit build-armv8a/result.xml
```

Write the common steps before the first `test`. Each `test "name"` starts a
new group of steps. Give each group at least one step and a unique, nonempty
name of printable text on one line. The first group can start right after the
machines. The shared limit, open `never` watches and console search positions
carry over. The first steps of each group run at the same time boundary as
the last common step.

On macOS and Linux, Athrill pauses the machines at that boundary and forks a
process for each test. `--jobs n` limits concurrent copies to a positive
number. By default Athrill divides the number of hardware threads by the
number of machines and uses at least one job.

```sh
./build-armv8a/athrill3 --test athrill/examples/test-files/login.test --only "adds"
```

`--only` runs the common steps and one named test in one continuous run.
It works on Windows and with setups that cannot be copied. A file without
named tests still runs as a single test.

Nothing is stored on disk. The common start exists only while this `athrill3`
runs. You cannot continue from it later, on another computer or after
`athrill3` has ended.

What a copy gets from the common start:

| Part | In each copy |
| --- | --- |
| Memory, registers, devices, buses | The same state, private from then on. |
| Machine threads | New ones. All machines wait at the boundary when the process is copied, so none is in the middle of a step. The bus has done its work of that boundary, and it is not done twice. |
| Code made by the JIT | Stays in private memory at the same address and is used further. |
| Standard output and error | Written out before copying. The output of a copy goes to a file without a name, and Athrill prints it under the test's name when all tests have ended. |
| Files open for reading | Opened again, with a position of their own. |
| Files open for writing, such as an SD card image, a disk, a trace or a console log | A private copy without a name. The original keeps the contents it had at the common start. What a test writes disappears when the test ends. |
| Files opened during a test | Opened by their name as usual. Two tests that write the same path can disturb each other. |

APFS, btrfs and XFS share the blocks of a copied file, so even a large disk image
takes no time and no space. On other file systems such as ext4, each test needs the
time and the space for the data in the image. Use `--jobs` to limit how many copies
exist at a time. If `athrill3` is killed with SIGKILL in the instant in which a private
copy is made, a file `athrill-XXXXXX` can stay beside the original.

Copying requires the built-in conductor and excludes `--time` and `--physics`.
A device plugin must export `athrill_device_plugin_copy_v1` with value 1.
At the boundary Athrill refuses extra threads, writable shared mappings,
and open sockets, pipes, terminals and other special files. So a serial line
or a console over TCP, a network of the host and a connected simulator are refused.
Standard streams, descriptors inherited at startup and `/dev/null`, `/dev/zero` and
`/dev/urandom` are exempt. A refusal gives the reason and exit status 2.

Athrill prints each copy's messages and results in file order. Steps and
virtual time include the common start. A failed or crashed test leaves the
others running. The record has a `== name` line before each test's record,
which matches `--only`. JUnit has one case per test. If the common start
fails, Athrill prints one failure and reports that reason for every case.
Ctrl+C or SIGTERM stops the copies and returns status 1.

## Lines in a test file

Write one line per step. Blank lines and lines beginning with `#` after optional
whitespace are ignored. The test passes when the last step finishes.

| Line | Meaning |
| --- | --- |
| `options <words>` | Optional shared arguments that go before the first `--machine`. Use once, before any machine. |
| `machine <name> <words>` | Give a machine a unique name and the arguments that follow `--machine`. Declare at least one, all before the steps. |
| `test "name"` | Start a named test. The steps before the first one are the common start. |
| `limit <time>` | Set the default timeout for each following wait. It starts at 10 seconds. |
| `wait "text" [within <time>]` | Continue at the first match. Use `within` to override the limit for this wait. |
| `send "text"` | Type exactly these bytes. Include `\n` for Enter. |
| `pause <time>` | Let the machines run for this duration before continuing. |
| `save "directory"` | Save a snapshot at this boundary. A refusal fails the step. |
| `never "text"` | Start watching for this text until the test ends. Continue immediately and fail if it appears. |
| `never "text" for <time>` | Watch for this text for the given duration. Continue after that time if it stayed absent. |

In `options` and `machine`, separate words with spaces or tabs. Double quotes keep
spaces in one word. `${NAME}` inserts an environment variable and requires it to be set.
Athrill changes to the test file's directory before loading the machines. Relative paths
in machine arguments and device files start there.

Text is a nonempty literal byte sequence. UTF-8 works directly. Use `\n` for a newline,
`\r` for carriage return, `\t` for a tab, `\\` for a backslash, `\"` for a quote and
`\xNN` for a byte in hexadecimal. Athrill ignores carriage returns in output when matching.

## Time

Use a whole number followed by `us`, `ms` or `s`. All limits and durations use virtual
time. Even with one machine, Athrill checks the steps at shared time boundaries, every
1 ms by default. Set the interval in microseconds with `options --max-delay-usec`.

At each boundary Athrill reads the output so far and advances as many steps as it can.
A `send` makes input available at the first clock after that boundary. If the input
queue fills, the remaining bytes follow at later boundaries.

A wait gets its own limit starting when it becomes active. Athrill checks for a match
before declaring a timeout. Wait limits, pauses and timed watches round up to a boundary.
With the default interval, a 1500 µs pause takes 2 ms.

## Snapshots

A `save` step takes effect after the steps of that boundary. Give it a new directory.
Relative snapshot paths start in the test file's directory. For example, put
`save "ready"` after the common steps and start a second file with
`options --restore ready` and the same machines. Its steps start at the saved
time. Each console keeps its output after the last match and its unfinished
line. The default wait limit carries over. Write any new `never` watches in
the second file.

Use `options --save 1500us:ready` for a timed save. With the default window
this saves at 2 ms. A refused or missed timed save gives exit status 1.
With `--restore`, use `--noise-seed 7` for all noise or `--noise-seed name=7`
for a named part. Snapshots require the built-in conductor and a positive
window. See [snapshots](snapshot.md) for the contents and sharing precautions.

## Two machines

Prefix each `wait`, `send` and `never` with the machine name and a colon. Each console
has its own search position. `limit`, `pause` and `save` apply to the whole test.

In `examples/test-files/two.test`, the STM32 host runs the USART3 echo firmware.
Linux runs on the Armv8-A module selected by `--cpu`. The STM32 reply can arrive while
the test waits for Linux. The last step still finds it.

```text
machine stm32 -c1 -m ../../../athrill-target-stm32/test/console/memory.txt -d stm32.txt ../../../athrill-target-stm32/test/console/console.elf
machine linux --cpu "${ARMV8A_CPU}" -c1 -m ../../../athrill-target-armv8a/test/linux/memory.txt -d linux.txt ../../../athrill-target-armv8a/test/linux/build/linux.elf
stm32: wait "READY"
stm32: send "AB"
linux: wait "athrill# "
linux: send "echo $((40 + 2))\n"
linux: wait "\n42\n"
stm32: wait "<A><B>"
```

Build both targets from the same core, with `ATHRILL_BUILD_CPU_MODULE=ON` for Armv8-A.
The example uses the STM32 target's `test/console/console.elf` and the Armv8-A target's
`test/linux/build/linux.elf` and `board.dtb`. The module path is relative to the example.
See [running several machines](multi-instance.md) for build details.

```sh
ARMV8A_CPU=../../../build-armv8a/athrill-cpu-armv8a.so ./build-stm32/athrill3 --test athrill/examples/test-files/two.test --record build-stm32/two.txt --junit build-stm32/two.xml
```

```text
PASS two.test: 6 steps, 0.361 s of virtual time
```

## Result, record and JUnit

Exit status **0** means the test passed. **1** means a step failed, a machine stopped
with an error or the run was interrupted. The failure includes the test line, reason,
virtual time and the last 20 lines of each console, starting with the affected machine.
**2** means an error in the file, arguments or machine setup.

Both output paths are relative to the directory where you started Athrill.
`--record` writes console output, input and completed steps in virtual time order.
The timestamps are seconds to microsecond precision. `|` marks output or a step and
`<` marks input. A complete line takes the time of its last character. A prompt
without a newline is written when input goes to that machine or the test ends.
The last two lines of `build-armv8a/login.txt` show both waits completing at the same boundary.

```text
[    0.384000] test  | 9: wait "\n42\n"
[    0.384000] test  | 10: wait "~ # "
```

`--junit` writes each test case with its virtual time in seconds. On failure
the `failure` element includes the reason and the console tails.
The successful `build-armv8a/login.xml` contains

```xml
<?xml version="1.0" encoding="UTF-8"?>
<testsuite name="athrill3" tests="1" failures="0" time="0.384">
  <testcase name="login.test" time="0.384">
  </testcase>
</testsuite>
```

In GitHub Actions, add these steps after the build. The first step uses the exit
status directly. The second saves the files even when a step fails.
See [GitHub's upload action](https://github.com/actions/upload-artifact#usage).

```yaml
- name: Check Linux login
  run: ./build-armv8a/athrill3 --test athrill-target-armv8a/test/linux/login.test --record build-armv8a/login.txt --junit build-armv8a/login.xml
- name: Save login results
  if: always()
  uses: actions/upload-artifact@v7
  with:
    name: login
    path: |
      build-armv8a/login.txt
      build-armv8a/login.xml
```

## What Athrill refuses

- Use `--test` with optional `--record` and `--junit`. Named tests also accept `--jobs` and `--only`. Put machine and shared
  options in the file. Use separate files for the test and the two reports.
- `--max-delay-usec 0` removes the shared boundaries that the test needs.
  `--console` and `--console-port` allow input from the host at unpredictable times.
- A CPU running its cores in separate threads can change the order of events between
  runs. The multi-instance build excludes parallel cores.
- The target must support multiple machines and console output. For `send` it must
  also support console input. Configure the console before running the test.

## When a text is missing

- **The echo matched first.** If the command contains the expected text, a wait can
  finish on the echo. Check the record and use a result that only the program prints.
- **The text came too early.** Each wait starts just after the previous match on that
  console. If you waited for the next prompt first, the reply before it is already
  past the search position. Wait for the reply before the prompt.
- **The program was still starting.** Input can arrive before the program reads the
  console. Wait for a prompt or a ready message before sending, and check whether
  the program needs `\n` to finish the line.
- **Something invisible is in between.** Shells such as bash write control characters
  around the prompt, for example `\x1B[?2004l` at the start of the line before an answer.
  Then `wait "\n42\n"` finds nothing and `wait "42\n"` does. The record shows them.
