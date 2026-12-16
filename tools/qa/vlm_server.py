"""Run the vision model server on another machine for as long as one job needs it.
Nearest existing: tools/landing_gate.py - runs work on another machine over ssh; it keeps no
server alive and owns no GPU memory to give back.

One ssh session is both the port forward and the server's lifetime. The remote supervisor puts
llama-server in a Job Object with kill-on-close, and ends it when this side closes, dies, or
goes silent for a minute, so no GPU memory is left behind. Give a command after -- to run it
while the server is up, or --ttl to hold the server for that long.

py -3.12 tools/qa/vlm_server.py --server llama-server.exe --model M.gguf --mmproj P.gguf -- py -3.12 ...
"""
import argparse
import base64
import json
import os
import queue
import subprocess
import sys
import threading
import time
import urllib.request

# Sent to the remote Python on its command line; stdin stays free for the heartbeat.
SUPERVISOR = r'''
import base64, ctypes as c, json, subprocess, sys, threading, time, urllib.request
from ctypes import wintypes as w
cfg = json.loads(base64.b64decode(CFG))
k = c.WinDLL('kernel32', use_last_error=True)
k.CreateJobObjectW.restype = w.HANDLE
class Basic(c.Structure):
    _fields_ = [('a', c.c_int64), ('b', c.c_int64), ('flags', w.DWORD), ('d', c.c_size_t), ('e', c.c_size_t),
                ('f', w.DWORD), ('g', c.c_size_t), ('h', w.DWORD), ('i', w.DWORD)]
class Ext(c.Structure):
    _fields_ = [('basic', Basic), ('io', c.c_uint64 * 6), ('rest', c.c_size_t * 4)]
job, info = w.HANDLE(k.CreateJobObjectW(None, None)), Ext()
info.basic.flags = 0x2000
if not k.SetInformationJobObject(job, 9, c.byref(info), c.sizeof(info)):
    sys.exit('no job object: %d' % c.get_last_error())
log = open(cfg['log'], 'wb') if cfg['log'] else subprocess.DEVNULL
p = subprocess.Popen(cfg['cmd'], stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT,
                     creationflags=0x08000000)
if not k.AssignProcessToJobObject(job, w.HANDLE(int(p._handle))):
    p.kill()
    sys.exit('not in job: %d' % c.get_last_error())
print('server pid', p.pid, flush=True)
heard = [time.monotonic()]
def listen():
    for line in sys.stdin:
        heard[0] = time.monotonic()
    heard[0] = -1e9
threading.Thread(target=listen, daemon=True).start()
ready = False
while p.poll() is None and time.monotonic() - heard[0] < cfg['silence']:
    if not ready:
        try:
            ready = urllib.request.urlopen(cfg['health'], timeout=2).status == 200
            if ready:
                print('ready', flush=True)
        except OSError:
            pass
    time.sleep(1)
died = p.poll()
p.kill()
p.wait(30)
try:
    used = subprocess.run(['nvidia-smi', '--query-gpu=memory.used', '--format=csv,noheader'],
                          capture_output=True, text=True, timeout=20).stdout.strip()
except OSError:
    used = 'unknown'
print('server exited %s' % died if died is not None else 'released', 'gpu memory:', used, flush=True)
'''


MODEL, MMPROJ = 'Lumine2-EN.Q4_K_M.gguf', 'Lumine2-EN.mmproj-Q8_0.gguf'
PORT = 11568
PRESETS = {
    'default': dict(parallel=2, ctx_size=8192, image_min_tokens=0, image_max_tokens=256),
    'interactive': dict(parallel=1, ctx_size=4096, image_min_tokens=0, image_max_tokens=256),
    'rtx5080-volume': dict(parallel=8, ctx_size=16384, image_min_tokens=256, image_max_tokens=320),
    # live 4+1 local agent session (tools/blackbox/local_scheduler.py): slots 0-3 players, 4 Director, 5 spare;
    # ~8.3-8.7 GiB peak at Q4, leaving the game ~7.6 GiB of the RTX 5080's 16 GiB
    'rtx5080-6slot': dict(parallel=6, ctx_size=12288, image_min_tokens=192, image_max_tokens=256),
}


