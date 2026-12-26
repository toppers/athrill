#!/usr/bin/env python3
"""athrill3 --machine with STM32 (32-bit) and Armv8-A (64-bit) machines.

  python3 test/machines/run.py --host <athrill3> --stm32 <athrill-cpu-stm32.so> --armv8a <athrill-cpu-armv8a.so>
      --time-check <athrill_time_check.so> [--stm32-dir ../athrill-target-stm32] [--armv8a-dir ../athrill-target-armv8a] [--device-dir ../athrill-device]

The host may be the athrill3 of either target. The directories are the targets' checkouts, whose small test programs it runs.
"""
import argparse
import concurrent.futures
import pathlib
import re
import signal
import subprocess
import sys
import tempfile
import time

CORE = pathlib.Path(__file__).resolve().parents[2]
SECOND = 100_000_000  # clocks of the Armv8-A programs
failures = []


def check(name, passed, detail=""):
    print(("PASS " if passed else "FAIL ") + name + ("" if passed else f": {detail}"))
    if not passed:
        failures.append(name)


class Bench:
    def __init__(self, arguments, directory):
        self.host = str(arguments.host.resolve())
        self.stm32 = str(arguments.stm32.resolve())
        self.armv8a = str(arguments.armv8a.resolve())
        self.hello = arguments.stm32_dir.resolve() / "test" / "hello"
        self.programs = arguments.armv8a_dir.resolve() / "test"
        self.directory = directory
        self.stm32_config = directory / "stm32.txt"
        dtb = arguments.device_dir.resolve() / "boards" / "pixhawk4" / "pixhawk4.dtb"
        self.stm32_config.write_text((self.hello / "device_config.txt").read_text()
                                     + f"DEVICE_CONFIG_DEVICE_TREE {dtb}\n")
        self.number = 0

    def files(self):
        self.number += 1
        return self.directory / f"console-{self.number}", self.directory / f"log-{self.number}"

    @staticmethod
    def changed(config, settings, log):
        """The configuration file with other values"""
        if not settings:
            return config
        lines = [line for line in config.read_text().splitlines() if line.split()[:1] and line.split()[0] not in settings]
        path = log.with_suffix(".txt")
        path.write_text("\n".join(lines + [f"{key} {value}" for key, value in settings.items()]) + "\n")
        return path

    def m_stm32(self, clocks=100_000, elf=None, settings=None):
        console, log = self.files()
        config = self.changed(self.stm32_config, settings, log)
        return console, ["--machine", "--cpu", self.stm32, "-c1", "-m", str(self.hello / "memory.txt"),
                         "-d", str(config), *(["-t", str(clocks)] if clocks else []),
                         "--console-log", str(console), "--log", str(log), str(elf or self.hello / "hello.elf")]

    def m_armv8a(self, program="hello", cores=1, clocks=SECOND, elf=None, settings=None):
        console, log = self.files()
        source = self.programs / program
        config = self.directory / f"{program}.txt"
        if (source / "device.txt").exists():  # it names the board without a directory
            board = source / "board.dtb"
            board = board if board.exists() else self.programs / "interrupt" / "board.dtb"
            config.write_text((source / "device.txt").read_text().replace("board.dtb", str(board)))
        else:
            config.write_text("")
        config = self.changed(config, settings, log)
        return console, ["--machine", "--cpu", self.armv8a, f"-c{cores}", "-m", str(source / "memory.txt"),
                         "-d", str(config), *(["-t", str(clocks)] if clocks else []),
                         "--console-log", str(console), "--log", str(log), str(elf or source / f"{program}.elf")]

    def run(self, *machines, delay=None):
        """Exit status, stderr and what each machine wrote"""
        words = ["--max-delay-usec", str(delay)] if delay is not None else []
        words += [word for _, group in machines for word in group]
        result = subprocess.run([self.host, *words], cwd=self.directory, stdout=subprocess.DEVNULL,
                                stderr=subprocess.PIPE, text=True, errors="replace", timeout=60)
        return result.returncode, result.stderr, [console.read_bytes() if console.exists() else b""
                                                  for console, _ in machines]

    def refused(self, name, words, message):
        result = subprocess.run([self.host, *words], cwd=self.directory, stdout=subprocess.PIPE,
                                stderr=subprocess.PIPE, text=True, errors="replace", timeout=60)
        check(name, result.returncode == 1 and message in result.stderr,
              f"status {result.returncode}, {result.stderr[-300:]!r}")


