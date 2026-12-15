"""Frozen-clock route explorer. Use an OpenAI-compatible LAN or SSH-forwarded endpoint.
Nearest existing: tools/qa_promote.py - promotes existing dumps, without steering.

Run with --route FILE --seed START.state (matching .png) --out NEW_DIR and
--exe N64_RUN [--saves DIR] or --step-ipc PIPE. Replay seed.ptrec with the
same initial --state-load 1:START.state, fixture and final --frames value.
With --exe or --verify-exe a fresh process then replays the tape without the model.
"""
import argparse
import base64
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys
import types

if __package__:
    from .cycle_guard import CycleGuard, is_blank, ram_key, signature, thumbnail
    from .vlm_steer import PROFILES, Move, Pulse, action_key, steer_menu, steer_nav3d
    from .vlm_step import FAILED, FLAGS, NO_WINDOW, PipeStepper, StateStepper, png, quiet_env, rdram, state, tape
else:
    from cycle_guard import CycleGuard, is_blank, ram_key, signature, thumbnail
    from vlm_steer import PROFILES, Move, Pulse, action_key, steer_menu, steer_nav3d
    from vlm_step import FAILED, FLAGS, NO_WINDOW, PipeStepper, StateStepper, png, quiet_env, rdram, state, tape

BLANK_WAITS = 6  # black or flat frames waited out in a row, on a step with no wait_when
TAIL = "The controller moves for a short step. Return only JSON."
MENU_SYSTEM = f"Choose one D-pad direction or wait. Set confirm true to select. {TAIL}"
# The first six sentences are the localizer calibrated in the live 10-session run.
NAV_SYSTEM = (
    "You are a screen space object localizer. Estimate the x coordinates of the goal center and the character "
    "center independently. If goal x is smaller, target is left. If goal x is larger, target is right. Center "
    "only for exact alignment. Do not assume that the character is facing the goal. Where is the goal relative "
    "to the character? Left or right if offset, center if straight ahead, not_visible if offscreen. Is movement "
    f"blocked? Should the character jump now? {TAIL}")
_CLIENTS = {}  # (endpoint, model): one kept-open connection for perceive()


def matches(test, ram):
    """List of alternatives, each a conjunction of RAM field comparisons."""
    if isinstance(test, list):
        return any(matches(t, ram) for t in test)

    def compare(v, spec):
        if isinstance(spec, list):
            return spec[0] <= v <= spec[1]
        if isinstance(spec, dict):
            ops = {"lt": lambda n: v < n, "gt": lambda n: v > n, "in": lambda ns: v in ns}
            return bool(spec) and all(ops[k](n) for k, n in spec.items())
        return v == spec

    return bool(test) and all(compare(ram[k], v) for k, v in test.items())


def position(stuck, ram):
    """The watched values that count as getting somewhere: stuck["height"] is left out, or jumping in place would."""
    return [ram[k] for k in stuck["fields"] if k != stuck.get("height")]


def query(model, screen, goal, menu, note):
    """The chat request for one decision, and its prompt."""
    enum = lambda *values: dict(type="string", enum=values)
    flag = dict(type="boolean")
    if menu:
        props = dict(dir=enum("up", "down", "left", "right", "wait"), confirm=flag)
        system = MENU_SYSTEM
    else:
        props = dict(target=enum("left", "center", "right", "not_visible"), blocked=flag, jump=flag)
        system = NAV_SYSTEM
    prompt = f"{goal} {note}".strip()
    schema = dict(type="object", properties=props, required=list(props), additionalProperties=False)
    image = "data:image/png;base64," + base64.b64encode(screen.read_bytes()).decode()
    content = [dict(type="image_url", image_url=dict(url=image)), dict(type="text", text=prompt)]
    data = dict(model=model, temperature=0, seed=42, max_tokens=48, chat_template_kwargs=dict(enable_thinking=False),
                messages=[dict(role="system", content=system), dict(role="user", content=content)],
                response_format=dict(type="json_schema", json_schema=dict(name="move", strict=True, schema=schema)))
    return data, f"{system} {prompt}"