def server_options(parser, local=False):
    parser.add_argument('--server', default=os.environ.get('LLAMA_SERVER', 'llama-server'))
    parser.add_argument('--model', default=MODEL, help='path on the server machine')
    parser.add_argument('--mmproj', default=MMPROJ, help='path on the server machine')
    parser.add_argument('--preset', choices=sorted(PRESETS), default='default' if local else None)
    parser.add_argument('--parallel', type=int, help='server slots (preset default)')
    parser.add_argument('--ctx-size', type=int, help='shared by the slots (preset default)')
    parser.add_argument('--image-min-tokens', type=int, help='0 leaves it to the server (preset default)')
    parser.add_argument('--image-max-tokens', type=int, help='(preset default)')
    parser.add_argument('--lookup-ngram-min', type=int, default=0, help='lossless prompt-lookup drafting; 0 is off')
    parser.add_argument('--draft-max', type=int, default=8)
    parser.add_argument('--alias', default='lumine2-en')
    parser.add_argument('--print-command', action='store_true', help='print JSON argv without starting a server')


def apply_preset(args):
    defaults = PRESETS[args.preset] if args.preset else dict(
        parallel=2, ctx_size=4096, image_min_tokens=256, image_max_tokens=320)
    for name, value in defaults.items():
        if getattr(args, name) is None:
            setattr(args, name, value)
    if args.preset in ('rtx5080-volume', 'rtx5080-6slot'):
        args.local = True
    if args.preset == 'rtx5080-6slot' and not args.lookup_ngram_min:
        args.lookup_ngram_min = 3


def server_command(a):
    if a.parallel < 1:
        raise ValueError('parallel must be positive')
    low, high = getattr(a, "image_min_tokens", 256), getattr(a, "image_max_tokens", 320)
    ctx = max(a.ctx_size, 2048 * a.parallel)  # llama-server splits the context between the slots
    cmd = [a.server, "--host", "127.0.0.1", "--port", str(a.remote_port), "-m", a.model, "--mmproj", a.mmproj,
           "-ngl", "99", "--parallel", str(a.parallel), "--ctx-size", str(ctx), "--cache-type-k", "q8_0",
           "--cache-type-v", "q8_0", "--cont-batching", "--slots", "--flash-attn", "on", "--fit", "off",
           "--reasoning", "off", "--alias", a.alias, "-b", "1024", "-ub", "512", "--cache-ram", "0", "--no-webui",
           "--slot-save-path", "."]  # slot actions need one, even erase, which writes nothing there
    lookup = getattr(a, "lookup_ngram_min", 0)
    if lookup:  # prompt-lookup drafting: the same tokens, fewer decode steps; keys and input names repeat
        cmd += ["--spec-type", "ngram-simple", "--spec-ngram-simple-size-n", str(lookup),
                "--spec-ngram-simple-size-m", str(getattr(a, "draft_max", 8))]
    cmd += ["--image-min-tokens", str(low)] if low else []
    cmd += ["--image-max-tokens", str(high)] if high else []
    return ([sys.executable if a.local else "python"] if a.server.endswith(".py") else []) + cmd


def bootstrap(a):
    """The python -c text: the supervisor and its settings as one base64 word."""
    cfg = dict(cmd=server_command(a), log=a.log, silence=a.silence,
               health=f"http://127.0.0.1:{a.remote_port}/health")
    source = "CFG = %r\n" % base64.b64encode(json.dumps(cfg).encode()).decode() + SUPERVISOR
    return f"import base64;exec(base64.b64decode('{base64.b64encode(source.encode()).decode()}'))"


