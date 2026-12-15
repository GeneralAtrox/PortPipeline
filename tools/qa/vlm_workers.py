"""The explorer pool's three parts: the shared model queue, one managed port process, and the
QA handoff of a completed route.
Nearest existing: tools/qa_sweep.py - runs isolated headless captures; it keeps no process
open behind a pipe and talks to no model.
"""
import collections
import concurrent.futures as futures
import contextlib
import copy
import ctypes
import hashlib
import http.client
import itertools
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import threading
import time
import types

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools import qa_promote, scratch  # noqa: E402
from tools.qa import vlm_explore as explore  # noqa: E402
from tools.qa.vlm_endpoint import Endpoint  # noqa: E402
from tools.qa.vlm_step import FLAGS, NO_WINDOW, PipeStepper, quiet_env, tape  # noqa: E402


def _follow(master):
    """A caller's own future: a private copy of the shared answer, its error or its cancellation."""
    child = futures.Future()

    def done(source):
        if source.cancelled():
            child.cancel()
        if child.set_running_or_notify_cancel():
            if source.exception():
                child.set_exception(source.exception())
            else:
                child.set_result(copy.deepcopy(source.result()))
    master.add_done_callback(done)
    return child


class VlmClientPool:
    """Priority queue in front of one or more OpenAI-compatible endpoints.

    At most `slots` + 1 requests are in flight per endpoint (the server's slots and one waiting), each on
    a kept-open connection, least loaded first. An endpoint must pass /health before its first request; one that fails is backed
    off and its request moves to another. Identical frame and prompt at temperature 0 share one
    request and one answer, kept for the last `cache_size`. Equal priorities are shared fairly
    between sessions by seconds used. cancel() drops what is queued.
    """

    def __init__(self, endpoints, model, slots=3, timeout=120, cache_size=512, health_timeout=3):
        self.model, self.timeout, self.slots = model, timeout, slots
        self.cache_size, self.health_timeout = cache_size, health_timeout
        self.endpoints = [Endpoint(url) for url in endpoints]
        self.attempts = max(3, len(self.endpoints) + 1)
        self.cache, self.pending = collections.OrderedDict(), {}
        self.waiting, self.service, self.clock = [], {}, 0.0
        self.cv = threading.Condition()
        self.seq = itertools.count()
        self.epoch = self.calls = self.hits = 0
        self.closed = False
        self.threads = [threading.Thread(target=self._serve, daemon=True)
                        for _ in self.endpoints for _ in range(slots + 1)]
        for thread in self.threads:
            thread.start()

    def ask(self, screen, goal, menu, note, priority=(0, 0), session=""):
        """Future of (observation, {prompt, reply}); lower priority tuples go first."""
        data, prompt = explore.query(self.model, screen, goal, menu, note)
        return self.submit(data, prompt, priority, session)

    def submit(self, data, prompt, priority=(0, 0), session=""):
        # Never sort keys: the server writes its answer in the schema's property order.
        body = json.dumps(data).encode()
        key = hashlib.sha256(body).digest() if data.get("temperature") == 0 else None
        with self.cv:
            if self.closed:
                raise RuntimeError("model pool is closed")
            if key in self.cache:
                self.hits += 1
                self.cache.move_to_end(key)
                done = futures.Future()
                done.set_result(copy.deepcopy(self.cache[key]))
                return done
            if key in self.pending:
                self.hits += 1
                return _follow(self.pending[key])
            master = futures.Future()
            answer = _follow(master)
            if key:
                self.pending[key] = master
            # a session that was idle cannot bank more than one request of credit
            self.service[session] = max(self.service.get(session, 0.0), self.clock - 1.0)
            self.waiting.append(types.SimpleNamespace(
                priority=tuple(priority), session=session, seq=next(self.seq), body=body, prompt=prompt,
                key=key, future=master, epoch=self.epoch, attempts=0, avoid=set()))
            self.cv.notify_all()
        return answer

    def check(self):
        """GET /health on every endpoint now. Returns the URLs that are up."""
        up = []
        for endpoint in self.endpoints:
            ok = endpoint.health(self.health_timeout)
            with self.cv:
                endpoint.mark(ok)
                endpoint.checked = ok
                self.cv.notify_all()
            if ok:
                up.append(endpoint.url)
        return up

    def cancel(self):
        with self.cv:
            self.epoch += 1
            dropped, self.waiting = self.waiting, []
            self.pending.clear()
        for job in dropped:
            job.future.cancel()

    def _up(self):
        return any(not e.failures for e in self.endpoints)

    def _pick(self):
        now = time.monotonic()
        free = [e for e in self.endpoints if e.usable(now, self.slots)]
        if not free:
            return None
        up = self._up()
        for job in sorted(self.waiting, key=lambda j: (j.priority, self.service[j.session], j.seq)):
            # while another is up, a job does not go back to a backed-off endpoint it failed on
            open_to = [e for e in free if not (up and e.failures and e in job.avoid)]
            if not open_to:
                continue
            others = [e for e in open_to if e not in job.avoid]
            endpoint = min(others or open_to, key=lambda e: e.load(self.slots))
            self.waiting.remove(job)
            endpoint.in_flight += 1
            self.clock = max(self.clock, self.service[job.session])
            self.service[job.session] += 1.0  # charged now, corrected to seconds or refunded later
            return job, endpoint

    def _serve(self):
        while True:
            with self.cv:
                while not self.closed:
                    picked = self._pick()
                    if picked:
                        break
                    self.cv.wait(.05 if self.waiting else None)
                if self.closed:
                    return
            self._run(*picked)

    def _run(self, job, endpoint):
        start = time.monotonic()
        value = error = None
        broken = final = probe = False  # the endpoint's fault; no other try; only /health failed
        try:
            if not endpoint.checked and not endpoint.health(self.health_timeout):
                probe = True
                raise OSError(f"{endpoint.url} failed its /health check")
            endpoint.checked = True
            status, text = endpoint.post(job.body, self.timeout)
            if status != 200:
                broken = status >= 500 or status == 429
                final = not broken
                error = RuntimeError(f"model server {status}: {text[:200]!r}")
            else:
                reply = json.loads(text)
                value = explore.parse(reply), dict(prompt=job.prompt, reply=reply)
        except (OSError, http.client.HTTPException) as failure:
            broken, error = True, failure
        except Exception as failure:  # an unreadable reply: the server itself is up
            error = failure
        self._settle(job, endpoint, value, error, broken, final, probe, time.monotonic() - start)

    def _settle(self, job, endpoint, value, error, broken, final, probe, seconds):
        failed = []
        with self.cv:
            endpoint.in_flight -= 1
            endpoint.mark(not broken)
            if error is None:
                self.calls += 1
                endpoint.timed(seconds)
                self.service[job.session] += seconds - 1.0
                if job.key:
                    self.cache[job.key] = value
                    while len(self.cache) > self.cache_size:
                        self.cache.popitem(last=False)
            else:
                self.service[job.session] -= 1.0  # a failed attempt costs the session nothing
                job.attempts += not (probe and self._up())  # a dead spare costs no attempt
                job.avoid.add(endpoint)
                retry = not final and job.attempts < self.attempts and job.epoch == self.epoch
                if broken and all(e.failures for e in self.endpoints):
                    # nothing is up: the outage counts against everything queued, so it ends
                    for other in self.waiting:
                        other.attempts += 1
                    failed = [j for j in self.waiting if j.attempts >= self.attempts]
                    self.waiting = [j for j in self.waiting if j.attempts < self.attempts]
                if retry:
                    self.waiting.append(job)
                else:
                    failed.append(job)
            for done in failed if error else [job]:
                if done.key and self.pending.get(done.key) is done.future:
                    del self.pending[done.key]
            self.cv.notify_all()
        if error is None:
            job.future.set_result(value)
        for done in failed:
            done.future.set_exception(error)

    def close(self):
        self.cancel()
        with self.cv:
            self.closed = True
            self.cv.notify_all()
        for thread in self.threads:
            thread.join(timeout=5)
        for endpoint in self.endpoints:
            endpoint.close()


