"""Many headless explorers sharing one local VLM server.
Nearest existing: tools/qa/vlm_explore.py - one session, one model request at a time.

--mode fanout: independent sessions, one steering profile each; every completed route is
replayed without the model, promoted to a QA scene and swept.
--mode beam: the sessions stay at one shared position; each tries its profile's move from
there, and the best result becomes everyone's position.

Each session is its own port process behind its own step pipe, with its own data, save and
temp folders. A process is only ever stopped through the handle that started it.
"""
import argparse
import concurrent.futures as futures
import json
import math
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.qa import playtest_summary, vlm_explore as explore  # noqa: E402
from tools.qa.vlm_step import FAILED  # noqa: E402
from tools.qa.vlm_steer import PROFILES  # noqa: E402
from tools.qa.vlm_workers import Handoff, ManagedPipeWorker, VlmClientPool  # noqa: E402


def fanout_session(a, route, watch, pool, handoff, slot):
    profile = PROFILES[slot % len(PROFILES)]
    for attempt in range(a.attempts):
        out = a.out / f"s{slot:02}-a{attempt}"
        out.mkdir()
        row = dict(session=slot, attempt=attempt, profile=profile.name)
        worker, ok = None, False
        try:
            worker = ManagedPipeWorker(a, slot, attempt, watch, out)
            session = explore.ExplorerSession(route, worker.game, a.seed.with_suffix(".png"), out, profile)
            while session.live(a.limit):
                ask = session.prepare()
                obs, info = None, {}
                if ask:
                    priority = session.decisions, len(session.steps) - session.index
                    obs, info = pool.ask(**ask, priority=priority).result(timeout=600)
                session.apply(obs, info)
            row.update(completed=session.index, total=len(session.steps), decisions=session.decisions,
                       rewinds=session.rewinds, vi=worker.game.vi, done=session.done)
            if session.done:
                worker.game.emit(out / "seed")
                row.update(handoff.submit(out, slot))
            ok = True
        except Exception as error:
            row["error"] = repr(error)
            if worker:
                worker.fault(error)
        finally:
            if worker:
                worker.close(ok)
        print(json.dumps(row), flush=True)
        if ok:
            break
    return row


def run_fanout(a, route, watch, pool, handoff):
    with futures.ThreadPoolExecutor(a.sessions) as threads:
        return list(threads.map(lambda k: fanout_session(a, route, watch, pool, handoff, k), range(a.sessions)))


def rank(route, card, result, slot):
    """Larger is better: the next step, then a checkpoint, then real movement, then the plainer profile."""
    stuck = card.get("stuck", route["stuck"])
    moved = math.dist(*(explore.position(stuck, result[when]) for when in ("before", "after")))
    return result["event"] == "advance", result["event"] == "checkpoint", moved >= stuck["distance"], -slot


class Beam:
    """Sessions that share one position. Between decisions every process is checkpointed there."""

    def __init__(self, a, route, watch, pool, threads):
        self.a, self.route, self.pool, self.threads = a, route, pool, threads
        self.watch, self.taboo, self.retries, self.log = watch, set(), 0, a.out / "beam.jsonl"
        self.members = {}  # slot -> (worker, session)
        for slot, member in zip(range(a.sessions), threads.map(self._start, range(a.sessions))):
            if member:
                self.members[slot] = member

    def _start(self, slot):
        out = self.a.out / f"s{slot:02}-a0"
        out.mkdir()
        try:
            worker = ManagedPipeWorker(self.a, slot, 0, self.watch, out)
            screen = self.a.seed.with_suffix(".png")
            return worker, explore.ExplorerSession(self.route, worker.game, screen, out, PROFILES[slot % len(PROFILES)])
        except Exception as error:
            print(f"session {slot} did not start: {error!r}", flush=True)

    def drop(self, slot, error):
        worker, _ = self.members.pop(slot)
        worker.fault(error)
        worker.close(False)
        print(f"session {slot} dropped: {error!r}", flush=True)

    def each(self, work, slots=None):
        """work(slot, session) on those members in parallel; a member that raises is dropped."""
        jobs = {slot: self.threads.submit(work, slot, self.members[slot][1])
                for slot in (list(self.members) if slots is None else slots)}
        done = {}
        for slot, job in jobs.items():
            try:
                done[slot] = job.result()
            except Exception as error:
                self.drop(slot, error)
        if not self.members:
            raise RuntimeError("no session left")
        return done

    @property
    def lead(self):
        return self.members[min(self.members)][1]

    def promote(self, result, ran, winner):
        """Bring every other session to the winner's position, without pictures, and prove it."""
        def follow(slot, session):
            if slot != winner:
                if slot in ran:
                    session.game.backtrack()
                session.game.step(result["move"], None, look=False)
                if session.game.vi != result["vi"] or session.game.ram != result["after"]:
                    raise RuntimeError(f"diverged from session {winner} at VI {session.game.vi}")
        self.each(follow)

        def keep(slot, session):
            session.decisions += not result["waiting"]
            session.rewound = False
            session.commit(result)
            session.save()
        self.each(keep)

    def decide(self):
        """One decision (or one wait) for the whole beam. False when out of retries."""
        before = self.lead.game.vi
        asks = self.each(lambda slot, session: session.prepare())
        if self.lead.game.vi != before:  # it took a look frame: that is now the shared position
            self.each(lambda slot, session: session.mark())
        lead = min(self.members)
        ask, obs, info = asks[lead], None, {}
        if ask:
            priority = self.lead.decisions, len(self.lead.steps) - self.lead.index
            obs, info = self.pool.ask(**ask, priority=priority).result(timeout=600)
        card = self.lead.card
        if obs is None:
            slots = {lead: self.lead.choose(None)}
        else:  # one trial per distinct move, on the plainest profile that wants it
            moves, slots = {}, {}
            for slot, (_, session) in sorted(self.members.items()):
                move = session.choose(obs, self.taboo)
                if moves.setdefault(move.pulses, slot) == slot:
                    slots[slot] = move
        results = self.each(lambda slot, session: session.run(slots[slot], waiting=obs is None), list(slots))
        good = {slot: r for slot, r in results.items() if obs is None or r["event"] not in FAILED}
        winner = max(good, key=lambda s: rank(self.route, card, good[s], s)) if good else None
        self.taboo.update(r["move"].pulses for r in results.values() if r["event"] in FAILED and obs is not None)
        with self.log.open("a", encoding="utf-8") as log:
            print(json.dumps(dict(i=self.lead.i, card=card["id"], winner=winner, trials=[
                dict(session=s, event=r["event"], move=r["move"], vi=r["vi"]) for s, r in results.items()])), file=log)
        if winner is None:
            self.retries += 1

            def back(slot, session):
                session.decisions += 1
                session.restore()
            self.each(back)
            return self.retries <= self.a.retries
        self.retries, self.taboo = 0, set()
        self.promote(good[winner], set(results), winner)
        self.lead.log(good[winner], info)
        return True

    def close(self):
        for worker, _ in self.members.values():
            worker.close(True)