UNDEFINED = {32: b"\x00\xde" * 2, 64: bytes(4)}
# Armv8-A, on a board with a GIC: sets the virtual timer and sleeps until it is there, again and again
SLEEPER = b"".join(word.to_bytes(4, "little") for word in (
    0xd2a10001,  # mov x1, #0x08000000       the distributor
    0xd2a10022,  # mov x2, #0x08010000       the CPU interface
    0x52800060,  # mov w0, #3
    0xb9000020,  # str w0, [x1]              GICD_CTLR
    0xb9000040,  # str w0, [x2]              GICC_CTLR
    0x52801fe0,  # mov w0, #0xff
    0xb9000440,  # str w0, [x2, #4]          GICC_PMR
    0x52a10000,  # mov w0, #0x08000000       interrupt 27
    0xb9010020,  # str w0, [x1, #0x100]      GICD_ISENABLER0
    0xd2800020,  # mov x0, #1
    0xd51be320,  # msr cntv_ctl_el0, x0
    0xd2827100,  # again: mov x0, #5000      about 93 usec
    0xd51be300,  # msr cntv_tval_el0, x0
    0xd503207f,  # wfi
    0x17fffffd,  # b again
))


def with_entry(elf, address_size, code, work):
    """The program with other instructions at its entry"""
    data = bytearray(elf.read_bytes())
    wide = address_size == 64
    entry = int.from_bytes(data[24:32] if wide else data[24:28], "little") & ~1
    offset = int.from_bytes(data[32:40] if wide else data[28:32], "little")
    size, count = (int.from_bytes(data[p:p + 2], "little") for p in ((54, 56) if wide else (42, 44)))
    for i in range(count):
        header = data[offset + i * size:offset + (i + 1) * size]
        fields = (header[8:16], header[16:24], header[32:40]) if wide else (header[4:8], header[8:12], header[16:20])
        place, address, length = (int.from_bytes(field, "little") for field in fields)
        if address <= entry < address + length:
            data[place + entry - address:place + entry - address + len(code)] = code
    path = work / f"entry-{address_size}-{len(code)}.elf"
    path.write_bytes(data)
    return path


def test_mix(bench):
    """Four machines, 32 and 64 bits in turn: each does what it does alone."""
    machines = (bench.m_stm32, lambda: bench.m_armv8a("insn"), bench.m_stm32, lambda: bench.m_armv8a("smp", 4))
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        alone = [result[2][0] for result in pool.map(bench.run, [machine() for machine in machines])]
    status, errors, consoles = bench.run(*(machine() for machine in machines))
    check("four machines end well", status == 0, errors[-500:])
    check("the consoles are those of separate runs", consoles == alone and all(alone))
    check("STM32 greets", b"Hello, Athrill STM32!" in consoles[0])
    check("each machine tells its width", errors.count("32-bit addresses") == 2 and errors.count("64-bit addresses") == 2)


def test_shared_time(bench):
    """With the clocks kept together each machine does what it does alone, and one that ends holds up nobody."""
    machines = (bench.m_stm32, lambda: bench.m_armv8a("insn"), lambda: bench.m_armv8a("smp", 4))
    alone = [bench.run(machine())[2][0] for machine in machines]
    for delay in (None, 100, 0):
        status, errors, consoles = bench.run(*(machine() for machine in machines), delay=delay)
        check(f"--max-delay-usec {delay}: as in separate runs", status == 0 and consoles == alone and all(alone),
              f"status {status}, {errors[-300:]!r}")


