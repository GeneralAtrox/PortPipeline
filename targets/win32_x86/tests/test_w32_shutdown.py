"""Exercise the production shutdown paths using the M1 synthetic guest."""
import re
import shutil
import subprocess

from test_w32_port import build, compilers, fixture


def test_crash_and_record(tmp_path, compilers):
    packs, src = fixture(tmp_path)
    for out, binary in compilers(tmp_path, packs, build.runtime(packs)+src, force_matrix=True):
        (out/"media/Data").mkdir(parents=True)
        (out/"media/Data/File.dat").write_bytes(b"abcde")
        shutil.copy2(tmp_path/"image.bin", out/"media/sample.exe")
        shutil.copy2(tmp_path/"image.bin", out)

        def run(name, *args, code=0):
            cmd = [binary, "--headless", "--addons", "off", "--live-input", "off",
                   "--save", out/name, *args]
            result = subprocess.run(cmd, cwd=out, capture_output=True, text=True, timeout=30)
            assert result.returncode & 0xffffffff == code, result.stderr
            return result.stderr

        default = out/"data/logs/w32_crash.log"
        custom = out/"nested/path/diagnostic.log"
        tape = out/"session.ptrec"
        wall = ["--wall-fixture", "on", "--trace-route"]
        script = out/"events.txt"
        script.write_text("0 key 40 1\n1 move 24 8\n", encoding="ascii")
        for n in (3, 4):
            record = run(f"record{n}", *wall, "--wall-clock", "--pointer-script", script,
                         "--record", tape, "--stop-frame", str(n))
            assert tape.read_bytes().startswith(b"PORTREC1")
            replay = run(f"replay{n}", *wall, "--replay", tape)
            lines = re.findall("^frame=.*$", record, re.M)
            assert len(lines) == n and lines == re.findall("^frame=.*$", replay, re.M)
            assert all(f"W32 exit=0 frames={n} " in log and "hook_count=0" in log for log in (record, replay))
            assert re.search(r"nonzero_samples=[1-9]", replay)
        # Let the guest return through primary() and w_finish, without --stop-frame.
        quit_tape = out/"quit.ptrec"
        quit_log = run("normal", *wall, "--wall-clock", "--input", "START@0+100", "--record", quit_tape)
        replay = run("repeat", *wall, "--replay", quit_tape)
        assert "indexed preview 128 seeks" in quit_log and "W32 exit=0 frames=4 " in replay
        assert re.findall("^frame=.*$", quit_log, re.M) == re.findall("^frame=.*$", replay, re.M)
        assert not default.exists()
        failed = run("bad", *wall, "--wall-clock", "--input", "START@0+100", "--stop-frame", "3",
                     "--record", out, code=5)
        assert "cannot write the recording" in failed and "W32 exit=5" in failed
        fault = ["--fault", "opcode"]
        for path, extra in [(default, []), (custom, ["--crash-log", custom])]:
            for attempt in range(2):
                log = run("fault", *extra, *fault, code=3)
                line = re.search(r"^W32 fault x86 opcode VA=00106000 "
                                 r"slot/token=\w{8} caller=\w{8} target=00106000 thread=1 ESP=\w{8} "
                                 r"ms=\d+ frames=0 fault_pc=\w{8} ret=\w{8} code=00000003$", log, re.M)
                assert line, log
                assert path.read_text().splitlines() == [line[0]]*(attempt+1)
        log = run("blocked", "--crash-log", tape/"blocked.log", *fault, code=3)
        assert "W32 fault" in log and tape.read_bytes().startswith(b"PORTREC1")
        broken = bytearray(tape.read_bytes())
        broken[-1] ^= 1
        tape.write_bytes(broken)
        log = run("corrupt", *wall, "--replay", tape, code=3)
        last = default.read_text().splitlines()[-1]
        assert last in log and "session frame mismatch" in last and " frames=4 " in last
        for kind, code in (("guest", 77), ("host", 0xe0424242)):
            log = run(kind, "--no-dialog", "--fault", kind, code=code)
            last = default.read_text().splitlines()[-1]
            assert last in log and f"unhandled {kind} exception" in last and last.endswith(f"code={code:08x}")
        print(out.name, "crash append, record and replay passed")
