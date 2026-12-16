"""A live local agent session: 1-4 player agents and a 5th Director play a running port through its agent pipe.
Nearest existing: tools/blackbox/blackbox_coop.py - a co-op team on a stepped or windowed game from boot with one
joint request per round; this attaches to a game already running at full speed (started from the game's Tools menu,
or by hand), takes over at the menu or mid-game, gives each seat its own sticky slot and lease, and goes quiet the
instant the game says PAUSED.

  py -3.12 tools/blackbox/local_agent_session.py --attach-pid PID [--players N] [--director 1] [--game DynamiteCop]
      [--preset rtx5080-6slot] [--url http://127.0.0.1:11568] [--model-id lumine2-en]
      [--mock scripted|stuck|clone] [--duration S] [--log-dir DIR]
Writes <data dir>/logs/agent_session.jsonl (one line per event) and agent_telemetry.json (each second).
"""
import argparse
import atexit
import json
import os
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from PIL import Image  # noqa: E402

import cycle_guard  # noqa: E402
from coop_director import HUD_ACTIVE_PCT, HUD_ROWS  # noqa: E402
from local_agent_ipc import (F_ACTIVE, F_DIRECTOR, F_PAUSED, F_TRIPPED, AgentPipe, PipeRefused, flags_text,  # noqa: E402
                             jpeg_url, pipe_name, write_atomic)
from local_bootstrap import MenuDriver, classify_live  # noqa: E402
from local_director import DirectorAgent, parse as parse_director  # noqa: E402
from local_player import PlayerAgent, load_guide, parse as parse_player  # noqa: E402
from local_scheduler import SlotScheduler, make_pool  # noqa: E402

SEATS = ('1P', '2P', '3P', '4P')
TELEMETRY_S = 1.0
LOOP_S = 0.016


def arguments(argv):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--attach-pid', type=int, required=True)
    ap.add_argument('--pipe')
    ap.add_argument('--preset', default='rtx5080-6slot')
    ap.add_argument('--url')
    ap.add_argument('--model-id', default='lumine2-en')
    ap.add_argument('--game')
    ap.add_argument('--players', type=int, help='ignored: the game says how many (its Tools menu)')
    ap.add_argument('--director', type=int, help='ignored: the game says (its Tools menu)')
    ap.add_argument('--director-interval', type=float, default=6.0)
    ap.add_argument('--mock', choices=['scripted', 'stuck', 'clone'])
    ap.add_argument('--duration', type=float, default=0.0, help='seconds, 0: until the game stops the session')
    ap.add_argument('--log-dir')
    return ap.parse_args(argv)