def test_boundaries(bench, module):
    """No machine runs past the time it was allowed: not with other frequencies, batches, the JIT or skipped clocks."""
    seconds = 0.01
    sleeper = with_entry(bench.programs / "interrupt" / "interrupt.elf", 64, SLEEPER, bench.directory)
    skip = {"DEBUG_FUNC_ENABLE_SKIP_CLOCK": 1}
    jit = {"DEVICE_CONFIG_ARMV8A_JIT": 1, "DEVICE_CONFIG_ARMV8A_JIT_THRESHOLD": 0}
    kinds = (("one by one", {"DEBUG_FUNC_ENABLE_SKIP_CLOCK": 0}, {}), ("skipped clocks", skip, skip), ("JIT", jit, jit),
             ("JIT and skipped clocks", {**jit, **skip}, {**jit, **skip}))
    for name, stm32, armv8a in kinds:
        stm32 = {key.replace("ARMV8A", "STM32"): value for key, value in stm32.items()}
        for delay in (1000, 7):
            machines, clocks = [], []
            for frequency, make, settings in ((216, bench.m_stm32, stm32), (480, bench.m_stm32, stm32),
                                              (100, lambda **words: bench.m_armv8a("interrupt", elf=sleeper, **words), armv8a),
                                              (333, lambda **words: bench.m_armv8a("insn", **words), armv8a)):
                clocks.append(int(seconds * frequency * 1_000_000))
                machines.append(make(clocks=clocks[-1], settings={**settings, "DEVICE_CPU_FREQ": frequency}))
            words = ["--time", str(module), "--max-delay-usec", str(delay)]
            words += [word for _, group in machines for word in group]
            result = subprocess.run([bench.host, *words], cwd=bench.directory, stdout=subprocess.DEVNULL,
                                    stderr=subprocess.PIPE, text=True, errors="replace", timeout=60)
            found = [tuple(map(int, line)) for line in
                     re.findall(r"^TIMECHECK \d+ asks (\d+) late (\d+) lead (\d+)$", result.stderr, re.M)]
            windows = -(-int(seconds * 1_000_000) // delay)
            passed = result.returncode == 0 and len(found) == len(machines) and all(
                asks == windows and late == 0 and lead <= delay * 1000 for asks, late, lead in found)
            check(f"{name}, {delay} usec: no machine passes the shared time", passed,
                  f"status {result.returncode}, wanted {windows} asks, found (asks, late, lead) {found} {result.stderr[-200:]}")


def test_own_cpu(bench):
    """A machine without --cpu has the CPU of athrill3 itself, and runs next to the other one."""
    both = (bench.m_stm32, lambda: bench.m_armv8a("insn"))
    alone = [bench.run(machine())[2][0] for machine in both]
    passed = []
    for own in (0, 1):
        machines = [machine() for machine in both]
        console, words = machines[own]
        machines[own] = console, [words[0], *words[3:]]
        status, _, consoles = bench.run(*machines)
        passed.append(status == 0 and consoles == alone)
    check("one of the two CPUs is athrill3's own", all(alone) and passed.count(True) == 1, f"{passed}")


def test_survivors(bench):
    """A machine that ends, of either kind and in either place, leaves the others running."""
    stm32 = bench.run(bench.m_stm32())[2][0]
    armv8a = bench.run(bench.m_armv8a("insn"))[2][0]
    for name, machines, expected in (
            ("STM32 first", (bench.m_stm32(1000), bench.m_armv8a("insn")), (None, armv8a)),
            ("Armv8-A first", (bench.m_armv8a("insn", clocks=1000), bench.m_stm32(), bench.m_armv8a("insn")),
             (None, stm32, armv8a))):
        status, errors, consoles = bench.run(*machines)
        same = all(want is None or want == got for want, got in zip(expected, consoles))
        check(f"{name}: the others run on", status == 0 and same, errors[-300:])
    # An Armv8-A core without a handler ends its machine; a Cortex-M locks up, and its machine goes on.
    for name, broken, others, expected, ends in (
            ("STM32 fails", bench.m_stm32(elf=with_entry(bench.hello / "hello.elf", 32, UNDEFINED[32], bench.directory)),
             bench.m_armv8a("insn"), armv8a, 0),
            ("Armv8-A fails",
             bench.m_armv8a(elf=with_entry(bench.programs / "hello" / "hello.elf", 64, UNDEFINED[64],
                                             bench.directory)),
             bench.m_stm32(), stm32, 1)):
        status, errors, consoles = bench.run(broken, others)
        check(f"{name}: the other runs on, and the status tells", status == ends and consoles[1] == expected and not consoles[0],
              f"status {status}, {errors[-300:]!r}")


def test_interrupt(bench, words=(), name="Ctrl+C ends all"):
    """Ctrl+C ends machines without an end clock."""
    machines = (bench.m_stm32(None), bench.m_armv8a(clocks=None))
    process = subprocess.Popen([bench.host, *words, *(word for _, group in machines for word in group)], cwd=bench.directory,
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    limit = time.monotonic() + 20
    while time.monotonic() < limit and not all(c.exists() and c.stat().st_size for c, _ in machines):
        time.sleep(0.05)
    process.send_signal(signal.SIGINT)
    try:
        status = process.wait(20)
    except subprocess.TimeoutExpired:
        process.kill()
        status = "none: it went on"
    check(name, status == 0, f"status {status}")


def test_refusals(bench):
    _, stm32 = bench.m_stm32()
    _, armv8a = bench.m_armv8a()
    other = bench.directory / "other.so"
    other.write_text("not a library")
    bench.refused("--cpu without a module", ["--machine", "--cpu"], "--cpu needs one module")
    bench.refused("no such module", ["--machine", "--cpu", "none.so", *stm32[3:]], "none.so")
    bench.refused("not a module", ["--machine", "--cpu", str(other), *stm32[3:]], "other.so")
    bench.refused("words before --machine", ["-c1", *stm32], "options must follow --machine")
    for value in ("", "1ms", "-1", "1000001"):
        bench.refused(f"--max-delay-usec '{value}'", ["--max-delay-usec", value, *stm32], "--max-delay-usec")
    zero = {"DEVICE_CPU_FREQ": 0}
    bench.refused("a CPU of 0 MHz", bench.m_stm32(settings=zero)[1], "DEVICE_CPU_FREQ")
    bench.refused("a CPU of 0 MHz in the other machine", [*stm32, *bench.m_armv8a(settings=zero)[1]], "DEVICE_CPU_FREQ")
    bench.refused("no such time module", ["--time", "none.so", *stm32], "none.so")
    bench.refused("no such program", [*stm32, *armv8a[:-1], "none.elf"], "machine group 1")
    bench.refused("--console tcp", [*stm32, *armv8a[:-1], "--console", "tcp", armv8a[-1]],
                  "--console tcp requires --console-port")
    bench.refused("two keyboards", [*stm32[:-1], "--console", "stdio", stm32[-1],
                                    *armv8a[:-1], "--console", "stdio", armv8a[-1]], "only one machine")
    bench.refused("the debugger", [*stm32, *armv8a[:-1], "-i", armv8a[-1]], "machine group 1")


def main():
    parser = argparse.ArgumentParser()
    for name in ("host", "stm32", "armv8a"):
        parser.add_argument(f"--{name}", type=pathlib.Path, required=True)
    parser.add_argument("--time-check", type=pathlib.Path, required=True)
    parser.add_argument("--stm32-dir", type=pathlib.Path, default=CORE.parent / "athrill-target-stm32")
    parser.add_argument("--armv8a-dir", type=pathlib.Path, default=CORE.parent / "athrill-target-armv8a")
    parser.add_argument("--device-dir", type=pathlib.Path, default=CORE.parent / "athrill-device")
    arguments = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        bench = Bench(arguments, pathlib.Path(directory))
        for test in (test_mix, test_shared_time, test_own_cpu, test_survivors, test_interrupt, test_refusals):
            test(bench)
        test_boundaries(bench, arguments.time_check.resolve())
        test_interrupt(bench, ("--max-delay-usec", "0"), "Ctrl+C ends all, each running freely")
    print(f"{len(failures)} failures")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
