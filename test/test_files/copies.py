"""Run with athrill3 and a passing test file containing at least two named tests."""

import os
from pathlib import Path
import re
import signal
import subprocess
import sys
import tempfile
import time
import xml.etree.ElementTree as ET


def processes(pid, group=False):
    if sys.platform == "darwin":
        import ctypes

        lib = ctypes.CDLL("/usr/lib/libproc.dylib")
        pids = (ctypes.c_int * 128)()
        if group:
            size = lib.proc_listpids(2, pid, pids, ctypes.sizeof(pids))  # PROC_PGRP_ONLY
            return [child for child in pids[:size // ctypes.sizeof(ctypes.c_int)] if child]
        count = lib.proc_listchildpids(pid, pids, ctypes.sizeof(pids))
        return pids[:count]
    lines = subprocess.check_output(["ps", "-ax", "-o", "pid=,ppid=,pgid=,stat="], text=True)
    return [int(child) for child, parent, pgid, state in (line.split() for line in lines.splitlines())
            if int(pgid if group else parent) == pid and not state.startswith("Z")]


def wait_for(find, description):
    until = time.monotonic() + 15
    while time.monotonic() < until:
        result = find()
        if result:
            return result
        time.sleep(0.01)
    raise AssertionError(description)


def children(parent, count):
    def find():
        pids = processes(parent.pid)
        if parent.poll() is not None:
            raise AssertionError(parent.stderr.read())
        return pids if len(pids) == count else None

    return wait_for(find, "waiting for copies")


def check_gone(group):
    wait_for(lambda: not processes(group, group=True), "copy still running")


def files(folder):
    return {path.relative_to(folder) for path in folder.rglob("*")}


def main():
    exe, case = (Path(arg).resolve() for arg in sys.argv[1:])
    text = case.read_bytes()
    with tempfile.TemporaryDirectory(dir=case.parent.parent) as directory:
        work = Path(directory).resolve()
        env = dict(os.environ, TMPDIR=str(work))
        record = work / "record"
        junit = work / "junit"
        variant = work / "variant.test"
        for path in (record, junit, variant):
            path.touch()
        before = files(work), files(case.parent)

        def start(path, *args):
            return subprocess.Popen([exe, "--test", path, "--record", record, "--junit", junit, *args],
                                    stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env,
                                    start_new_session=True)

        def finish(parent, status):
            try:
                stdout, stderr = parent.communicate(timeout=45)
                assert parent.returncode == status, (parent.returncode, stdout, stderr)
                check_gone(parent.pid)
                after = files(work), files(case.parent)
                assert after == before, [a ^ b for a, b in zip(after, before)]
                return stdout
            finally:
                if parent.poll() is None:
                    parent.kill()
                    parent.wait()

        def run(*args, path=case):
            finish(start(path, *args), 0)
            return record.read_bytes()

        reference = run("--jobs", "1")
        parts = re.split(rb"(?m)^== (.*)\n", reference)
        names = [name.decode() for name in parts[1::2]]
        records = parts[2::2]
        assert len(names) >= 2 and not parts[0]
        suite = ET.parse(junit).getroot()
        assert [node.get("name") for node in suite.findall("testcase")] == [
            case.name + ": " + name for name in names]
        for name, expected in zip(names, records):
            assert run("--only", name) == expected, name
        print("PASS each record equals --only", flush=True)
        assert run("--jobs", "8") == reference
        for _ in range(10):
            assert run() == reference
        print("PASS --jobs 1 and 8 and ten runs", flush=True)

        # Run the modified file in a temporary directory with the same relative inputs.
        for path in list(case.parent.iterdir()):
            if path != work and not (work / path.name).exists():
                (work / path.name).symlink_to(path, target_is_directory=path.is_dir())
        before = files(work), files(case.parent)
        variant.write_bytes(text + b'\ntest "missing"\nwait "absent" within 0ms\n')
        stdout = finish(start(variant, "--jobs", "8"), 1)
        assert b"FAIL variant.test: 1 of " in stdout and record.read_bytes().startswith(reference)
        assert ET.parse(junit).getroot().get("failures") == "1"
        print("PASS failed test", flush=True)

        long_test = b'\ntest "long"\npause 3600s\n'
        first = re.search(rb"(?m)^[ \t]*test[ \t]+", text).start()
        common = text[:first]
        variant.write_bytes(common + long_test + text[first:])
        after_signal = b"".join(b"== " + name.encode() + b"\n" + run("--only", name, path=variant)
                                for name in names)
        for sig in (signal.SIGSEGV, signal.SIGKILL):
            parent = start(variant, "--jobs", "1")
            try:
                os.kill(children(parent, 1)[0], sig)
                stdout = finish(parent, 1)
                assert b"ended by signal %d" % sig in stdout
                assert record.read_bytes() == b"== long\n" + after_signal
            finally:
                if parent.poll() is None:
                    parent.kill()
                    parent.wait()
            print("PASS child", sig.name, flush=True)

        variant.write_bytes(common + long_test + b'test "longer"\npause 3600s\n')
        for sig in (signal.SIGINT, signal.SIGTERM, signal.SIGKILL):
            parent = start(variant, "--jobs", "2")
            try:
                children(parent, 2)
                parent.send_signal(sig)
                finish(parent, -sig if sig == signal.SIGKILL else 1)
            finally:
                if parent.poll() is None:
                    parent.kill()
                    parent.wait()
            print("PASS parent", sig.name, flush=True)
        print("PASS no processes or files left")


if __name__ == "__main__":
    main()
