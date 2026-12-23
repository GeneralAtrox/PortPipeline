"use strict";
// Game Monitor: the Performance page. Pick a game and a test, one Run test button, a progress line, then the result in plain words,
// a small history chart, what changed since last time and the top functions with a copyable work order (gm_perftest.py).
// Nearest existing: timing.js and run.js (the 60 fps step's build line and run button); this page keeps a history across builds.

S.pf = {gid: "", test: "", d: null};

async function perfLoad() {
  S.pf.d = await api(`/api/perf?gid=${encodeURIComponent(S.pf.gid)}&test=${encodeURIComponent(S.pf.test)}`);
  const gs = S.pf.d.games;
  if (!S.pf.gid && gs.length) { S.pf.gid = gs[0].id; S.pf.test = (gs[0].tests.find(t => t.name === S.id) || gs[0].tests[0]).name; return perfLoad(); }  // #/perf/<test> opens that test
}
const loadPagePf = loadPage;
loadPage = async function () { if (S.view === "perf") { await perfLoad(); draw(); } return loadPagePf(); };
setInterval(async () => { if (S.view === "perf" && !S.dlg && S.pf.d && S.pf.d.running) { await perfLoad(); draw(); } }, 4000);

const ms = v => (v == null ? "?" : (+v).toFixed(2)) + " ms";

function perfChart(h, bar) {
  if (h.length < 1) return `<div class="mu">The chart starts after the first run.</div>`;
  const W = 560, H = 150, L = 36, top = Math.max(bar * 1.15, ...h.map(r => r.p99_ms)), x = i => L + (h.length < 2 ? (W - L) / 2 : i * (W - L - 10) / (h.length - 1)), y = v => H - 18 - (v / top) * (H - 30);
  const line = (k, c) => `<polyline fill="none" stroke="${c}" stroke-width="2" points="${h.map((r, i) => x(i) + "," + y(r[k])).join(" ")}"/>`
    + h.map((r, i) => `<circle cx="${x(i)}" cy="${y(r[k])}" r="4" fill="${c}"><title>${esc(r.when)}  kit ${esc(r.kit)}  ${k === "p99_ms" ? "p99" : "typical"} ${ms(r[k])}${r.label ? "  " + esc(r.label) : ""}</title></circle>`).join("");
  return `<svg width="${W}" height="${H}" role="img" aria-label="history of frame times">
    <line x1="${L}" x2="${W}" y1="${y(bar)}" y2="${y(bar)}" stroke="#c0392b" stroke-dasharray="5 4"/><text x="0" y="${y(bar) + 4}" font-size="11" fill="#c0392b">${bar}</text>
    <text x="0" y="${H - 14}" font-size="11">0</text>${line("p99_ms", "#e67e22")}${line("p50_ms", "#2e86c1")}</svg>
    <div class="mu"><span style="color:#e67e22">&#9632;</span> slowest 1 in 100 frames (p99) &nbsp; <span style="color:#2e86c1">&#9632;</span> typical frame &nbsp; <span style="color:#c0392b">- - -</span> the limit. Point at a dot for its date and kit version.</div>`;
}

function perfVerdict(r) {
  if (!r.valid) return `<div class="fail"><b>Not valid:</b> ${esc(r.why_not_valid)}</div>`;
  const pass = r.verdict === "pass", by = Math.abs(r.margin_ms).toFixed(1);
  return `<div class="${pass ? "okbar" : "fail"}" style="font-size:1.15em"><b>${pass ? "Passes" : "Fails"} the ${r.bar_ms} ms limit</b>: the slowest 1 in 100 frames take ${ms(r.p99_ms)},
    ${by} ms ${pass ? "under" : "over"} the limit. A typical frame takes ${ms(r.p50_ms)}.</div>
    <div class="mu">${r.over_bar} frame${r.over_bar === 1 ? "" : "s"} over the limit (${r.late_per_1000} per 1,000). Slowest frame ${ms(r.worst.ms)} at tick ${r.worst.tick}: ${esc(r.worst.cause)}.
    Measured ${esc(r.when)} on ${esc(r.machine)}; the three runs differed by up to ${ms(r.spread.p99_ms)}.</div>`;
}

function perfTable(r, side, title) {
  const rows = (r.functions || []).map((f, i) => ({f, i})).filter(x => x.f.side === side);
  if (!rows.length) return "";
  return `<h3>${title}</h3><div class="tw"><table><tr><th>#</th><th>Function</th><th>ms per tick</th><th>with what it calls</th><th>share of a typical frame</th><th>kind of cost</th><th>usual remedy</th><th></th></tr>
    ${rows.map(({f, i}) => `<tr><td>${f.rank}</td><td><code>${esc(f.name)}</code></td><td>${f.self_ms.toFixed(2)}</td><td>${f.incl_ms.toFixed(2)}</td>
      <td>${f.share == null ? "" : (f.share * 100).toFixed(1) + "%"}</td><td>${esc(f.kind)}</td><td>${esc(f.remedy)}</td>
      <td><button class="b sm"${at("pforder", {i})}>${S.copied === "pf" + i ? "Copied" : "Copy work order"}</button></td></tr>`).join("")}</table></div>`;
}

