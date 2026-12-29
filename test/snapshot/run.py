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
    return json.loads((Path(path) / "snapshot.json").read_text(encoding="utf-8"))


def restore(path, *args, status=0, **env):
    return run("--restore", path, *args, *modules, *machines, status=status, RESTORE="1", **env)


def blocks(size, *pages):
    return struct.pack("<Q", size) + b"".join(struct.pack("<Q", start) + data for start, data in pages)


def part(parts, kind):
    return next(p for p in parts if p["kind"] == kind)


def formats():
    data = manifest("a")
    assert data["time_ns"] == 2000000 and data["window_ns"] == 1000000
    assert set(data) == {"format", "time_ns", "window_ns", "must_match", "machines", "parts", "outside"}
    assert data["outside"] == [{"machine": i, "kind": "console", "need": "terminal"} for i in range(2)]
    common = data["must_match"]
    assert common["system"].endswith(("-arm64", "-x86_64", "-other"))
    module = hashlib.sha256(Path(world).read_bytes()).hexdigest()
    assert common == {"system": common["system"], "bus": module, "physics": module,
                      "bus config": hashlib.sha256(b"config").hexdigest(), "physics cycle": "1000000"}
    for i, machine in enumerate(data["machines"]):
        assert set(machine) == {"must_match", "parts"}
        table = machine["must_match"]
        assert table["core"]
        assert table == {"arch": "fake", "core": table["core"], "target": "test",
                         "program": hashlib.sha256([b"first", b"second"][i]).hexdigest(),
                         "setting speed": "1", "setting label": "\u6c34"}
        assert [p["kind"] for p in machine["parts"]] == ["cpu", "memory", "noise"]
        for part in machine["parts"] + data["parts"]:
            if part["kind"] == "noise":
                assert part["values"] == {"seed": 7, "drift": 0.125}
                continue
            value = (Path("a") / part["file"]).read_bytes()
            assert part["sha256"] == hashlib.sha256(value).hexdigest()
            assert len(value) == part["size"]
    image = Path("disk").read_bytes()
    disk = struct.pack("<Q", len(image)) + hashlib.sha256(image).hexdigest().encode()
    cpu_data = struct.pack("<QIHibfd3s", 2000000, 2, 0x1234, -2, 1, 1.5, -2.0, b"\0\1\xff")
    assert Path("a/0/cpu.bin").read_bytes() == cpu_data + disk + b"\1\2" + bytes(4)
    assert Path("a/1/cpu.bin").read_bytes()[-6:] == b"\2\3" + bytes(4)
    assert Path("a/0/1000.mem").read_bytes() == blocks(
        16385, (0, b"\3" + bytes(4095)), (4096, b"\2" + bytes(4095)),
        (12288, b"\3" + bytes(4095)), (16384, b"\4"))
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
        Path("bad/snapshot.json").write_text(json.dumps(data, ensure_ascii=False), encoding="utf-8")
        assert message in restore("bad", status=1), message

    reject("missing part", lambda parts: parts.pop(0))
    reject("needs fake version 2, this is fake version 1", lambda parts: parts[0].update(version=2))
    reject("needs other version 1, this is fake version 1", lambda parts: parts[0].update(type="other"))
    reject("base", lambda parts: parts[0].update(base={}))
    reject("invalid file name", lambda parts: parts[0].update(file="0/../0/cpu.bin"))
    reject("invalid file name", lambda parts: parts[0].update(file="0/1000.mem"))
    reject("invalid file name", lambda parts: parts[0].update(file="1/cpu.bin"))
    shutil.copy("bad/0/1000.mem", "bad/0/2000.mem")
    reject("unused part", lambda parts: parts.append(dict(part(parts, "memory"), name="0x2000", file="0/2000.mem")))
    reject("unknown member", lambda parts: parts[0].update(other=1))
    reject("unknown noise value", lambda parts: part(parts, "noise")["values"].update(other=1))
    reject("unused part", lambda parts: parts.append(dict(part(parts, "noise"), name="extra")))
    reject("duplicate part", lambda parts: parts.append(parts[0]))
    reject("value out of range", lambda parts: part(parts, "noise")["values"].update(seed="10000000000000000"))
    for text in ['{"format":1,"format":1}', "[]" + "!", "[" * 32 + "]" * 32, '{"time_ns":01}']:
        Path("bad/snapshot.json").write_text(text, encoding="utf-8")
        restore("bad", status=1, NO_CREATE="1")

    def corrupt(kind, value, reason):
        file = Path("bad/0", "cpu.bin" if kind == "cpu" else "1000.mem")
        file.write_bytes(value)
        reject(reason, lambda parts: part(parts, kind).update(size=len(value), sha256=hashlib.sha256(value).hexdigest()))
        file.write_bytes(Path("a", file.relative_to("bad")).read_bytes())

    raw = Path("a/0/cpu.bin").read_bytes()
    corrupt("cpu", raw[:8] + struct.pack("<I", 101) + raw[12:], "value out of range")
    corrupt("cpu", raw + b"\0", "extra bytes")
    corrupt("cpu", raw[:-1], "short file")
    corrupt("cpu", raw[:-10], "disk image: disk: short file")
    memory = Path("a/0/1000.mem").read_bytes()
    corrupt("memory", blocks(16384), "wrong memory size: needs 16384, this is 16385")
    corrupt("memory", blocks(16385, (16385, b"")), "invalid block offset")
    corrupt("memory", blocks(16385, (0, bytes(4096)), (4095, b"")), "invalid block offset")
    corrupt("memory", memory[:-1], "short file")
    corrupt("memory", memory + b"\0", "short file")

    data = manifest("a")
    table = data["machines"][0]["must_match"]
    table.update({"setting speed": "2", "extra": "x"})
    del table["target"]
    data["machines"][1]["must_match"]["core"] = "old"
    data["must_match"]["system"] = "other-other"
    data["must_match"]["physics cycle"] = "1"
    Path("bad/snapshot.json").write_text(json.dumps(data, ensure_ascii=False), encoding="utf-8")
    log = restore("bad", status=1)
    for reason in ("machine 0: setting speed: needs 2, this is 1", "machine 0: extra: missing",
                   "machine 0: target: additional", "machine 1: core: needs old",
                   "machine shared: system: needs other-other", "machine shared: physics cycle: needs 1"):
        assert reason in log, log

    data = manifest("a")
    data["outside"] = [{"note": "for people"}]
    text = json.dumps(data, ensure_ascii=False).replace("speed", r"sp\u0065ed")
    Path("bad/snapshot.json").write_text(text, encoding="utf-8")
    restore("bad")
    Path("bad/snapshot.json").write_text(json.dumps(data), encoding="utf-8")
    assert "unsupported Unicode escape" in restore("bad", status=1, NO_CREATE="1")
    Path("bad/snapshot.json").write_text(text.replace('"outside": [', '"outside": [null,'), encoding="utf-8")
    restore("bad", status=1, NO_CREATE="1")
    data["machines"][0]["must_match"]["setting speed"] = 1
    Path("bad/snapshot.json").write_text(json.dumps(data, ensure_ascii=False), encoding="utf-8")
    assert "machine 0: snapshot.json bad: expected text for setting speed" in restore("bad", status=1, NO_CREATE="1")
    assert "machine count: needs 2, this is 1" in run("--restore", "a", "--machine", "first", status=1, NO_CREATE="1")
    assert "noise" in restore("a", "--noise-seed", "missing=1", status=1)
    assert "unused part" in restore("a", status=1, QUIET="1")
    assert "max-delay-usec: needs 1000000 ns, this is 100000 ns" in restore(
        "a", "--max-delay-usec", "100", status=1, NO_CREATE="1")
    assert "program" in run("--restore", "a", *modules, "--machine", "changed", "--machine", "second",
                            RESTORE="1", status=1)