class Session:
    def __init__(self, a):
        self.a = a
        self.pipe = AgentPipe(a.pipe or pipe_name(a.attach_pid), wait_s=10.0)
        self.info = self.pipe.hello(info=dict(worker='local_agent_session', pid=os.getpid()))
        self.logs = Path(a.log_dir or self.info.get('data_dir') or '.') / 'logs'
        self.logs.mkdir(parents=True, exist_ok=True)
        self.log = open(self.logs / 'agent_session.jsonl', 'a', encoding='utf-8')
        game = a.game or self.info.get('game')
        self.guide, md = load_guide(game, self.info.get('console'))
        self.pool = make_pool(a.preset, a.url, a.mock)
        n = max(1, (self.pipe.flags >> 4) & 0xF)
        self.sched = SlotScheduler(self.pool, n)
        self.seats = [PlayerAgent(s, self.guide, a.model_id) for s in range(4)]
        self.director = DirectorAgent(self.guide, md, n, a.model_id, a.director_interval)
        self.menu = MenuDriver(n)
        self.frame, self.thumb, self.urls = None, None, {}
        self.tele, self.tele_at = {}, 0.0
        self.phase, self.playing, self.paused = None, False, False
        self.beat_end = [0.0] * 4
        self.allow_start, self.stalled = set(), False
        self.captures = self.hud_live = 0
        self.detail = 'starting'
        self.event('attach', info=self.info, game=game, mock=a.mock, guide=bool(md))
        self.pipe.heartbeat(lambda: self.detail)
        atexit.register(self.close)

    def event(self, kind, **kw):
        line = dict(t=round(time.time(), 3), vb=self.pipe.vblank, kind=kind, **kw)
        self.log.write(json.dumps(line, separators=(',', ':')) + '\n')
        self.log.flush()

    def image(self, size, quality):
        key = (size, quality)
        if key not in self.urls and self.frame:
            w, h, _, rgb = self.frame
            self.urls[key] = jpeg_url(rgb, w, h, size, quality)
        return self.urls.get(key)

    def look(self):
        got = self.pipe.get_frame(self.frame[2] if self.frame else 0)
        if not got:
            return False
        w, h, fid, rgb = got
        thumb = cycle_guard.thumb(Image.frombytes('RGB', (w, h), rgb))
        prev, self.frame, self.urls = self.thumb, got, {}
        self.thumb = thumb
        hud = prev is not None and cycle_guard.changed_pct(prev[:HUD_ROWS], thumb[:HUD_ROWS]) > HUD_ACTIVE_PCT
        self.stalled = prev is not None and cycle_guard.changed_pct(prev, thumb) < cycle_guard.STALL_PCT
        self.director.observe(thumb, hud, cycle_guard.changed_pct)
        cut = prev is not None and cycle_guard.transition(prev, thumb, self.phase)
        if cut:
            for p in self.seats:
                p.reflex()
        self.hud_live = 1 if hud else 0
        return True

    def telemetry(self, now):
        if now - self.tele_at < TELEMETRY_S:
            return
        self.tele_at = now
        self.tele = self.pipe.get_telemetry()
        snap = dict(self.tele, state=flags_text(self.pipe.flags), p95_ms=round(self.sched.p95() * 1000),
                    requests=self.sched.stats['sent'], captures=self.captures)
        write_atomic(self.logs / 'agent_telemetry.json', json.dumps(snap))
        request = self.logs / 'agent_capture_request.json'
        if request.is_file():   # local_agent_ipc.py --capture, while this worker holds the pipe
            ask = json.loads(request.read_text(encoding='utf-8'))
            request.unlink()
            self.capture(ask.get('kind', 'scene_dump'), ask.get('reason', 'cli'))
        want = self.director.capture_wanted(None, self.tele, now)   # the freeze gate, model or not
        if want:
            self.capture(*want)

    def capture(self, kind, reason):
        out = self.pipe.capture(kind, reason)
        self.captures += bool(out)
        self.event('capture', capture=kind, reason=reason, reply=out)

    def classify(self):
        scenes = [p.scene for p in self.seats[:self.sched.players] if p.scene]
        vote = max(set(scenes), key=scenes.count) if scenes else None
        phase = classify_live(self.frame[3] if self.frame else b'', self.tele, self.hud_live, vote)
        if self.playing and phase in ('menu', 'intro') and vote != phase:
            phase = 'play'         # a dark corridor or a fade in play is not the title screen
        if phase != self.phase:
            self.event('phase', phase=phase, was=self.phase)
            self.phase = phase
            self.playing = self.playing or phase == 'play'
        return phase

    def players_step(self, now, phase):
        pads, allowed = {}, set(self.allow_start)
        if phase != 'play':      # 1P taps through menus; 2P..NP join on select. Slot 0 still tags the scene.
            pads.update(self.menu.plan(phase, now))
            tagger = [0] if 0 in self.sched.due(now) else []
        else:
            pads.update(self.menu.plan('play', now, allowed))
            self.allow_start.clear()
            tagger = self.sched.due(now)
        for s in tagger:
            url = self.image((256, 192), 80)
            if url:
                self.sched.submit(s, self.seats[s].payload(url, phase), parse_player)
        for s in range(self.sched.players):
            res = self.sched.take(s)
            if res and 'value' in res:
                plan = self.seats[s].accept(res['value'], phase, s in allowed, self.stalled)
                self.event('plan', seat=SEATS[s], plan=plan, ms=round(res['info'].get('latency_ms', 0)))
            elif res and 'error' in res:
                self.event('vlm_error', seat=SEATS[s], error=res['error'])
            if phase == 'play' and s not in pads and now >= self.beat_end[s]:
                beat = self.seats[s].next_beat()
                if beat:
                    pads[s] = beat
        for s, (_, hold) in pads.items():
            self.beat_end[s] = now + hold / 60.0
        if pads:
            self.pipe.set_pads(pads)

    def director_step(self, now, phase):
        if not self.pipe.flags & F_DIRECTOR:
            return
        prompts = bool(self.allow_start)
        if 4 not in self.sched.inflight and self.director.wake(now, self.tele, prompts):
            url = self.image((320, 180), 85)
            if url:
                seats = [f"{SEATS[s]}:{' | '.join(p for p, _ in self.seats[s].recent)}" for s in range(self.sched.players)]
                if self.sched.submit(4, self.director.payload(url, self.tele, seats), parse_director):
                    self.director.last_wake = now
        res = self.sched.take(4)
        if not res or 'value' not in res:
            return
        answer = self.director.accept(res['value'], now)
        for seat, order in answer['orders'].items():
            self.seats[SEATS.index(seat)].order = order
        self.allow_start |= {SEATS.index(s) for s in answer['allow_start_seats']}
        self.event('director', **answer, ms=round(res['info'].get('latency_ms', 0)))
        want = self.director.capture_wanted(answer, self.tele, now)
        if want:
            self.capture(*want)

    def run(self):
        end = time.monotonic() + self.a.duration if self.a.duration else None
        while end is None or time.monotonic() < end:
            flags, now = self.pipe.flags, time.monotonic()
            if not flags & (F_ACTIVE | F_PAUSED):
                self.event('stopped', state=flags_text(flags))
                return 0
            paused = bool(flags & F_PAUSED)
            if paused != self.paused:
                self.paused = paused
                self.sched.pause(paused)
                self.event('paused' if paused else 'resumed', human=bool(flags & F_TRIPPED))
            n = max(1, (flags >> 4) & 0xF)
            if n != self.sched.players:
                self.sched.set_players(n)
                self.menu.players = self.director.players = n
                self.event('players', n=n)
            if paused:
                self.detail = 'paused (human)' if flags & F_TRIPPED else 'paused'
                time.sleep(0.1)
                self.pipe.ping(self.detail)     # keeps flags fresh; no frame, no model request
                continue
            self.look()
            self.telemetry(now)
            phase = self.classify()
            self.players_step(now, phase)
            self.director_step(now, phase)
            d = '+D' if flags & F_DIRECTOR else ''
            self.detail = f"{n}P{d} {phase} {round(self.sched.p95() * 1000)} ms"
            time.sleep(LOOP_S)
        return 0

    def close(self):
        if not self.pipe.fh:
            return
        self.event('summary', requests=self.sched.stats, p95_ms=round(self.sched.p95() * 1000),
                   director_p95_ms=round(self.sched.p95([4]) * 1000), captures=self.captures)
        self.pipe.detach()
        self.pipe.close()
        self.sched.close()
        self.log.close()


def main(argv=None):
    a = arguments(argv)
    try:
        session = Session(a)
    except (ConnectionError, PipeRefused) as e:
        print(f'local agent session: {e}', file=sys.stderr)
        return 2
    try:
        return session.run()
    except (ConnectionError, OSError) as e:
        print(f'local agent session: the game went away ({e})', file=sys.stderr)
        return 0
    finally:
        session.close()


if __name__ == '__main__':
    sys.exit(main())