function perfPage() {
  const d = S.pf.d;
  if (!d) return `<h1>Performance</h1><div class="mu">Reading the tests...</div>`;
  if (!d.games.length) return `<h1>Performance</h1><div class="card">No game has a performance test yet. An agent adds one as perf\\tests\\NAME.json in the game's folder.</div>`;
  const g = d.games.find(x => x.id === S.pf.gid) || d.games[0], run = d.running, mine = run && run.gid === g.id && run.test === S.pf.test, r = d.result;
  const pick = `<div class="row" style="gap:12px;flex-wrap:wrap">
    <label>Game <select id="pfg">${d.games.map(x => `<option value="${esc(x.id)}"${x.id === g.id ? " selected" : ""}>${esc(x.name)}</option>`).join("")}</select></label>
    <label>Test <select id="pft">${g.tests.map(t => `<option value="${esc(t.name)}"${t.name === S.pf.test ? " selected" : ""}>${esc(t.title)}</option>`).join("")}</select></label></div>`;
  const btn = run ? `<div class="note" style="margin-top:10px"><b>Running${mine ? "" : " (" + esc(run.test) + ")"}</b>, ${run.minutes} min so far: ${esc(run.line)}
      <button class="b sm"${at("pfstop")}>Stop</button></div>`
    : `<div class="row" style="margin-top:10px"><button class="b pri"${at("pfrun")}>Run test</button>
      <span class="mu">About 15 minutes. No window opens. It waits for your laptop to be quiet first, and you can keep working.</span></div>`;
  const fail = d.failed && !run ? `<div class="card"><div class="fail">${esc(d.failed.say)}</div><div style="margin:6px 0"><b>Next:</b> ${esc(d.failed.next)}</div>
    <button class="b sm"${at("pffail")}>${S.copied === "pff" ? "Copied" : "Copy work order for an agent"}</button>${det(`<pre>${esc(d.failed.detail)}</pre><div>Output: <code>${esc(d.failed.log)}</code></div>`)}</div>` : "";
  const res = r ? `<div class="card"><h2>Latest result</h2>${perfVerdict(r)}${r.changed ? `<div style="margin-top:6px"><b>What changed since last run:</b> ${esc(r.changed)}</div>` : ""}</div>
    <div class="card"><h2>History</h2>${perfChart(d.history, r.bar_ms)}</div>
    <div class="card"><h2>Where the time goes (top 5)</h2><div class="mu">From one extra run with a sampler on, which slows the game a little: use it to rank, not to time.
      "Kind of cost" is a sorting rule from the function's name, not a diagnosis.</div>${perfTable(r, "game", "The game's own code")}${perfTable(r, "kit", "The kit (emulated hardware and runtime)")}
      ${det(`<div>Result file folder: <code>${esc(r.folder)}</code></div><div>Build: <code>${esc(r.exe)}</code> (${esc(r.exe_sha)}), kit ${esc(r.kit)}</div><div>Settings: ${esc(JSON.stringify(r.settings))}</div>`)}</div>`
    : `<div class="card mu">No result for this test yet. Press Run test.</div>`;
  return `<h1>Performance</h1><div class="card">${pick}${btn}</div>${fail}${res}`;
}

Object.assign(A, {
  pfrun: async () => { await api("/api/perf/start", {gid: S.pf.gid, test: S.pf.test}); await perfLoad(); say("Started. It waits for a quiet laptop, then plays the test three times and once more to rank functions."); },
  pfstop: async () => { await api("/api/perf/stop", {}); await perfLoad(); },
  pforder: async d => { const x = await api("/api/perf/order", {gid: S.pf.gid, test: S.pf.test, i: +d.i}); await copy(x.text, "pf" + d.i); },
  pffail: async () => { const x = await api("/api/perf/failorder", {gid: S.pf.gid, test: S.pf.test}); await copy(x.text, "pff"); },
});
document.addEventListener("change", async e => {
  if (e.target.id === "pfg") { S.pf.gid = e.target.value; const g = S.pf.d.games.find(x => x.id === S.pf.gid); S.pf.test = g ? g.tests[0].name : ""; }
  else if (e.target.id === "pft") S.pf.test = e.target.value; else return;
  await perfLoad(); draw();
});