def own_settings():
    """A setting that a part compares itself can differ. Both sides have to say so."""
    run(*modules, "--save", "2ms:own", *machines, OWN="1")
    for machine in manifest("own")["machines"]:
        assert part(machine["parts"], "cpu")["own_settings"] == ["speed"]
        assert machine["must_match"]["setting speed"] == "1"
    before = files("own")
    for speed in ("2", ""):
        restore("own", OWN="1", SPEED=speed)
    assert files("own") == before
    run(*modules, "--save", "2ms:none", *machines, OWN="1", SPEED="")
    restore("none", OWN="1", SPEED="2")
    for path, env, reason in [("a", {"SPEED": "2"}, "setting speed: needs 1, this is 2"),
                              ("a", {"SPEED": ""}, "setting speed: missing"),
                              ("a", {"OWN": "1"}, "cpu: the setting speed was compared by athrill3"),
                              ("own", {"SPEED": "2"}, "cpu: the setting speed is not compared"),
                              ("none", {"SPEED": "2"}, "cpu: the setting speed is not compared")]:
        assert reason in restore(path, status=1, **env), reason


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
    test = part(manifest("tests/start")["parts"], "test")
    assert (test["type"], test["version"], test["file"]) == ("athrill", 1, "test.bin")
    console = struct.pack("<Q5sQ4sQ", 5, b"\nleft", 4, b"left", 0)
    saved = struct.pack("<Q", 3000000) + console * 2
    assert (path / "start/test.bin").read_bytes() == saved

    restore("tests/start", "--save", "2ms:tests/plain", IMAGE="tests/disk")
    assert not (path / "plain/test.bin").exists()
    (path / "plain.test").write_text(f'options --restore plain {common}\n{steps}save "fresh"\npause 1ms\n')
    run("--test", "tests/plain.test", RESTORE="1")
    assert (path / "fresh/test.bin").read_bytes() == struct.pack("<7Q", 10000000000, 0, 0, 0, 0, 0, 0)

    data = manifest("tests/start")
    for value, reason in [(saved[:-8] + struct.pack("<Q", 5), "recorded: value out of range"),
                          (saved[:8] + struct.pack("<Q", len(saved) + 1) + saved[16:], "output: too many bytes"),
                          (saved[:-1], "recorded: short file")]:
        (path / "start/test.bin").write_bytes(value)
        part(data["parts"], "test").update(size=len(value), sha256=hashlib.sha256(value).hexdigest())
        (path / "start/snapshot.json").write_text(json.dumps(data, ensure_ascii=False), encoding="utf-8")
        log = run("--test", "tests/second.test", RESTORE="1", status=2)
        assert "machine shared: test: " + reason in log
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
    own_settings()
    message = run(*modules, "--save", "1ms:refused", *machines, status=1, REFUSE="1")
    assert "busy bus" in message and "busy cpu" in message
    assert not Path("refused").exists() and not Path("refused.partial").exists()
    message = run("--device-bus", no_state, "--bus-config", "config", "--physics", no_state,
                  "--save", "1ms:missing", *machines, status=1)
    assert message.count("no snapshot support") == 2
    message = run("--save", "1ms:unsupported", *machines, status=1, NO_STATE="1", NO_CREATE="1")
    assert "machine 0: fake has no snapshot support" in message and "created machine" not in message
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
    assert set(manifest("zero")["must_match"]) == {"system"}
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
