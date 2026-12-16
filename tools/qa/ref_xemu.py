"""Stock xemu as the Original Xbox reference: started on a hidden desktop, driven over QMP, frames taken while paused.

Nearest existing: targets/xbox_x86/port/tools/xbp_gpu_oracle.py replays offline GPU packs.
usage:
  py -3.12 tools/qa/ref_xemu.py run  --iso DISC --vm DIR --script "8:start,12.5:a,30:poke:0x563683=01,40:save:pre" --seconds 60
  py -3.12 tools/qa/ref_xemu.py shot --iso DISC --vm DIR --snapshot pre --out ref.png
Script steps (seconds since boot): BUTTON[+BUTTON][/hold], wait, poke:ADDR=HEXBYTES, save:NAME (savevm),
shot:PATH (stop, screenshot, cont), stick:LX;LY/HOLD (left stick, -1..1).
"""
import argparse
import ctypes
import ctypes.wintypes as wt
import itertools
import json
import os
import subprocess
import socket
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
# the games folder above this checkout (a worktree sits deeper than the main one), or PHANGRADE_XEMU_DIR
HOME = next((p for p in ROOT.parents if (p / "Tools" / "Emulators" / "Xemu").is_dir()), ROOT.parent)
XEMU_DIR = Path(os.getenv("PHANGRADE_XEMU_DIR") or HOME / "Tools" / "Emulators" / "Xemu")
XEMU = XEMU_DIR / "xemu_decomp" / "dist" / "xemu.exe"
_desktop_ids = itertools.count()

class StartupInfo(ctypes.Structure):
    _fields_ = [("cb", wt.DWORD), ("lpReserved", wt.LPWSTR), ("lpDesktop", wt.LPWSTR), ("lpTitle", wt.LPWSTR),
                ("dwX", wt.DWORD), ("dwY", wt.DWORD), ("dwXSize", wt.DWORD), ("dwYSize", wt.DWORD),
                ("dwXCountChars", wt.DWORD), ("dwYCountChars", wt.DWORD), ("dwFillAttribute", wt.DWORD),
                ("dwFlags", wt.DWORD), ("wShowWindow", wt.WORD), ("cbReserved2", wt.WORD), ("lpReserved2", ctypes.c_void_p),
                ("hStdInput", wt.HANDLE), ("hStdOutput", wt.HANDLE), ("hStdError", wt.HANDLE)]

class ProcessInfo(ctypes.Structure):
    _fields_ = [("hProcess", wt.HANDLE), ("hThread", wt.HANDLE), ("dwProcessId", wt.DWORD), ("dwThreadId", wt.DWORD)]

class HiddenProcess:
    """A process on a desktop nobody sees; killed by its own handle (never by image name)."""

    def __init__(self, argv, cwd, env=None):
        k32, u32 = ctypes.windll.kernel32, ctypes.windll.user32
        u32.CreateDesktopW.restype = wt.HANDLE
        desktop = f"phangrade_headless_{os.getpid()}_{next(_desktop_ids)}"
        self.desk = u32.CreateDesktopW(desktop, None, None, 0, 0x10000000, None)  # GENERIC_ALL
        if not self.desk:
            raise ctypes.WinError(k32.GetLastError())
        si, self.pi = StartupInfo(), ProcessInfo()
        si.cb, si.lpDesktop = ctypes.sizeof(si), desktop
        line = ctypes.create_unicode_buffer(subprocess.list2cmdline(argv))
        flags, block = 0x08000000, None                  # CREATE_NO_WINDOW
        if env is not None:                              # CREATE_UNICODE_ENVIRONMENT: name=value, NUL after each
            flags |= 0x400
            block = ctypes.create_unicode_buffer(''.join(f'{k}={v}\0' for k, v in sorted(env.items())) + '\0')
        ok = k32.CreateProcessW(None, line, None, None, False, flags, block, str(cwd), ctypes.byref(si), ctypes.byref(self.pi))
        if not ok:
            error = k32.GetLastError()
            u32.CloseDesktop(self.desk)
            raise ctypes.WinError(error)
        self.pid = self.pi.dwProcessId

    def alive(self):
        return ctypes.windll.kernel32.WaitForSingleObject(self.pi.hProcess, 0) == 0x102

    returncode = None
    def poll(self):
        if self.returncode is None and not self.alive():
            code = wt.DWORD()
            ctypes.windll.kernel32.GetExitCodeProcess(self.pi.hProcess, ctypes.byref(code))
            self.returncode = code.value
            self.stop(0)
        return self.returncode

    def wait(self, timeout):
        if self.returncode is None:
            ctypes.windll.kernel32.WaitForSingleObject(self.pi.hProcess, int(timeout * 1000))
        if self.poll() is None:
            raise subprocess.TimeoutExpired(self.pid, timeout)
        return self.returncode

    def stop(self, wait_s=10):
        k32 = ctypes.windll.kernel32
        if k32.WaitForSingleObject(self.pi.hProcess, int(wait_s * 1000)) == 0x102:
            k32.TerminateProcess(self.pi.hProcess, 1)
            k32.WaitForSingleObject(self.pi.hProcess, 5000)
        k32.CloseHandle(self.pi.hThread), k32.CloseHandle(self.pi.hProcess)
        ctypes.windll.user32.CloseDesktop(self.desk)