def parse(reply):
    return json.loads(reply["choices"][0]["message"]["content"])


def perceive(args, screen, goal, menu, note):
    key = args.endpoint, args.model
    if key not in _CLIENTS:
        root = str(Path(__file__).resolve().parents[2])
        if root not in sys.path:
            sys.path.insert(0, root)
        from tools.qa import vlm_workers  # it imports this module, so not at the top
        _CLIENTS[key] = vlm_workers.VlmClientPool([args.endpoint], args.model, slots=1)
    return _CLIENTS[key].ask(screen, goal, menu, note).result(timeout=600)


def load_route(path):
    route = json.loads(path.read_text(encoding="utf-8"))
    if route["schema"] != "phangrade.qa_route.v1":
        raise ValueError("unsupported route")
    return route, {k: (int(addr, 0), fmt) for k, (addr, fmt) in route["watch"].items()}


class ExplorerSession:
    """One attempt at a route on one stepper: prepare() says what to look at, apply() plays the answer."""

    def __init__(self, route, game, screen, out, profile=PROFILES[0]):
        self.route, self.game, self.out, self.profile = route, game, out, profile
        self.screen = screen if screen and screen.is_file() else None
        self.steps = route["steps"]
        self.index = self.i = self.decisions = self.waits = self.retries = self.rewinds = 0
        self.history, self.positions, self.rewound = [], [], False
        self.guard, self.banned, self.blank = CycleGuard(), set(), 0
        self.save()

    @property
    def card(self):
        return self.steps[self.index]

    @property
    def done(self):
        return self.index == len(self.steps)

    def live(self, limit):
        return not self.done and self.decisions < limit

    def mark(self):
        """Checkpoint here, so that restore() comes back to this exact frame."""
        self.game.checkpoint()
        self.saved = self.index, self.screen, len(self.history)

    def save(self):
        self.mark()
        self.retries = 0
        self.guard.progress()

    def restore(self):
        self.game.backtrack()
        self.index, self.screen, length = self.saved
        del self.history[length:]
        self.positions = []
        self.guard.rewind()
        self.banned, self.blank = set(), 0
        self.rewound = True
        self.retries += 1
        self.rewinds += 1

    def prepare(self):
        """What the model must look at for this decision, or None while a transition plays."""
        self.i += 1
        if matches(self.card.get("wait_when"), self.game.ram):
            self.waits += 1
            if self.waits > 16:
                raise RuntimeError("transition did not finish")
            return None
        self.waits = 0
        if self.screen is None:  # no picture since the transition: one neutral frame shows it
            self.screen = self.out / f"{self.i:02}-look.png"
            self.game.step(Move("look", (Pulse(1),)), self.screen)
        menu = self.card["controller"] == "menu"
        thumb = thumbnail(self.screen)
        if not self.card.get("wait_when") and self.blank < BLANK_WAITS and is_blank(thumb):
            self.blank += 1
            return None
        self.blank = 0
        stuck = self.card.get("stuck", self.route["stuck"])
        self.banned = self.guard.observe(signature(thumb, ram_key(self.game.ram, stuck["distance"]),
                                                   (self.card["id"], menu), hud=not menu))
        note = "Rewound — previous move fell/stalled; adjust direction" if self.rewound else ""
        if self.banned:
            note = (note + " Avoid repeating the last actions; they lead back here; try another input").strip()
        goal = f'{self.route["game"]} step {self.index+1}/{len(self.steps)}. {self.card["goal"]}'
        return dict(screen=self.screen, goal=goal, menu=menu, note=note)

    def choose(self, obs, taboo=()):
        if obs is None:  # ten frames, the last apart so only the final wait takes a picture
            return Move("wait", (Pulse(9), Pulse(1)))
        taboo = set(taboo) | self.banned
        if self.card["controller"] == "menu":
            return steer_menu(**obs, history=self.history, taboo=taboo)
        return steer_nav3d(**obs, history=self.history, stuck=self.rewound, profile=self.profile,
                           near=matches(self.card.get("near_when"), self.game.ram),
                           retry=self.retries, taboo=taboo)

    def run(self, move, waiting=False):
        """Play move and judge where it lands. Nothing is kept or undone until commit()."""
        card, before = self.card, self.game.ram
        stuck = card.get("stuck", self.route["stuck"])
        dest = self.out / f"{self.i:02}.png"
        look = (lambda ram: not matches(card.get("wait_when"), ram)) if waiting else True
        took = self.game.step(move, dest, look)
        after = self.game.ram
        positions = [] if waiting else self.positions + [position(stuck, before)]
        recent = positions[-stuck["moves"]:]
        current = position(stuck, after)
        stalled = len(recent) == stuck["moves"] and all(math.dist(p, current) < stuck["distance"] for p in recent)
        gate = card.get("checkpoint_when")
        event = "move"
        if matches(card["fail_when"], after) or (stalled and not matches(card["advance_when"], after)):
            event = "stall" if stalled else "fall"
        elif matches(card["advance_when"], after):
            event = "advance"
        elif matches(gate, after) and (not matches(gate, before) or
                                       (positions and math.dist(positions[-1], current) >= stuck["distance"])):
            event = "checkpoint"
        return dict(card=card["id"], move=move, before=before, after=after, event=event, vi=self.game.vi,
                    screen=dest if took else None, positions=positions, waiting=waiting)

    def commit(self, result):
        card, event = self.card, result["event"]
        self.history.append(result["move"])
        self.positions = list(result["positions"])
        if not result["waiting"]:
            self.guard.record(action_key(result["move"]))
        if event in FAILED:
            self.restore()
            return
        self.screen = result["screen"]
        if event != "move":
            self.positions = []
            self.index += event == "advance"
            self.guard.progress()
            if card.get("checkpoint"):
                self.save()
        elif not result["waiting"] and self.guard.stuck():
            result["cycle"] = True  # deflecting has not helped: back to the checkpoint
            self.restore()

    def log(self, result, info=None):
        row = {k: result[k] for k in ("card", "vi", "before", "after", "move", "event")}
        row.update(i=self.i, decision=None if result["waiting"] else self.decisions, completed=self.index,
                   resume=self.game.vi, profile=self.profile.name, **(info or {}))
        if result.get("cycle"):
            row["cycle"] = True
        with (self.out / "steps.jsonl").open("a", encoding="utf-8") as log:
            print(json.dumps(row), file=log)

    def apply(self, obs=None, info=None):
        move = self.choose(obs)
        if obs is not None:
            self.decisions += 1
            self.rewound = False
        result = self.run(move, waiting=obs is None)
        self.commit(result)
        self.log(result, info)
        return result


