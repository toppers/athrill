# SPDX-License-Identifier: MIT
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

cpu, world, no_state = map(str, map(Path, sys.argv[1:]))
machines = ["--machine", "first", "--machine", "second"]
modules = ["--device-bus", world, "--bus-config", "config", "--physics", world]


def run(*args, status=0, **env):
    result = subprocess.run([cpu, *args], capture_output=True, env={**os.environ, **env}, timeout=10)
    assert result.returncode == status, (args, result.returncode, result.stdout, result.stderr)
    log = result.stderr.decode()
    directories = [Path(line.removeprefix("changes directory ")) for line in log.splitlines()
                   if line.startswith("changes directory ")]
    assert len(set(directories)) == len(directories)
    assert all(not directory.exists() for directory in directories), directories
    return log


def files(path):
    return {p.relative_to(path): p.read_bytes() for p in Path(path).rglob("*") if p.is_file()}


def manifest(path):
    return json.loads((Path(path) / "snapshot.json").read_text())


def restore(path, *args, status=0, **env):
    return run("--restore", path, *args, *modules, *machines, status=status, RESTORE="1", **env)


def blocks(size, *runs):
    return (b"ATHBLK01" + struct.pack("<Q", size)
            + b"".join(struct.pack("<QQ", start, len(data)) + data for start, data in runs)
            + struct.pack("<QQ", size, 0))


def part(parts, kind):
    return next(p for p in parts if p["kind"] == kind)


def formats():
    data = manifest("a")
    assert data["time_ns"] == 2000000 and data["window_ns"] == 1000000
    assert data["test"] is None
    for i, machine in enumerate(data["machines"]):
        assert machine["settings"] == {"speed": "1"}
        assert machine["inputs"][0]["sha256"] == hashlib.sha256([b"first", b"second"][i]).hexdigest()
        for part in machine["parts"] + data["parts"]:
            if part["kind"] == "noise":
                assert part["values"] == {"seed": 7, "drift": 0.125}
                continue
            if part["kind"] == "disk":
                image = Path("disk").read_bytes()
                assert part == {"kind": "disk", "name": "image", "type": "image", "version": 1,
                                "size": len(image), "sha256": hashlib.sha256(image).hexdigest()}
                continue
            value = (Path("a") / part["file"]).read_bytes()
            assert part["sha256"] == hashlib.sha256(value).hexdigest()
            assert len(value) == part["size"]
    assert Path("a/0/cpu.bin").read_bytes() == struct.pack("<QIHibfd3s", 2000000, 2, 0x1234, -2,
                                                            1, 1.5, -2.0, b"\0\1\xff") + b"\1\2" + bytes(4)
    assert Path("a/1/cpu.bin").read_bytes()[-6:] == b"\2\3" + bytes(4)
    assert Path("a/0/1000.mem").read_bytes() == blocks(8193, (0, b"\3" + bytes(4095)
                                                                 + b"\2" + bytes(4095) + b"\3"))
    assert not list(Path("a").rglob("disk*"))
    assert Path("a/bus.bin").read_bytes() == struct.pack("<QI", 3000000, 0)
    assert Path("b/bus.bin").read_bytes() == struct.pack("<QI", 0, 1)
    assert Path("a/world.bin").read_bytes() == struct.pack("<QQ", 3000000, 13)


def errors():
    shutil.copytree("a", "bad")
    for path, original in files("a").items():
        if path.name == "snapshot.json" or len(original) > 128:
            continue
        file = Path("bad", path)
        value = original
        for i in range(len(value)):
            file.write_bytes(value[:i] + bytes([value[i] ^ 1]) + value[i+1:])
            assert "SHA-256" in restore("bad", status=1, NO_CREATE="1")
        file.write_bytes(value[:-1])
        assert "size" in restore("bad", status=1, NO_CREATE="1")
        file.write_bytes(value)

    def reject(message, change):
        data = manifest("a")
        change(data["machines"][0]["parts"])
        Path("bad/snapshot.json").write_text(json.dumps(data))
        assert message in restore("bad", status=1), message

    reject("missing part", lambda parts: parts.pop(0))
    reject("wrong version", lambda parts: parts[0].update(version=2))
    reject("wrong type", lambda parts: parts[0].update(type="other"))
    reject("base", lambda parts: parts[0].update(base={}))
    reject("invalid file name", lambda parts: parts[0].update(file="0/../0/cpu.bin"))
    reject("unknown member", lambda parts: part(parts, "disk").update(file="disk"))
    reject("invalid disk part", lambda parts: part(parts, "disk").update(type="blocks"))
    reject("unused part", lambda parts: parts.append(dict(part(parts, "disk"), name="extra")))
    reject("unknown member", lambda parts: parts[0].update(other=1))
    reject("unknown noise value", lambda parts: part(parts, "noise")["values"].update(other=1))
    reject("unused part", lambda parts: parts.append(dict(part(parts, "noise"), name="extra")))
    reject("duplicate part", lambda parts: parts.append(parts[0]))
    reject("value out of range", lambda parts: part(parts, "noise")["values"].update(seed="10000000000000000"))
    for text in ['{"format":1,"format":1}', "[]" + "!", "[" * 32 + "]" * 32, '{"time_ns":01}']:
        Path("bad/snapshot.json").write_text(text)
        restore("bad", status=1, NO_CREATE="1")
    file = Path("bad/0/cpu.bin")
    raw = file.read_bytes()
    for value, reason in [(raw[:8] + struct.pack("<I", 101) + raw[12:], "value out of range"),
                          (raw + b"\0", "extra bytes"), (raw[:-1], "short file")]:
        file.write_bytes(value)
        reject(reason, lambda parts: parts[0].update(size=len(value), sha256=hashlib.sha256(value).hexdigest()))
    assert "noise" in restore("a", "--noise-seed", "missing=1", status=1)
    assert "unused part" in restore("a", status=1, QUIET="1")
    assert "max-delay-usec" in restore("a", "--max-delay-usec", "100", status=1)
    assert "program" in run("--restore", "a", *modules, "--machine", "changed", "--machine", "second",
                            RESTORE="1", status=1)


