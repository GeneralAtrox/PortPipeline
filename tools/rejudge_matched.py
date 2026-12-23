"""translate_backlog --rejudge: a matched function whose ledger C is the translator's (source "translated", no agent
attempt) is judged again like any other, and a verdict that is not a PASS on a current harness takes it out of
matched, so the ledger says what the judge says today (after a judge change such as the original Xbox's 16-valid rule
and 48-vector draw, 2026-12-20). The statuses are the ones a worker writes (core/job):
  NOVECTORS (too few valid test cases)  skipped, "oracle could not produce N+ valid vectors per set (...)", the
                                        worker's own wording (core/watcher and tools/gap_bracket read it); never
                                        PASS, never FAIL
  FAIL                                  failed, "translated C fails the re-judge: ..."
  NOTRANSLATE                           failed, "the translator no longer translates it: ..."
A PASS, a tester error (NOJUDGE) or a stale harness leaves the row as it was. An agent's or an import's matched C is
never touched: this tool judges the translator's C, not theirs.

Nearest existing: tools/requeue.py - it requeues (status queued, C to matched_stale/) so a job works the function
again; here no job runs, and a translator-only workspace keeps no matched C to re-match from. tools/reprepare_stale.py
judges matched/ADDR.c on a new harness, which these workspaces do not keep.
"""
import time


def apply(o, job, row, before, stale, mv):
    """Demote row's function when the rules above say so; returns what was done ('' for nothing)."""
    addr, verdict = row["addr"], row["verdict"]
    if before.get("status") != "matched" or addr in stale or verdict in ("PASS", "NOJUDGE"):
        return ""
    rec = o.ledger["functions"].get(addr) or {}
    if rec.get("source") != "translated":
        return ""
    when = time.strftime("%Y-%m-%d")
    if verdict == "NOVECTORS":
        status, detail = "skipped", f"oracle could not produce {mv}+ valid vectors per set ({row.get('why')}); re-judged {when}"
    elif verdict == "NOTRANSLATE":
        status, detail = "failed", f"the translator no longer translates it: {row.get('why')}; re-judged {when}"
    else:
        why = "; ".join(str(x) for x in [row.get("summary"), row.get("run_error"), *(row.get("diff") or [])[:1]] if x)
        status, detail = "failed", f"translated C fails the re-judge: {why[:300]}; re-judged {when}"
    with o.lock:
        o.rec(addr)["was_matched"] = rec.get("verdict_detail")
    job.finish(o, addr, status, detail)
    return f"demoted {status}"