def verify_replay(exe, seed, base, saves=None, disc=None, timeout=300):
    """No-model check: a fresh process replays base.ptrec from the start state and must end with
    the guest RAM of base.state, byte for byte. Writes verify.json beside them."""
    end, ram = rdram(base.with_suffix(".state"))
    folder = base.parent / "verify"
    slot = folder / "data/states/slot1.state"
    slot.parent.mkdir(parents=True, exist_ok=True)
    slot.unlink(missing_ok=True)
    cmd = [exe, *FLAGS, "--record", "off", "--data-directory", folder / "data", "--replay",
           base.with_suffix(".ptrec"), "--state-load", f"1:{seed}", "--frames", str(end),
           "--state-save", f"{end}:1", "--log", folder / "replay.log"]
    cmd += ["--save-dir", saves] if saves else ["--volatile"]
    if disc:
        cmd += ["--disc", disc]
    run = subprocess.run(cmd, cwd=Path(exe).parent, env=quiet_env(folder / "tmp"), stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, timeout=timeout, text=True, errors="replace",
                         creationflags=NO_WINDOW)
    problems = [] if run.returncode == 0 else [f"exit {run.returncode}"]
    if "restored VI" not in run.stdout:
        problems.append("start state not loaded")
    if "out of step" in run.stdout:
        problems.append("replay out of step")
    got = rdram(slot) if slot.is_file() else (None, None)
    if got[0] != end:
        problems.append(f"ended at VI {got[0]}, not {end}")
    elif got[1] != ram:
        problems.append("guest RAM differs")
    slot.unlink(missing_ok=True)
    result = dict(ok=not problems, vi=end, ram_sha256=hashlib.sha256(ram).hexdigest(), problems=problems)
    (base.parent / "verify.json").write_text(json.dumps(result, indent=1), encoding="utf-8")
    return result


