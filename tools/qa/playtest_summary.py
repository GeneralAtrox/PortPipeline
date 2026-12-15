"""One report of an explorer run for the agent that acts on it: what finished, where it stuck,
what faulted, which QA gates failed, and how to replay each proof.
Nearest existing: tools/qa_report.py - writes one QA sweep; it knows nothing of the sessions.

py -3.12 tools/qa/playtest_summary.py RUN_FOLDER   writes SUMMARY.md and summary.json in it
"""
import argparse
import collections
import json
from pathlib import Path


def load(path, default=None):
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return default


def rows(path):
    if not path.is_file():
        return []
    return [json.loads(line) for line in path.read_text(encoding="utf-8").splitlines() if line.strip()]


def collect(out):
    run = load(out / "run.json", {})
    folders = sorted(p for p in out.glob("s*-a*") if p.is_dir()) or [out]
    trouble, faults, proofs = collections.defaultdict(collections.Counter), [], []
    for folder in folders:
        for row in rows(folder / "steps.jsonl"):
            if row["event"] in ("fall", "stall"):
                trouble[row["card"]][row["event"]] += 1
        fault = load(folder / "fault.json")
        if fault:
            faults.append(dict(session=folder.name, reason=fault["reason"],
                               tapes=sorted(p.relative_to(out).as_posix() for p in folder.glob("fault_*.ptrec"))))
        check = load(folder / "verify.json")
        if check:
            proofs.append(dict(tape=(folder / "seed.ptrec").relative_to(out).as_posix(), vi=check["vi"],
                               ok=check["ok"], problems=check["problems"], ram_sha256=check["ram_sha256"]))
    for row in rows(out / "beam.jsonl"):  # a beam's trials, including those that were thrown away
        for trial in row["trials"]:
            if trial["event"] in ("fall", "stall"):
                trouble[row["card"]][trial["event"]] += 1
    qa = []
    for path in sorted(out.rglob("qa_report.json")):
        for scene in load(path, {}).get("scenes", []):
            gates = scene["gates"]
            qa.append(dict(
                scene=scene["scene"], status=scene["status"], report=path.relative_to(out).as_posix(),
                failing={k: g.get("issues", []) for k, g in gates.items() if g["status"] == "FAIL"},
                unmeasured=sorted(k for k, g in gates.items() if g["status"] == "PARTIAL")))
    sessions = run.get("sessions", [])
    broken = {name for name, code in run.get("sweeps", {}).items() if not (out / "qa" / name / "qa_report.json").is_file()}
    return dict(
        run={k: run.get(k) for k in ("mode", "route", "seed", "exe", "model_calls", "cache_hits")},
        sessions=len(sessions), completed=sum(bool(s.get("done")) for s in sessions),
        verified=sum(p["ok"] for p in proofs), progress=sessions, trouble={k: dict(v) for k, v in trouble.items()},
        faults=faults, proofs=proofs, qa=qa, sweeps_without_report=sorted(broken))


def next_actions(s):
    out = []
    bad = [p for p in s["proofs"] if not p["ok"]]
    if bad:
        out.append(f"{len(bad)} tape(s) do not replay: a determinism fault, fix this first ({bad[0]['tape']}).")
    if s["faults"]:
        out.append(f"{len(s['faults'])} session fault(s): replay the fault tape from the start state.")
    gates = sorted({gate for scene in s["qa"] for gate in scene["failing"]})
    if gates:
        named = ", ".join(f"gate {gate}" for gate in gates)
        out.append(f"QA fails {named}. Open the scene's report before changing code.")
    if s["sweeps_without_report"]:
        out.append(f"QA sweep wrote no report for {', '.join(s['sweeps_without_report'])}: see its sweep log.")
    if s["sessions"] and not s["completed"]:
        worst = max(s["trouble"], key=lambda k: sum(s["trouble"][k].values()), default="the first step")
        out.append(f"No session finished the route; most trouble at {worst}: check its goal text and RAM tests.")
    return out or ["Nothing to act on."]


def markdown(s):
    run = s["run"]
    lines = [f"# Playtest summary: {s['completed']} of {s['sessions']} sessions finished, "
             f"{s['verified']} replay without the model", "", "## Act on", ""]
    lines += [f"- {action}" for action in s["next"]]
    lines += ["", "## Sessions", "", "| Session | Profile | Steps | Decisions | Rewinds | Result |", "|---|---|---|---|---|---|"]
    for row in s["progress"]:
        result = row.get("error") or ("finished" if row.get("done") else "not finished")
        lines.append(f"| {row.get('session', row.get('mode', '-'))} | {row.get('profile', '-')} | "
                     f"{row.get('completed', '-')}/{row.get('total', '-')} | {row.get('decisions', '-')} | "
                     f"{row.get('rewinds', '-')} | {result.replace('|', '/')} |")
    if s["trouble"]:
        lines += ["", "## Falls and stalls by step", ""]
        lines += [f"- {card}: " + ", ".join(f"{n} {kind}" for kind, n in sorted(count.items()))
                  for card, count in s["trouble"].items()]
    if s["faults"]:
        lines += ["", "## Faults", ""]
        lines += [f"- {f['session']}: {f['reason']} ({', '.join(f['tapes']) or 'no tape'})" for f in s["faults"]]
    if s["qa"]:
        lines += ["", "## QA scenes", ""]
        for scene in s["qa"]:
            failing = "; ".join(f"gate {gate}: {', '.join(issues)}" for gate, issues in scene["failing"].items())
            lines.append(f"- [{scene['scene']}]({scene['report']}) {scene['status']}. {failing}".rstrip())
    if s["proofs"]:
        lines += ["", "## Proof tapes", "",
                  f"Replay: `{run.get('exe') or 'EXE'} --headless --fixed-clock 1 --replay TAPE "
                  f"--state-load 1:{run.get('seed') or 'START.state'} --frames VI`", ""]
        lines += [f"- [{p['tape']}]({p['tape']}) to VI {p['vi']}: {'matches' if p['ok'] else ', '.join(p['problems'])}"
                  for p in s["proofs"]]
    return "\n".join(lines) + "\n"


def write(out):
    summary = collect(out)
    summary["next"] = next_actions(summary)
    (out / "summary.json").write_text(json.dumps(summary, indent=1), encoding="utf-8")
    (out / "SUMMARY.md").write_text(markdown(summary), encoding="utf-8")
    return out / "SUMMARY.md"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path)
    print(write(parser.parse_args().run.resolve()))


if __name__ == "__main__":
    main()