def run_beam(a, route, watch, pool, handoff, threads):
    beam = Beam(a, route, watch, pool, threads)
    row = dict(mode="beam")
    try:
        if not beam.members:
            raise RuntimeError("no session started")
        while beam.lead.live(a.limit) and beam.decide():
            print(beam.lead.i, beam.lead.game.vi, beam.lead.index, len(beam.members), flush=True)
        lead = beam.lead
        row.update(completed=lead.index, total=len(lead.steps), decisions=lead.decisions,
                   rewinds=lead.rewinds, vi=lead.game.vi, done=lead.done)
        if lead.done:
            lead.game.emit(lead.out / "seed")
            row.update(handoff.submit(lead.out, min(beam.members)))
    except Exception as error:
        row["error"] = repr(error)
    finally:
        beam.close()
    print(json.dumps(row), flush=True)
    return [row]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("route", "seed", "out", "exe"):
        parser.add_argument("--" + key, type=Path, required=True)
    parser.add_argument("--mode", choices=("fanout", "beam"), default="fanout")
    parser.add_argument("--sessions", type=int, default=10)
    parser.add_argument("--saves", type=Path)
    parser.add_argument("--disc", type=Path)
    parser.add_argument("--endpoint", action="append", help="repeat for more servers")
    parser.add_argument("--model", default="lumine2-en")
    parser.add_argument("--slots", type=int, default=3, help="each server's --parallel; one more request waits there")
    parser.add_argument("--limit", type=int, default=45, help="decisions per session")
    parser.add_argument("--attempts", type=int, default=2, help="fanout: tries after a fault")
    parser.add_argument("--retries", type=int, default=4, help="beam: failed decisions in a row")
    parser.add_argument("--game", help="QA game id (default: the route's)")
    parser.add_argument("--no-sweep", action="store_true", help="promote but do not run qa_sweep")
    a = parser.parse_args()
    for key, value in vars(a).items():
        if isinstance(value, Path):
            setattr(a, key, value.resolve())
    if min(a.sessions, a.slots, a.limit, a.attempts) <= 0:
        parser.error("counts must be positive")
    route, watch = explore.load_route(a.route)
    a.out.mkdir(parents=True)
    pool = VlmClientPool(a.endpoint or ["http://127.0.0.1:18558/v1/chat/completions"], a.model, a.slots)
    handoff = Handoff(a, a.game or route["game"], sweep=not a.no_sweep)
    try:
        if a.mode == "fanout":
            rows = run_fanout(a, route, watch, pool, handoff)
        else:
            with futures.ThreadPoolExecutor(a.sessions) as threads:
                rows = run_beam(a, route, watch, pool, handoff, threads)
        sweeps = handoff.finish()
    finally:
        pool.close()
    summary = dict(mode=a.mode, route=str(a.route), seed=str(a.seed), exe=str(a.exe), sessions=rows,
                   sweeps=sweeps, model_calls=pool.calls, cache_hits=pool.hits)
    (a.out / "run.json").write_text(json.dumps(summary, indent=1), encoding="utf-8")
    print(json.dumps({k: summary[k] for k in ("sweeps", "model_calls", "cache_hits")}), flush=True)
    print(playtest_summary.write(a.out), flush=True)
    return 0 if any(r.get("done") and r.get("verified") for r in rows) else 1


if __name__ == "__main__":
    raise SystemExit(main())