def explore(a):
    route, watch = load_route(a.route)
    a.out.mkdir(parents=True)
    game = (PipeStepper if a.step_ipc else StateStepper)(a, watch)
    try:
        session = ExplorerSession(route, game, a.seed.with_suffix(".png"), a.out)
        while session.live(a.limit):
            ask = session.prepare()
            obs, info = perceive(a, **ask) if ask else (None, {})
            row = session.apply(obs, info)
            print(session.i, row["vi"], row["move"], row["event"], session.index, row["after"], flush=True)
        game.emit(a.out / "seed")
        print(f"Completed {session.index}/{len(session.steps)} at VI {game.vi}", flush=True)
    finally:
        game.close()
        while _CLIENTS:
            _CLIENTS.popitem()[1].close()
    done = session.done
    exe = getattr(a, "verify_exe", None) or getattr(a, "exe", None)
    if exe:
        check = verify_replay(exe, a.seed, a.out / "seed", getattr(a, "saves", None), getattr(a, "disc", None))
        print("Replay without the model:", "matches" if check["ok"] else check["problems"], flush=True)
        done = done and check["ok"]
    if getattr(a, "run_qa", False):
        run_qa(a, route, session, exe, check if exe else None)
    return done


def run_qa(a, route, session, exe, check):
    """Promote a proven route to a QA scene, sweep it, and write one summary of the run."""
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
    from tools.qa import playtest_summary, vlm_workers
    row = dict(session=0, profile=session.profile.name, completed=session.index, total=len(session.steps),
               decisions=session.decisions, rewinds=session.rewinds, done=session.done)
    sweeps = {}
    if session.done and check and check["ok"]:
        where = types.SimpleNamespace(exe=exe, seed=a.seed, out=a.out, saves=a.saves, disc=a.disc)
        handoff = vlm_workers.Handoff(where, a.game or route["game"])
        row.update(handoff.submit(a.out, 0, check))
        sweeps = handoff.finish()
    run = dict(mode="explore", route=str(a.route), seed=str(a.seed), exe=str(exe or ""), sessions=[row], sweeps=sweeps)
    (a.out / "run.json").write_text(json.dumps(run, indent=1), encoding="utf-8")
    print(playtest_summary.write(a.out), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("route", "seed", "out"):
        parser.add_argument("--" + key, type=Path, required=True)
    backend = parser.add_mutually_exclusive_group(required=True)
    backend.add_argument("--exe", type=Path)
    backend.add_argument("--step-ipc")
    parser.add_argument("--verify-exe", type=Path, help="with --step-ipc: the executable for the replay check")
    parser.add_argument("--saves", type=Path)
    parser.add_argument("--disc", type=Path)
    parser.add_argument("--endpoint", default="http://127.0.0.1:18558/v1/chat/completions")
    parser.add_argument("--model", default="lumine2-en")
    parser.add_argument("--limit", type=int, default=45)
    parser.add_argument("--run-qa", action="store_true", help="then promote, sweep and summarise")
    parser.add_argument("--game", help="QA game id (default: the route's)")
    args = parser.parse_args()
    if args.run_qa and not (args.exe or args.verify_exe):
        parser.error("--run-qa needs --exe or --verify-exe")
    for key, value in vars(args).items():
        if isinstance(value, Path):
            setattr(args, key, value.resolve())
    if args.limit <= 0:
        parser.error("--limit must be positive")
    return 0 if explore(args) else 1


if __name__ == "__main__":
    raise SystemExit(main())