class ManagedPipeWorker:
    """One port process and its PipeStepper. A pipe exchange that takes too long kills that process."""

    def __init__(self, a, slot, attempt, watch, out):
        self.a, self.out, self.attempt, self.game, self.late = a, out, attempt, None, False
        self.dir = scratch.run_dir(f"vlm-{os.getpid()}-s{slot}-a{attempt}", ttl_days=2)
        (self.dir / "data").mkdir(exist_ok=True)
        pipe = rf"\\.\pipe\pg_step_{os.getpid()}_{slot}_{attempt}"
        cmd = [a.exe, *FLAGS, "--record", "on", "--data-directory", self.dir / "data",
               "--log", out / "host.log", "--step-ipc", pipe]
        if a.saves:
            shutil.copytree(a.saves, self.dir / "saves", dirs_exist_ok=True)
            cmd += ["--save-dir", self.dir / "saves"]
        else:
            cmd += ["--volatile"]
        disc = a.disc or a.exe.parent / "cart.z64"
        if disc.is_file():
            cmd += ["--disc", disc]
        with (out / "host.out").open("wb") as log:
            self.proc = subprocess.Popen([str(x) for x in cmd], cwd=a.exe.parent, env=quiet_env(self.dir / "tmp"),
                                         stdout=log, stderr=subprocess.STDOUT, creationflags=NO_WINDOW)
        try:
            self._wait(pipe)
            link = types.SimpleNamespace(step_ipc=pipe, seed=a.seed)
            self.game = PipeStepper(link, watch, self.guard)
        except BaseException as error:
            self.fault(error)
            self.close(False)
            raise

    def _wait(self, pipe, seconds=60):
        deadline = time.monotonic() + seconds
        while not ctypes.windll.kernel32.WaitNamedPipeW(pipe, 100):
            if self.proc.poll() is not None:
                raise RuntimeError(f"port exited {self.proc.returncode} before opening its pipe; see host.out")
            if time.monotonic() > deadline:
                raise TimeoutError("step pipe did not appear")
            time.sleep(.05)

    def _expire(self):
        self.late = True
        self.proc.kill()

    @contextlib.contextmanager
    def guard(self, seconds=None):
        timer = threading.Timer(seconds or 15, self._expire)
        timer.daemon = True
        timer.start()
        try:
            yield
        finally:
            timer.cancel()

    def fault(self, error):
        """Keep what is needed to reproduce a failure: the moves as a tape, and any crash recording."""
        reason = "pipe watchdog expired" if self.late else repr(error)
        if self.game and hasattr(self.game, "start"):
            tape(self.out / f"fault_{self.attempt}.ptrec", self.game.start, self.game.moves)
        for i, crash in enumerate(sorted((self.dir / "data").rglob("*.ptrec"))):
            shutil.copyfile(crash, self.out / f"fault_{self.attempt}_kit{i}.ptrec")
        (self.out / "fault.json").write_text(json.dumps(dict(reason=reason, exit=self.proc.poll())), encoding="utf-8")

    def close(self, ok=True):
        if self.game:
            self.game.close()
        try:
            self.proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait(timeout=10)
        if ok:
            shutil.rmtree(self.dir, ignore_errors=True)


