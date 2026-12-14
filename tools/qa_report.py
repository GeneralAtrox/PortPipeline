"""Write a navigable record of each gate, including incomplete observations.

Nearest existing: tools/scorecard.py - aggregates job usage, not scene evidence.
"""
import json
from pathlib import Path


def write(out, rows):
    status = ("FAIL" if any(r["status"] == "FAIL" for r in rows)
              else "SKIP" if all(r["status"] == "SKIP" for r in rows)
              else "PARTIAL" if any(r["status"] != "PASS" for r in rows) else "PASS")
    counts = {s: sum(r["status"] == s for r in rows) for s in ("PASS", "FAIL", "PARTIAL", "SKIP")}
    report = dict(status=status, counts=counts, scenes=rows)
    (out / "qa_report.json").write_text(json.dumps(report, indent=2, allow_nan=False) + "\n",
                                        encoding="utf-8")
    lines = [f"# QA sweep \u00b7 {status}", "", "[Machine-readable report](qa_report.json)", ""]
    lines += [" \u00b7 ".join(f"{n} {s}" for s, n in counts.items()), "",
              "PARTIAL means a reference or measurement was unavailable. N/A marks a scene exemption.", ""]
    for row in rows:
        folder = row["evidence"]
        lines += [f"## {row['game']} / {row['scene']} \u00b7 {row['status']}", "",
                  f"[Evidence]({folder}/)"]
        for name in ("capture/run.log", "capture/command.json", "capture/mix.pcm", "capture/mix.wav"):
            if (out / folder / name).is_file():
                lines.append(f"[{Path(name).name}]({folder}/{name})")
        for shot in (out / folder / "capture/shots").glob("frame_*.png"):
            if shot.stem[6:].isdigit() and int(shot.stem[6:]) == row["frame"]:
                lines.append(f"[Frame {row['frame']}]({folder}/capture/shots/{shot.name})")
        for pair in ("net", "boundary"):
            for seat in ("host", "guest"):
                log = f"{folder}/{pair}/{seat}/run.log"
                if (out / log).is_file():
                    lines.append(f"[{pair} {seat}]({log})")
        lines += ["", "| Gate | Result | Metrics and findings |", "|---|---|---|"]
        for gate, item in row["gates"].items():
            details = " ".join(item.get("issues", []) + item.get("missing", []))
            metrics = json.dumps(item.get("metrics", {}), ensure_ascii=False)
            detail = f"{details} `{metrics}`" if metrics != "{}" else details
            value = detail.replace("|", "\\|").replace("\n", " ")
            lines.append(f"| {gate} | {item['status']} | {value} |")
        lines.append("")
    (out / "QA_REPORT.md").write_text("\n".join(lines), encoding="utf-8")
    return status
