#!/usr/bin/env python3
"""Check that an invalid line in the configuration files stops athrill3 (toppers/athrill#102).

A device configuration file (-d) or memory map (-m) line that does not parse
must end start-up with a non-zero status before the program runs; it used to
print an error and run on with the lines read so far. The valid files
themselves must load and run until the cycle limit, also with empty lines
between theirs, and a wrong line after an empty one must be found. Works for any Athrill
target.

usage: invalid_config_test.py --athrill ATHRILL3 --memory MEMORY.TXT --devcfg DEVICE_CONFIG.TXT --elf PROGRAM.ELF
"""
import argparse
import os
import subprocess
import sys
import tempfile

DEVCFG_PARAM_MAXNUM = 128     # CPUEMU_DEVCFG_PARAM_MAXNUM in src/main/cpuemu.cpp


def run(args, memory, devcfg):
    result = subprocess.run([args.athrill, "-c1", "-m", memory, "-d", devcfg, "-t1000", args.elf],
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            stdin=subprocess.DEVNULL, timeout=60)
    return result.returncode, result.stdout.decode(errors="replace")


def write(directory, name, text):
    path = os.path.join(directory, name)
    with open(path, "w", encoding="utf-8") as file:
        file.write(text)
    return path


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--athrill", required=True)
    parser.add_argument("--memory", required=True)
    parser.add_argument("--devcfg", required=True)
    parser.add_argument("--elf", required=True)
    args = parser.parse_args()
    with open(args.memory, encoding="utf-8") as file:
        memory = file.read().rstrip("\n") + "\n"
    with open(args.devcfg, encoding="utf-8") as file:
        devcfg = file.read().rstrip("\n") + "\n"
    failures = 0

    def expect(name, status, output, valid):
        nonlocal failures
        # the program ran when its cycle limit (-t1000) ended the run; athrill3 exits 1 then
        ran = "EXIT for timeout" in output
        ok = ran if valid else (status != 0 and not ran and "ERROR" in output)
        print(f"[{'PASS' if ok else 'FAIL'}] {name}: status {status}")
        if not ok:
            failures += 1
            print("\n".join(output.splitlines()[-5:]))

    with tempfile.TemporaryDirectory() as directory:
        good_memory = write(directory, "memory.txt", memory)
        good_devcfg = write(directory, "device_config.txt", devcfg)
        status, output = run(args, good_memory, good_devcfg)
        expect("valid files", status, output, True)

        empty = write(directory, "empty_lines.txt", "\n" + devcfg.replace("\n", "\n \t\r\n\n"))
        empty_memory = write(directory, "empty_memory.txt", "\n" + memory.replace("\n", "\n\n"))
        expect("empty lines", *run(args, empty_memory, empty), True)
        bad = write(directory, "bad_after_empty.txt", devcfg + "\nDEVICE_CONFIG_TEST_KEY_ONLY\n")
        expect("device config: a wrong line after an empty one", *run(args, good_memory, bad), False)
        bad = write(directory, "bad_memory_after_empty.txt", memory + "\nRAM, 0x60000000\n")
        expect("memory map: a wrong line after an empty one", *run(args, bad, good_devcfg), False)

        # three tokens (':' is a delimiter), before the valid lines so they are never read
        bad = write(directory, "bad_tokens.txt", "DEVICE_CONFIG_TEST_LINK tcp:5760\n" + devcfg)
        expect("device config: a line of three tokens", *run(args, good_memory, bad), False)
        bad = write(directory, "bad_key_only.txt", devcfg + "DEVICE_CONFIG_TEST_KEY_ONLY\n")
        expect("device config: a key without a value", *run(args, good_memory, bad), False)
        filler = "".join(f"DEVICE_CONFIG_TEST_FILLER_{i} 1\n" for i in range(DEVCFG_PARAM_MAXNUM))
        bad = write(directory, "too_many.txt", devcfg + filler)
        expect("device config: too many parameters", *run(args, good_memory, bad), False)
        bad = write(directory, "bad_memory.txt", memory + "RAM, 0x60000000\n")
        expect("memory map: a line of two tokens", *run(args, bad, good_devcfg), False)

    print("PASS" if failures == 0 else f"FAIL: {failures}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