class Handoff:
    """Completed route: replay without the model, promote to a QA scene, sweep it in the background."""

    def __init__(self, a, game, sweep=True):
        self.a, self.game, self.sweep = a, game, sweep
        self.lock, self.seen, self.jobs = threading.Lock(), set(), []
        self.pool = futures.ThreadPoolExecutor(2)
        self.stamp = f'{time.strftime("%Y%m%d_%H%M%S")}_{os.getpid()}'  # two runs can start in one second

    def submit(self, out, slot, check=None):
        a, base = self.a, out / "seed"
        check = check or explore.verify_replay(a.exe, a.seed, base, a.saves, a.disc)
        if not check["ok"]:
            return dict(verified=False, problems=check["problems"])
        digest = hashlib.sha256(base.with_suffix(".ptrec").read_bytes()).hexdigest()
        name = f"vlm_{self.stamp}_s{slot:02}"
        with self.lock:
            if digest in self.seen:
                return dict(verified=True, duplicate=True)
            self.seen.add(digest)
            dump = out / "seed.json"
            dump.write_text(json.dumps(dict(scene=dict(vblank=check["vi"], frame=check["vi"]))), encoding="utf-8")
            qa_promote.promote(dump, self.game, name, manifests=a.out / "manifests", console="n64",
                               seed_state=a.seed, seed_saves=a.saves)
        if self.sweep:
            self.jobs.append((name, self.pool.submit(self._sweep, name)))
        return dict(verified=True, scene=name)

    def _sweep(self, name):
        a = self.a
        env = quiet_env(a.out / "tmp")
        env[f"DP_QA_{self.game.upper()}_EXE"] = str(a.exe)
        disc = a.disc or a.exe.parent / "cart.z64"
        env[f"DP_QA_{self.game.upper()}_SOURCE"] = str(disc)
        cmd = [sys.executable, ROOT / "tools/qa_sweep.py", "--game", self.game, "--scene", name,
               "--manifests", a.out / "manifests", "--out", a.out / "qa" / name]
        with (a.out / f"sweep-{name}.log").open("wb") as log:
            try:
                return subprocess.run([str(x) for x in cmd], cwd=ROOT, env=env, stdout=log,
                                      stderr=subprocess.STDOUT, timeout=1800, creationflags=NO_WINDOW).returncode
            except subprocess.TimeoutExpired:
                return "timeout"

    def finish(self):
        results = {name: job.result() for name, job in self.jobs}
        self.pool.shutdown()
        return results