def erase_slots(base, slots, timeout=5.0):
    """POST /slots/{id}?action=erase on every slot of a running server, so the next request on each reuses
    no tokens and needs no restart. The server needs --slots and --slot-save-path. One reply per slot."""
    done = []
    for slot in range(slots):
        request = urllib.request.Request(f"{base}/slots/{slot}?action=erase", data=b"{}",
                                         headers={"Content-Type": "application/json"}, method="POST")
        with urllib.request.urlopen(request, timeout=timeout) as reply:
            done.append(json.load(reply))
    return done


class Server:
    """Context manager: the model server is ready inside it and gone after it."""

    def __init__(self, a):
        self.a, self.lines = a, queue.Queue()

    def __enter__(self):
        a = self.a
        if a.local:
            cmd = [sys.executable, "-I", "-c", bootstrap(a)]
        else:
            cmd = ["ssh", "-T", "-o", "ExitOnForwardFailure=yes", "-o", "ServerAliveInterval=15",
                   "-L", f"{a.port}:127.0.0.1:{a.remote_port}", a.host, f'py -3.12 -I -c "{bootstrap(a)}"']
        self.proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                     text=True, errors="replace",
                                     creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        self.done = threading.Event()
        threading.Thread(target=self._read, daemon=True).start()
        threading.Thread(target=self._beat, daemon=True).start()
        try:
            self._ready(a.load_timeout)
        except BaseException:
            self.__exit__()
            raise
        return self

    def erase_slots(self):
        """Empty every slot of the held server."""
        a = self.a
        port = a.remote_port if a.local else a.port  # a local run has no forward
        return erase_slots(f"http://127.0.0.1:{port}", a.parallel)

    def _read(self):
        for line in self.proc.stdout:
            self.lines.put(line.rstrip())
        self.lines.put(None)

    def _beat(self):
        while not self.done.wait(10):
            try:
                self.proc.stdin.write("beat\n")
                self.proc.stdin.flush()
            except (OSError, ValueError):
                return

    def _ready(self, seconds):
        deadline = time.monotonic() + seconds
        while True:
            try:
                line = self.lines.get(timeout=max(.1, deadline - time.monotonic()))
            except queue.Empty:
                raise TimeoutError(f"model server not ready in {seconds} s") from None
            if line is None:
                raise RuntimeError("model server session ended before it was ready")
            print("model server:", line, flush=True)
            if line == "ready":
                return

    def __exit__(self, *error):
        self.done.set()
        try:
            self.proc.stdin.close()  # the supervisor kills the server on end of input
            self.proc.wait(timeout=60)
        except (OSError, subprocess.TimeoutExpired):
            self.proc.kill()  # this ssh only; the supervisor then sees the session end
            self.proc.wait(timeout=10)
        while not self.lines.empty():
            line = self.lines.get()
            if line:
                print("model server:", line, flush=True)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    server_options(parser)
    parser.add_argument("--host", default="vlm-host", help="ssh host name")
    parser.add_argument("--local", action="store_true", help="run the supervisor on this machine")
    parser.add_argument("--port", type=int, default=18558, help="local forwarded port")
    parser.add_argument("--remote-port", type=int, help="server port (11568 for named presets, otherwise 11558)")
    parser.add_argument("--log", help="server log on the server's machine (default: none kept)")
    parser.add_argument("--silence", type=int, default=60, help="seconds without a heartbeat before it stops")
    parser.add_argument("--load-timeout", type=int, default=240)
    parser.add_argument("--ttl", type=int, default=3600, help="longest the server is held, in seconds")
    parser.add_argument("command", nargs="*", help="run while the server is up")
    a = parser.parse_args(argv)
    apply_preset(a)
    if a.remote_port is None:
        a.remote_port = PORT if a.preset else 11558
    if a.print_command:
        print(json.dumps(server_command(a)))
        return 0
    with Server(a):
        if not a.command:
            try:
                time.sleep(a.ttl)
            except KeyboardInterrupt:
                pass
            return 0
        job = subprocess.Popen(a.command)
        try:
            return job.wait(timeout=a.ttl)
        finally:
            if job.poll() is None:
                job.kill()


if __name__ == "__main__":
    raise SystemExit(main())
