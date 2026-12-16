"""Staggered slot scheduler for a live 4+1 local agent session on one llama-server (rtx5080-6slot).
Nearest existing: tools/blackbox/blackbox_pool.py - routes, retries and caches requests over endpoints; this decides
when each seat may ask, pins seats 1P..4P to slots 0..3 and the Director to slot 4, keeps slot 5 free for bursts and
game resets, caps the requests in flight at 4, and sends nothing at all while the session is paused.
Players fire at period / N offsets (220 ms apart from 3 players up), so four vision encodes never land on one frame.
"""
import json
import random
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
PLAYER_SLOTS, DIRECTOR_SLOT, SPARE_SLOT = (0, 1, 2, 3), 4, 5
MAX_IN_FLIGHT = 4
PRESETS = {
    'rtx5080-6slot': dict(url='http://127.0.0.1:11568', parallel=6, model='lumine2-en'),
    'lan-vlm': dict(url='http://vlm-host:11568', parallel=6, model='lumine2-en'),
    'custom': dict(url='http://127.0.0.1:11568', parallel=6, model='lumine2-en'),
}


def player_period(players):
    """Seconds between one seat's requests: 0.62 s for 1-2 players, 0.88-0.96 s for 3-4 (about 4.2 req/s in all)."""
    return 0.62 if players <= 2 else 0.88 + 0.04 * (players - 3)


class SlotScheduler:
    def __init__(self, pool, players, period=None):
        self.pool = pool
        self.lock = threading.Lock()
        self.gate = threading.BoundedSemaphore(MAX_IN_FLIGHT)
        self.exe = ThreadPoolExecutor(max_workers=MAX_IN_FLIGHT + 1, thread_name_prefix='vlm')
        self.paused = False
        self.inflight = {}                     # seat (4: Director) -> future
        self.latency = {s: [] for s in range(5)}
        self.stats = dict(sent=0, dropped_paused=0, failed=0)
        self.fixed_period = period
        self.set_players(players)

    def set_players(self, players):
        self.players = max(1, min(4, int(players)))
        self.period = self.fixed_period or player_period(self.players)
        self.stagger = 0.22 if self.players > 2 else self.period / self.players
        now = time.monotonic()
        self.next = [now + s * self.stagger for s in range(4)]

    def pause(self, on):
        """Paused: no request leaves; one already sent is let finish and its answer dropped."""
        with self.lock:
            if self.paused and not on:
                now = time.monotonic()
                self.next = [now + s * self.stagger for s in range(4)]
            self.paused = on

    def due(self, now=None):
        """The seats whose turn it is and that have nothing in flight."""
        now = time.monotonic() if now is None else now
        with self.lock:
            if self.paused:
                return []
            return [s for s in range(self.players) if now >= self.next[s] and s not in self.inflight]

    def _run(self, seat, payload, parse, priority):
        with self.gate:
            if self.paused:
                self.stats['dropped_paused'] += 1
                return None
            t0 = time.monotonic()
            try:
                value, info = self.pool.ask(f'live{seat}', payload, parse=parse, priority=priority)
            except Exception as e:  # a model or network fault costs this beat only
                self.stats['failed'] += 1
                return dict(error=str(e)[:200])
            self.latency[seat].append(time.monotonic() - t0)
            self.stats['sent'] += 1
            return None if self.paused else dict(value=value, info=info)

    def submit(self, seat, payload, parse):
        """A player's request on its sticky slot. None while paused or busy."""
        slot = DIRECTOR_SLOT if seat == 4 else PLAYER_SLOTS[seat]
        with self.lock:
            if self.paused or seat in self.inflight:
                return None
            if seat < 4:
                self.next[seat] = max(self.next[seat] + self.period, time.monotonic() + self.stagger / 2)
            payload = dict(payload, id_slot=slot, cache_prompt=True)
            fut = self.exe.submit(self._run, seat, payload, parse, 0 if seat == 4 else 1)
            self.inflight[seat] = fut
        return fut

    def take(self, seat):
        """The finished answer of a seat's request ({value, info} or {error}), else None."""
        with self.lock:
            fut = self.inflight.get(seat)
            if not fut or not fut.done():
                return None
            del self.inflight[seat]
        return fut.result()

    def p95(self, seats=range(4)):
        lat = sorted(x for s in seats for x in self.latency[s][-200:])
        return lat[int(0.95 * (len(lat) - 1))] if lat else 0.0

    def close(self):
        self.exe.shutdown(wait=False, cancel_futures=True)


class MockVlm:
    """Answers like llama-server without a model: 'scripted' plays, 'stuck' waits (the Director must flag a soft-lock),
    'clone' gives every seat the same plan. Same ask() as VlmEndpointPool."""
    MIX = ['RIGHT_X', 'RIGHT B', 'UP_RIGHT X', 'DOWN_RIGHT A_B', 'LEFT_X', 'RIGHT X', 'X B']

    def __init__(self, mode='scripted', delay=0.05, seed=7):
        self.mode, self.delay, self.rng = mode, delay, random.Random(seed)
        self.stats = dict(requests=0)

    def ask(self, session, payload, parse=None, priority=1, hedge=None):
        self.stats['requests'] += 1
        time.sleep(self.delay)
        if payload.get('id_slot') == DIRECTOR_SLOT:
            stuck = self.mode == 'stuck'
            answer = dict(phase='play', orders={f'{s}P': f'Clear lane {s} then push RIGHT.' for s in range(1, 5)},
                          allow_start_seats=[], anomaly='softlock' if stuck else 'none',
                          capture='scene_dump' if stuck else 'none', reason='mock director')
        else:
            plan = 'WAIT' if self.mode == 'stuck' else 'RIGHT_X' if self.mode == 'clone' else self.rng.choice(self.MIX)
            answer = dict(s='play', a=plan)
        reply = dict(choices=[dict(message=dict(content=json.dumps(answer)))])
        info = dict(endpoint='mock', latency_ms=self.delay * 1000, queue_ms=0.0, cached=False)
        return (parse(reply) if parse else reply), info

    def close(self):
        pass


def make_pool(preset, url=None, mock=None):
    if mock:
        return MockVlm(mock)
    sys.path.insert(0, str(HERE))
    from blackbox_pool import VlmEndpointPool
    cfg = PRESETS.get(preset, PRESETS['custom'])
    return VlmEndpointPool([url or cfg['url']], parallel=cfg['parallel'], timeout=8.0, cache_size=0, attempts=2)


def boot_local_server(preset, log_path, server=None, model=None, mmproj=None):
    """Starts tools/qa/vlm_server.py --local with the preset (llama-server inside its Job Object). The caller owns the
    returned process and stops it by its handle; closing its stdin ends the server."""
    cmd = [sys.executable, '-B', str(HERE.parent / 'qa' / 'vlm_server.py'), '--local', '--preset', preset]
    for flag, value in (('--server', server), ('--model', model), ('--mmproj', mmproj)):
        if value:
            cmd += [flag, value]
    log = open(log_path, 'ab')
    return subprocess.Popen(cmd + ['--ttl', '86400'], stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT,
                            creationflags=0x08000000)
