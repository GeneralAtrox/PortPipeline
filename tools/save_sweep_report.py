"""Aggregate save-sweep coverage and render the engineering handoff.

Nearest existing: tools/run_timing.py - reports one replay without comparing coverage or grouping blockers.
"""
import json
import statistics
from collections import Counter, defaultdict

from save_sweep_png import contact_sheet
from save_sweep_telemetry import compare_donor, novelty, write_json

VERDICTS = ("CRASH", "HANG", "STOP", "FAIL", "VISUAL_BUG", "PASS")


def fmt(value, places=1):
    return "-" if value is None else f"{value:.{places}f}"


def incremental(cases, baseline):
    donors = {row["base"]: row for row in baseline}
    for case in cases:
        compare_donor(case, donors.get(case["base"]))


def aggregate(cases):
    verdicts = Counter(row["verdict"] for row in cases)
    union = sorted({addr for row in cases for addr in row["touched"]})
    new = sorted({addr for row in cases for addr in row.get("new_touched_vs_base", [])})
    summary = {"verdicts": {kind: verdicts[kind] for kind in VERDICTS}, "executed": len(cases),
               "touched_union": union, "touched_union_count": len(union),
               "new_touched_union": new, "new_touched_union_count": len(new),
               "unconverted_shader_count": len({s for row in cases for s in row["unconverted_shaders"]}),
               "tev_compile_errors": sum(row["tev_compile_errors"] for row in cases),
               "skipped_draws": sum(row["skipped_draws"] for row in cases)}
    for col in ("make_ms_p50", "make_ms_p99"):
        values = [row[col] for row in cases if row[col] is not None]
        summary[col + "_median"] = statistics.median(values) if values else None
    return summary


def blockers(rows):
    groups = defaultdict(list)
    for row in rows:
        for addr in row["missing_functions"]:
            groups[f"missing translated function `{addr}`"].append(row["id"])
        for addr in row["missing_rels"]:
            groups[f"unloaded REL section `{addr}`"].append(row["id"])
        for key in row["unconverted_shaders"]:
            groups[f"unconverted shader `{key}`"].append(row["id"])
        if row["stop_kind"] and not row["missing_functions"] and not row["missing_rels"]:
            at = (" `" + row["stop_addr"] + "`") if row["stop_addr"] else ""
            groups[row["stop_kind"] + at].append(row["id"])
    return groups


def cell(value):
    return str(value).replace("|", "\\|").replace("\r", " ").replace("\n", " ")


def storage_cell(row):
    labels = {"exi_dma_bytes": "DMA bytes", "hdd_opens": "HDD opens", "content_opens": "content opens"}
    storage = row.get("storage_io", {"exi_dma_bytes": row.get("exi_dma_bytes")})
    return ", ".join(f"{value:,} {labels[kind]}" for kind, value in storage.items() if value is not None) or "-"


def diversity_lines(summary, cases, dimensions):
    lines = ["", "## Coverage by mutation", "",
             f"**{summary['unique_visual_states']} unique final screens**, "
             f"{summary['duplicate_screens']} exact repeats and "
             f"{summary['near_duplicate_screens']} near repeats. "
             f"{summary['zero_novelty_cases']} repeats added no functions.", "",
             "Counts follow plan order across all attempted mutations, excluding donors and timing reruns. "
             "Exact matches use the final RGB pixel hash. Near matches have a different hash and a mean "
             f"absolute RGB difference of at most {summary['near_rgb_l1_threshold']:g}/255 on a 16×12 grid. "
             "Missing final frames contribute no visual state.", "",
             "| # | Case | Features | Added functions | Cumulative functions | Unique screens | Nearest earlier case | RGB L1 | Flags |",
             "| ---: | --- | --- | ---: | ---: | ---: | --- | ---: | --- |"]
    for point, case in zip(summary["coverage_curve"], cases, strict=True):
        flags = []
        if not case["final_frame"].get("pixel_sha256"):
            flags.append("no final frame")
        if point["duplicate_screen"]:
            flags.append("duplicate")
        elif point["near_duplicate_screen"]:
            flags.append("near duplicate")
        if point["zero_new_functions"]:
            flags.append("zero novelty" if point["zero_novelty"] else "no new functions")
        features = ", ".join(f"{key}={case['dimensions'][key]}" for key in dimensions[1:])
        lines.append(f"| {point['index']} | {point['id']} | {cell(features) or '-'} | {point['marginal_functions']} | "
                     f"{point['cumulative_functions']} | {point['cumulative_visual_states']} | "
                     f"{point['nearest_screen'] or '-'} | {fmt(point['rgb_l1'], 2)} | {', '.join(flags) or '-'} |")
    return lines


