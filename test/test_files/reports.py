from pathlib import Path
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

exe = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(dir=".") as folder:
    work = Path(folder)
    (work / "cases").mkdir()
    case = work / "cases" / "echo.test"

    def run(*args, status=2):
        result = subprocess.run([exe, *args], cwd=work, capture_output=True, timeout=5)
        assert result.returncode == status, (result.stdout, result.stderr)
        return result.stdout.decode(errors="replace")

    case.write_text('machine a first\nwait ">"\nsend "ok\\n"\nwait "ok"\n')
    summary = run("--test=cases/echo.test", "--record", "record", "--junit=result.xml", status=0)
    assert summary == "PASS echo.test: 3 steps, 0.002 s of virtual time\n"
    assert (work / "record").read_text() == (
        '[    0.000000] a    | ready\n'
        '[    0.000000] a    | >\n'
        '[    0.001000] test | 2: wait ">"\n'
        '[    0.001000] a    < ok\\n\n'
        '[    0.001000] test | 3: send "ok\\n"\n'
        '[    0.001001] a    | ok\n'
        '[    0.002000] test | 4: wait "ok"\n')
    suite = ET.parse(work / "result.xml").getroot()
    assert suite.get("failures") == "0" and suite.get("time") == "0.002"
    assert suite.find("testcase").get("name") == "echo.test"
    case.write_text('machine a first\nmachine b second\nb: wait "<&" within 0ms\nb: wait "missing" within 1ms\n')
    summary = run("--test", "cases/echo.test", "--junit", "failure.xml", "--record=failed", status=1)
    assert summary.startswith('FAIL echo.test:4:') and summary.index("--- b ---") < summary.index("--- a ---")
    suite = ET.parse(work / "failure.xml").getroot()
    failure = suite.find("testcase/failure")
    assert suite.get("failures") == "1" and "missing" in failure.get("message")
    assert "<&\ufffd\ufffd\ufffd>" in failure.text
    record = (work / "failed").read_bytes()
    assert b"\\x00\\x01" in record and b'4: b: wait "missing" within 1ms (failed)\n' in record
    for args in [("--test",), ("--test=",), ("--record", "x"), ("--junit", "x"),
                 ("--test", "missing"), ("--test", "cases/echo.test", "--machine"),
                 ("--test", "cases/echo.test", "extra"), ("--test", "cases/echo.test", "--test", "x")]:
        run(*args)
    run("--test", "cases/echo.test", "--record", "cases/echo.test")
    run("--test", "cases/echo.test", "--record", "same", "--junit", "same")
    for text in ["options --max-delay-usec 0\nmachine a first", "machine a wrong\nwait \"x\"", "machine a first --console tcp"]:
        case.write_text(text)
        run("--test", "cases/echo.test")
    case.write_text('machine a first\nwait ">"\ntest "one"\nwait "lost"\ntest "two & three"\nsend "ok\\n"\nwait "ok"\n')
    summary = run("--test", case, "--only", "two & three", "--record", "only", "--junit", "only.xml", status=0)
    assert summary == "PASS echo.test: two & three: 3 steps, 0.002 s of virtual time\n"
    assert (work / "only").read_text().startswith("[")
    assert ET.parse(work / "only.xml").find("testcase").get("name") == "echo.test: two & three"
    for option in ["--only=missing", "--jobs=0", "--jobs=-1", "--jobs=2x", "--jobs="]:
        run("--test", case, option, "--only=one")
    case.write_text('machine a first\nwait "absent" within 0ms\ntest "one"\npause 0ms\ntest "two"\npause 0ms\n')
    summary = run("--test", case, "--junit", "start.xml", status=1)
    assert summary.count("FAIL ") == 1 and "absent" in summary
    failures = ET.parse(work / "start.xml").findall("testcase/failure")
    assert len(failures) == 2 and failures[0].get("message") == failures[1].get("message")
    if sys.platform in ("darwin", "linux"):
        case.write_text('machine a first\nmachine b second\ntest "early"\na: wait ">"\n'
                        'test "both"\nb: send "ok"\nb: wait "ok"\na: wait ">"\n')
        summary = run("--test", case, "--jobs=2", "--record", "many", status=0)
        assert summary.endswith("PASS echo.test: 2 tests\n")
        record = (work / "many").read_bytes()
        for name in ("early", "both"):
            run("--test", case, "--only", name, "--record", "one", status=0)
            assert b"== " + name.encode() + b"\n" + (work / "one").read_bytes() in record
        for option in ("--time", "--physics"):
            case.write_text(f'options {option} missing\nmachine a first\ntest "a"\npause 0ms\n')
            run("--test", case)
    for text in ['test "a"\n', 'test "a"\npause 0ms\ntest "a"\npause 0ms']:
        case.write_text("machine a first\n" + text)
        run("--test", case)
print("PASS record, JUnit and command line")