def test_files():
    path = Path("tests")
    path.mkdir()
    (path / "disk").write_bytes(b"disk")
    common = f'--device-bus "{world}" --bus-config config --physics "{world}"'
    steps = 'machine a first\nmachine b second\n'
    tail = 'a: wait "leftright"\nb: wait "leftright"\npause 1ms\nsave "end"\n'
    (path / "config").write_bytes(b"config")
    (path / "first.test").write_text(f'options {common}\n{steps}limit 3ms\na: wait "ready"\nb: wait "ready"\n'
                                     'pause 1ms\nsave "start"\n' + tail)
    run("--test", "tests/first.test", "--record", "first.log")
    (path / "second.test").write_text(f'options --restore start {common}\n{steps}' + "\n" * 5 + tail)
    shutil.move("tests/end", "end")
    run("--test", "tests/second.test", "--record", "second.log", RESTORE="1")
    assert files("end") == files("tests/end")
    assert Path("first.log").read_bytes().split(b'save "start"\n')[1] == Path("second.log").read_bytes()
    assert manifest("tests/start")["test"]["limit_ns"] == 3000000
    (path / "fail.test").write_text(steps + 'save "start"\n')
    run("--test", "tests/fail.test", status=1)
    if os.name == "posix":
        (path / "copies.test").write_text(steps + 'pause 1ms\nsave "common"\n'
                                         'test "one"\npause 2ms\nsave "one"\n'
                                         'test "two"\npause 2ms\nsave "two"\n')
        run("--test", "tests/copies.test", "--jobs", "2")
        assert files("tests/one") == files("tests/two")
        assert (path / "disk").read_bytes() == b"disk"


def main():
    Path("config").write_bytes(b"config")
    image = Path("disk")
    contents = bytes(8192) + b"\xff"
    image.write_bytes(contents)
    modified = image.stat().st_mtime_ns
    run(*modules, "--save", "1500us:a", "--save", "2ms:same", "--save", "4ms:b", *machines)
    formats()
    before = files("a")
    assert before == files("same")
    log = restore("a", "--save", "2ms:copy", "--save", "4ms:again")
    assert log.count("changes directory ") == 2
    assert files("copy") == before and files("again") == files("b")
    assert files("a") == before and image.read_bytes() == contents and image.stat().st_mtime_ns == modified
    Path("moved").write_bytes(contents)
    restore("a", "--save", "4ms:moved-save", IMAGE="moved")
    assert files("moved-save") == files("b")
    for path, data, reason in [("other", bytes(len(contents)), "SHA-256"),
                               ("short", contents[:-1], "size"), ("missing", None, "read")]:
        if data is not None:
            Path(path).write_bytes(data)
        log = restore("a", status=1, IMAGE=path)
        assert "disk image" in log and path in log and reason in log
    restore("a", status=1, NO_LOAD="1")
    restore("a", "--noise-seed", "gyro=18446744073709551615", "--save", "2ms:seed")
    assert part(manifest("seed")["machines"][0]["parts"], "noise")["values"]["seed"] == "ffffffffffffffff"
    errors()
    message = run(*modules, "--save", "1ms:refused", *machines, status=1, REFUSE="1")
    assert "busy bus" in message and "busy cpu" in message
    assert not Path("refused").exists() and not Path("refused.partial").exists()
    message = run("--device-bus", no_state, "--bus-config", "config", "--physics", no_state,
                  "--save", "1ms:missing", *machines, status=1)
    assert message.count("no snapshot support") == 2
    run("--save", "1ms:config/bad", "--save", "2ms:ok", "--save", "8ms:late", *machines, status=1)
    assert Path("ok/snapshot.json").is_file() and not Path("late").exists()
    if os.name == "posix":
        import resource
        import signal

        def limit():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (1024, 1024))

        # A small disk lets the CPU run. The memory part exceeds the file limit.
        Path("disk").write_bytes(b"disk")
        result = subprocess.run([cpu, "--save", "1ms:full", "--machine", "first"],
                                preexec_fn=limit, capture_output=True, timeout=10)
        assert result.returncode == 1 and b"memory" in result.stderr
        assert not Path("full").exists() and not Path("full.partial").exists()
    run("--save", "1ms:a", *machines, status=1)
    assert files("a") == before
    for args in [["--time", "other"], ["--max-delay-usec", "0"]]:
        run(*args, "--save", "1ms:s", *machines, status=1)
    run("--noise-seed", "7", *machines, status=1)
    run("--machine", "first", "--save", "1ms:bad-order", status=1)
    Path("partial.partial").mkdir()
    run("--save", "1ms:partial", *machines, status=1)
    assert Path("partial.partial").is_dir() and not Path("partial").exists()
    run("--save", "0us:zero", "--save", "1ms:one", "--machine", "first")
    assert manifest("zero")["time_ns"] == 0
    run("--restore", "zero", "--save", "1ms:next", "--machine", "first", RESTORE="1")
    assert files("one") == files("next")
    run("--save", "1ms:quiet", *machines, QUIET="1")
    run("--restore", "quiet", "--noise-seed", "9", *machines, status=1, RESTORE="1")
    test_files()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        old = os.getcwd()
        try:
            os.chdir(directory)
            main()
        finally:
            os.chdir(old)