class Qmp:
    def __init__(self, port, timeout=60):
        end = time.time() + timeout
        while True:
            try:
                self.s = socket.create_connection(("127.0.0.1", port), timeout=10)
                self.s.settimeout(120)  # savevm/loadvm of RAM+VRAM can take well over 10 s
                break
            except OSError:
                if time.time() > end:
                    raise
                time.sleep(0.5)
        self.f = self.s.makefile("rwb")
        self._read()
        self.cmd("qmp_capabilities")

    def _read(self):
        while True:
            line = self.f.readline()
            if not line:
                raise OSError("QMP closed")
            msg = json.loads(line)
            if "event" not in msg:
                return msg

    def cmd(self, name, **args):
        self.f.write(json.dumps({"execute": name, "arguments": args} if args else {"execute": name}).encode() + b"\n")
        self.f.flush()
        msg = self._read()
        if "error" in msg:
            raise RuntimeError(f"QMP {name}: {msg['error']}")
        return msg.get("return")

    def hmp(self, line):
        return self.cmd("human-monitor-command", **{"command-line": line})

def gdb_poke(port, addr, data):
    """Write guest virtual memory through xemu's gdbstub (the VM halts while attached and resumes on detach)."""
    s = socket.create_connection(("127.0.0.1", port), timeout=10)

    def packet(body):
        s.sendall(b"$%s#%02x" % (body, sum(body) & 255))
        reply = b""
        while not reply.endswith(b"#") or len(reply) < 2:
            ch = s.recv(1)
            if not ch:
                raise OSError("closed gdbstub")
            reply += ch
        s.recv(2)
        s.sendall(b"+")
        return reply
    s.sendall(b"+")
    r = packet(b"M%x,%x:%s" % (addr, len(data), data.hex().encode()))
    packet(b"D")
    s.close()
    return b"OK" in r

def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]

def prepare_vm(vm, iso):
    vm.mkdir(parents=True, exist_ok=True)
    hdd = vm / "hdd.qcow2"
    if not hdd.exists():
        from tools.qa.disc_overlay import qcow2
        qcow2(XEMU_DIR / "xbox_hdd.qcow2", hdd)
    toml = (f"[general]\nshow_welcome = false\nskip_boot_anim = true\n[general.updates]\ncheck = false\n"
            f"[sys.files]\nbootrom_path = '{XEMU_DIR / 'mcpx_1.0.bin'}'\nflashrom_path = '{XEMU_DIR / 'Complex_4627v1.03.bin'}'\n"
            f"eeprom_path = '{vm / 'eeprom.bin'}'\nhdd_path = '{hdd}'\ndvd_path = '{Path(iso).resolve()}'\n"
            f"[audio]\nuse_dsp = false\nvolume_limit = 0.0\n")
    (vm / "xemu.toml").write_text(toml, encoding="utf-8")
    return vm / "xemu.toml"

def start(iso, vm, paused=False, gdb=False):
    vm = Path(vm).resolve()  # xemu runs with cwd=vm: a relative path would point inside it
    cfg = prepare_vm(vm, iso)
    qport = free_port()
    argv = [str(XEMU), "-config_path", str(cfg), "-automation", "-qmp", f"tcp:127.0.0.1:{qport},server,nowait"]
    gport = free_port() if gdb else None
    if gdb: argv += ["-gdb", f"tcp:127.0.0.1:{gport}"]
    if paused: argv.append("-S")
    proc = HiddenProcess(argv, Path(vm))
    try:
        return proc, Qmp(qport), gport
    except BaseException:
        proc.stop(0)
        raise