def report(out, data):
    baselines, cases = data["baselines"], data["cases"]
    rows = sorted(baselines + cases, key=lambda r: (VERDICTS.index(r["verdict"]), r["id"]))
    counts = data["aggregate"]["verdicts"]
    planned = data["planned_mutations"]
    lines = [f"# {data['game_name']} save sweep", "", f"Status **{data['status']}**",
             f"Donors checked in-game **{len(baselines)} / {data['planned_baselines']}**. "
             f"Mutations executed **{len(cases)} / {planned}**.", "",
             " | ".join(f"{counts[v]} {v}" for v in reversed(VERDICTS)), "",
             f"{data['aggregate']['touched_union_count']} translated functions touched across the mutations. "
             f"{data['aggregate']['new_touched_union_count']} were new relative to each case's donor.", ""]
    if plan := data.get("diverse_plan"):
        covered, legal = plan["covered"], plan["legal"]
        lines += [f"Generated plan (seed {plan['seed']}) covers **{covered['primary']}/{legal['primary']}** "
                  f"primary values, **{covered['values']}/{legal['values']}** secondary values and "
                  f"**{covered['pairs']}/{legal['pairs']}** legal secondary pairs.", ""]
    if data.get("perf_mode") == "parallel_contended":
        lines += ["Parallel sweep timings include contention and rank cases for the serial timing pass.", ""]
    lines += ["| Case | Scene | Verdict | Storage I/O | Nonblack | Audio active (%) | make p50 / p99 ms | New functions | Proof |",
             "| --- | --- | --- | ---: | ---: | ---: | ---: | ---: | --- |"]
    for row in rows:
        frame_label = "frame" if row["final_frame"].get("pixel_sha256") else "earlier frame"
        evidence = f"[{frame_label}]({row['proof_png']})" if row["proof_png"] else "-"
        p99 = fmt(row["make_ms_p99"], 2) + (" PERF_WARN" if row["perf_warning"] and row.get("perf_mode") == "serial" else "")
        label = row["id"]
        if row["run_log"]:
            label = f"[{label}]({row['run_log']})"
        scene = cell(row["field"]) if row["field"] is not None else "-"
        lines.append(f"| {label} | {scene} | {row['verdict']} | {storage_cell(row)} | "
                     f"{fmt(row['not_black_pct'])} | {fmt(row.get('audio_not_silent_pct'))} | "
                     f"{fmt(row['make_ms_p50'], 2)} / {p99} | {row.get('new_touched_count', '-')} | {evidence} |")
    for row in rows:
        if row["reasons"]:
            lines.append(f"\n- **{row['id']}** {'. '.join(row['reasons'])}")
    groups = blockers(rows)
    if groups:
        lines += ["", "## Repeated blockers", ""]
        lines += [f"- {key} in {', '.join(ids)}" for key, ids in sorted(groups.items())]
    if cases:
        lines += diversity_lines(data["aggregate"], cases, (plan or {}).get("dimensions", []))
    groups = Counter(addr for r in cases for addr in set(r.get("new_touched_vs_base", [])))
    if groups:
        lines += ["", "## New translated coverage", "",
                  "Most frequently reached addresses missing from the corresponding donor trace.", ""]
        lines += [f"- `{addr}` in {count} mutation runs" for addr, count in groups.most_common(10)]
    slow = sorted((row for row in cases if row["make_ms_p99"] is not None), key=lambda r: -r["make_ms_p99"])[:5]
    if slow:
        lines += ["", "## Slowest replay scenes", ""]
        lines += [f"- {row['id']} ({row['field']}) measured {row['make_ms_p99']:.2f} ms at p99." for row in slow]
    if timings := data.get("serial_timings"):
        lines += ["", "## Serial timing (one worker, normal priority)", "",
                  "| Case | make p50 (ms) | make p99 (ms) | Samples | Verdict |",
                  "| --- | ---: | ---: | ---: | --- |"]
        for row in timings:
            p99 = fmt(row["make_ms_p99"], 2) + (" PERF_WARN" if row["perf_warning"] else "")
            label = f"[{row['id']}]({row['run_log']})" if row["run_log"] else row["id"]
            lines.append(f"| {label} | {fmt(row['make_ms_p50'], 2)} | {p99} | "
                         f"{row.get('make_ms_frame_count', '-')} | {row['verdict']} |")
    if data.get("review_notes"):
        lines += ["", "## Pilot observations", ""]
        lines += [f"- {item}" for item in data["review_notes"]]
    lines += ["", "The verdict table compares each case with its donor. Replays ran headlessly with a fixed clock.",
              "", "[Coverage JSON](coverage.json) | [Contact sheet](contact_sheet.png)", ""]
    (out / "REPORT.md").write_text("\n".join(lines), encoding="utf-8")
    contact_sheet(out, baselines + cases)


def publish(out, metadata, baselines, cases, status):
    incremental(cases, baselines)
    for row in baselines + cases:
        row["missing_function_count"] = len(row["missing_functions"])
        row["missing_rel_count"] = len(row["missing_rels"])
    data = {**metadata, "baselines": baselines, "cases": cases, "status": status,
            "aggregate": aggregate(cases), "baseline_aggregate": aggregate(baselines)}
    data["aggregate"].update(novelty(out, cases))
    report(out, data)
    write_json(out / "coverage.json", data)
    return data


def load_results(out):
    return json.loads((out / "coverage.json").read_text(encoding="utf-8"))


def republish(out):
    data = load_results(out)
    baselines, cases = data.pop("baselines"), data.pop("cases")
    status = data.pop("status")
    incremental(cases, baselines)
    if status == "PASS" and any(row["verdict"] != "PASS" for row in cases):
        status = "SWEEP_FAILED"
    return publish(out, data, baselines, cases, status)