def screenshot(q, path, timeout=20):
    path = Path(path).resolve()
    path.unlink(missing_ok=True)
    q.cmd("xemu-screenshot", filename=str(path))
    end = time.time() + timeout
    while not path.exists() and time.time() < end:
        time.sleep(0.2)
    return path.exists()

def run_script(iso, vm, script, seconds):
    session = XemuSession(iso, vm)
    proc, q, gport = session.proc, session.q, session.gport
    t0, log = time.time(), []
    try:
        for step in [s for s in script.split(",") if s]:
            at, what = step.split(":", 1)
            while time.time() - t0 < float(at):
                time.sleep(0.02)
            if what.startswith("poke:"):
                addr, data = what[5:].split("=")
                log.append((at, what, gdb_poke(gport, int(addr, 16), bytes.fromhex(data))))
            elif what.startswith("save:"):
                q.hmp(f"savevm {what[5:]}")  # savevm pauses and resumes itself: a prior `stop` makes the later cont/loadvm hang
                log.append((at, what, True))
            elif what.startswith("shot:"):
                q.cmd("stop")
                log.append((at, what, screenshot(q, what[5:])))
                q.cmd("cont")
            else:
                held, _, hold = what.partition("/")
                stick = held.startswith("stick:")
                lx, ly = (float(v) for v in held[6:].split(";")) if stick else (0.0, 0.0)
                buttons = [] if stick or held == "wait" else held.split("+")
                q.cmd("xemu-input-set", buttons=buttons, **{"left-x": lx, "left-y": ly})
                time.sleep(float(hold or 0.15))
                q.cmd("xemu-input-set", buttons=[])
        while time.time() - t0 < seconds and proc.alive():
            time.sleep(0.2)
    finally:
        session.close()
    return log

class XemuSession:
    def __init__(self, iso, vm):
        self.proc, self.q, self.gport = start(iso, vm, gdb=True)
        self.ready = False

    def close(self):
        try:
            self.q.cmd("quit")
        except (OSError, RuntimeError):
            pass
        finally:
            self.q.f.close()
            self.q.s.close()
            self.proc.stop()

    def warmup(self):
        if not self.ready:
            time.sleep(6)  # loadvm before initialisation crashes xemu
            self.ready = True

    def shot(self, snapshot, out, events=(), seconds=0):
        self.warmup()
        q = self.q
        q.cmd("stop")
        err = q.hmp(f"loadvm {snapshot}") if snapshot else q.cmd("system_reset")
        if err and str(err).strip():
            raise RuntimeError(f"loadvm {snapshot}: {err}")
        if seconds or events:
            q.cmd("xemu-input-set", buttons=[])
            q.cmd("cont")
            start_time = time.monotonic()
            for at, event in [*events, (seconds, None)]:
                time.sleep(max(0, start_time + at - time.monotonic()))
                if isinstance(event, dict):
                    q.cmd("xemu-input-set", **event)
                elif event and not gdb_poke(self.gport, *event):
                    raise RuntimeError("xemu rejected guest RAM write")
            q.cmd("stop")
        if not screenshot(q, out):
            raise TimeoutError("xemu screenshot")
        return Path(out)

def shot(iso, vm, snapshot, out):
    session = XemuSession(iso, vm)
    try:
        return session.shot(snapshot, out)
    finally:
        session.close()

def shot_from_checkpoint(meta, folder, out):
    x = meta.get("xemu") or {}
    if not x.get("snapshot"): raise ValueError("checkpoint has no xemu snapshot")
    return shot(Path(folder) / x["iso"], (Path(folder) / x["vm"]).resolve(), x["snapshot"], out)

def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("cmd", choices=["run", "shot"])
    ap.add_argument("--iso", required=True)
    ap.add_argument("--vm", required=True)
    ap.add_argument("--script", default="")
    ap.add_argument("--seconds", type=float, default=30)
    ap.add_argument("--snapshot")
    ap.add_argument("--out")
    a = ap.parse_args(argv)
    if a.cmd == "run":
        for row in run_script(a.iso, a.vm, a.script, a.seconds):
            print(*row)
        return 0
    if not a.snapshot or not a.out: ap.error("shot needs --snapshot and --out")
    got = shot(a.iso, a.vm, a.snapshot, a.out)
    print("shot", got)
    return 0

if __name__ == "__main__":
    sys.exit(main())
