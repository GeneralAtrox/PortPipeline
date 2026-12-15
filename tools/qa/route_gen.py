"""Generate a phangrade.qa_route.v1 draft from game strings and a walkthrough.
Nearest existing: tools/qa/vlm_explore.py - executes routes but cannot author them.

Use --game ID --disc FILE_OR_DIR --walkthrough guide.md --out route.json.
Use --fetch [URL] --title "Game title" for public guides, with a local fallback.
Write one objective per line, optionally prefixed with [step_id] and menu: or
nav3d:. Only explicit local IDs import matching conditions from --gates ROUTE.
Empty advance_when means unresolved, never an automatic success.
"""
import argparse
from html.parser import HTMLParser
from http.client import HTTPException
import json
from pathlib import Path
import re
import sys
from urllib.error import HTTPError
from urllib.parse import quote, urlencode, urlsplit
from urllib.request import Request, urlopen

SCHEMA = "phangrade.qa_route.v1"
ACTION = r"jump|punch|kick|shoot|boost|pass|pause|evade|block|sprint|dodge|grab|throw|attack|dash|crouch"
BUTTON = r"start|select|d-?pad|(?:left|right) ?(?:stick|trigger)|analog ?(?:left|right|stick)|[abxyzlr]|[lr][12]"
HINT = re.compile(rf'\b(?:press|push|hold|tap)\s+(?:the )?["\[]?({BUTTON}|up|down|left|right|{ACTION})\b'
                  rf'|\b({BUTTON})\s+button\b|\bbutton\s+({BUTTON})\b', re.I)
STRINGS = re.compile(rb"(?:[ -~]\0){3,}|[ -~]{3,}")
LETTERS = re.compile(r"[a-zA-Z]{3}")
MEDIA = ".sfd .mp3 .wav .ogg .wma .wmv .bik .adx .png .pvr .jpg .dds .mp4".split()


def strings(path):
    with path.open("rb") as f:
        tail = b""
        while chunk := f.read(1 << 20):
            data = tail + chunk
            for m in STRINGS.finditer(data):
                if m.end() > len(tail) and m.end() - m.start() <= 512:
                    yield m[0].replace(b"\0", b"").decode("ascii").strip()
            tail = data[-512:]


def controls(root):
    """Keep tokens and short prompts only. Never infer a binding from co-occurrence."""
    buttons, actions, prompts = set(), set(), {}
    count = 0
    paths = sorted(root.rglob("*")) if root.is_dir() else [root]
    for p in paths:
        if not p.is_file() or p.suffix.lower() in MEDIA:
            continue
        count += 1
        for line in strings(p):
            if not LETTERS.search(line):
                continue
            for m in HINT.finditer(line):
                key = next(v for v in m.groups() if v).upper()
                if key == "A" and re.search(r"\ba button\b", line):
                    continue
                if re.fullmatch(ACTION, key, re.I):
                    actions.add(key.lower())
                else:
                    buttons.add(key)
                prompts.setdefault(key, m[0].replace('"', '').replace('[', ''))
            if match := re.match(rf"^({BUTTON})(?:$|\s*[:=-]\s*(?:{ACTION})\b)", line, re.I):
                buttons.add(match[1].upper())
            if match := re.match(r"^((?:left|right) ?trigger|analog ?(?:left|right)):", line, re.I):
                buttons.add(match[1].upper())
            if re.search(r"\b(?:button|press|push|tap|hold|trigger|stick)\b|^[ABXYZLR]\d?\s*[:=-]", line, re.I):
                actions.update(re.findall(rf"\b({ACTION})\b", line.lower()))
            elif re.fullmatch(rf"(?:TUT_)?(?:{ACTION})(?:_LONG)?(?:[ ,/]+(?:{ACTION}))*", line, re.I):
                actions.update(re.findall(ACTION, line.lower()))
    if not count:
        raise ValueError(f"no scannable files in {root}")
    return dict(files=count, buttons=sorted(buttons), actions=sorted(actions), prompts=list(prompts.values())[:10])


class GuideHTML(HTMLParser):
    def __init__(self):
        super().__init__()
        self.parts = []
        self.skip = 0

    def handle_starttag(self, tag, attrs):
        if tag in ("script", "style", "nav", "footer", "header", "aside"):
            self.skip += 1
        if tag in ("p", "li", "br", "div", "h1", "h2", "h3", "tr", "pre"):
            self.parts.append("\n")

    def handle_endtag(self, tag):
        if tag in ("script", "style", "nav", "footer", "header", "aside"):
            self.skip = max(0, self.skip - 1)
        if tag in ("p", "li", "h1", "h2", "h3"):
            self.parts.append("\n")

    def handle_data(self, data):
        if not self.skip:
            self.parts.append(data)


def fetch(url):
    if urlsplit(url).scheme not in ("http", "https"):
        raise ValueError("expected HTTP(S)")
    request = Request(url, headers={"User-Agent": "PhangradeRouteGen/1.0 (QA walkthrough reader)"})
    with urlopen(request, timeout=6) as response:
        data = response.read(2 << 20).decode("utf-8-sig", "replace")
        kind = response.headers.get_content_type()
        if response.headers.get("cf-mitigated") == "challenge" or re.search(
                r"captcha|cf-chl-|challenge-platform|just a moment\.\.\.|verify (?:that )?you are human|"
                r"checking your browser|access denied|attention required!.*cloudflare", data, re.I):
            raise ValueError("bot gate or access denied")
    if "json" in kind or data.lstrip().startswith("{"):
        pages = json.loads(data).get("query", {}).get("pages", {})
        if not isinstance(pages, dict):
            raise ValueError("unexpected MediaWiki response")
        text = "\n".join(page.get("extract", "") for page in pages.values())
        # Exclude lists of mods, references and other non-gameplay sections.
        parts = re.split(r"(?m)^== ([^=\n]+) ==\s*$", text)
        return "\n".join([parts[0]] + [body for title, body in zip(parts[1::2], parts[2::2])
                                      if re.match(r"Gameplay|Walkthrough|Controls", title, re.I)])
    if "html" in kind or re.search(r"<(?:html|p|li|pre)\b", data, re.I):
        parser = GuideHTML()
        parser.feed(data)
        return "".join(parser.parts)
    return data


def sources(title, url):
    if url:
        yield url
    yield "https://strategywiki.org/wiki/" + quote(title.replace(" ", "_")) + "/Walkthrough"
    query = dict(action="query", prop="extracts", explaintext=1, redirects=1, titles=title, format="json")
    yield "https://en.wikipedia.org/w/api.php?" + urlencode(query)


MENU = r"select|choose|confirm|highlight|press start|start (?:a |the )?(?:new |game|match)"
VERBS = (rf"{MENU}|{ACTION}|go|turn|walk|run|head|enter|climb|reach|cross|open|follow|move|collect|pick up|"
         r"find|take|talk|defeat|avoid|use|approach|exit|leave|drive|swim|ride|press|hold|aim|return|continue")
PREFIX = re.compile(r"^(?:\[([\w-]+)\]\s*)?(?:(menu|nav3d):\s*)?", re.I)


def objectives(text, local):
    seen = set()
    for raw in text.splitlines():
        line = re.sub(r"^\s*(?:[-*+#>]+\s*|\d+[.)]\s+)", "", raw).replace("**", "").strip()
        prefix = PREFIX.match(line) if local else None
        key, mode = prefix.groups() if local else (None, None)
        if prefix:
            line = line[prefix.end():]
        for goal in [line] if key or mode else re.split(r"(?<=[.!?])\s+", line):
            goal = re.sub(r"^(?:then |now |next,? |you (?:must|should|need to) )+", "", goal, flags=re.I)
            goal = " ".join(goal.split())
            if not (key or mode or re.match(rf"(?:{VERBS})\b", goal, re.I)):
                continue
            if not 4 <= len(goal) <= 260 or (not local and (goal.lower() in seen or " " not in goal)):
                continue
            if not local and re.search(r"https?:|wiki|login|sign up|cookie|account|subscribe|instructions|prompt|"
                                       r"^open world\b|^move to sidebar|^jump to (?:content|navigation|search)", goal, re.I):
                continue
            seen.add(goal.lower())
            menu = re.match(rf"(?:{MENU})\b", goal, re.I)
            yield key, (mode or ("menu" if menu else "nav3d")).lower(), goal
            if not local and len(seen) >= 24:
                return


def guide(args):
    if args.fetch is not None:
        attempted = set()
        for url in sources(args.title or args.game, args.fetch):
            try:
                host = urlsplit(url).hostname
                if host in attempted:
                    continue
                attempted.add(host)
                steps = list(objectives(fetch(url), False))
                if steps:
                    return url, steps
                reason = "no actionable directions"
            except HTTPError as e:
                reason = f"HTTP {e.code}" + (" (access gate)" if e.code in (401, 403, 429) else "")
            except (OSError, ValueError, HTTPException, AttributeError) as e:
                reason = str(e)
            print(f"{url}: {reason}", file=sys.stderr)
    if args.walkthrough:
        steps = list(objectives(args.walkthrough.read_text(encoding="utf-8-sig"), True))
        if not steps:
            raise ValueError("no objectives in walkthrough (use menu: or nav3d: for explicit goals)")
        return args.walkthrough.name, steps
    print("No guide available. Using draft objectives. Supply --walkthrough for specific goals.", file=sys.stderr)
    return "generic", [(None, "menu", "Choose the first playable mode and confirm."),
                       (None, "nav3d", "Move toward the first visible objective marker.")]


def build(args):
    hints = controls(args.disc)
    source, goals = guide(args)
    base = {}
    if args.gates:
        base = json.loads(args.gates.read_text(encoding="utf-8-sig"))
        if base.get("schema") != SCHEMA or base.get("game") != args.game:
            raise ValueError("gate route schema or game mismatch")
    known = {s["id"]: s for s in base.get("steps", [])}
    route = dict(schema=SCHEMA, game=args.game, source=source, controls=hints,
                 watch=base.get("watch", {}), stuck=base.get("stuck", dict(fields=[], distance=0, moves=3)),
                 steps=[])
    levels = []
    if args.census:
        census = json.loads(args.census.read_text(encoding="utf-8-sig"))
        levels = [Path(m["path"]).stem for c in census["clusters"] for m in c["members"]]
        route["census"] = dict(console=census["console"], levels=census["levels"], examples=levels[:4])
    ids = set()
    for i, (key, mode, goal) in enumerate(goals, 1):
        name = key or f"step_{i:02}"
        if name in ids:
            raise ValueError(f"duplicate step {name}")
        ids.add(name)
        old = known.get(key, {})
        if old and old["controller"] != mode:
            raise ValueError(f"controller mismatch for {name}")
        note = []
        if not old.get("advance_when"):
            note.append("Needs a measured advance condition.")
        terms = hints["buttons"] if mode == "menu" else hints["actions"]
        if terms:
            note.append("Input hints: " + ", ".join(terms[:8]) + ".")
        for level in levels:
            if len(level) > 2 and level.lower() in goal.lower() and re.search(rf"\b{re.escape(level)}\b", goal, re.I):
                note.append(f"Census candidate: {level}.")
                break
        step = dict(id=name, controller=mode, goal=goal, note=" ".join(note) or "Using supplied RAM conditions.",
                    time_budget_s=30 if mode == "menu" else 120, max_decisions=10 if mode == "menu" else 45,
                    advance_when=[], fail_when=[])
        for field in ("advance_when", "fail_when", "checkpoint", "checkpoint_when", "near_when", "wait_when", "stuck"):
            if field in old:
                step[field] = old[field]
        route["steps"].append(step)
    return route


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game", required=True)
    ap.add_argument("--title", help="public wiki title, defaults to game ID")
    ap.add_argument("--disc", type=Path, required=True, help="ROM, executable or extracted folder")
    ap.add_argument("--walkthrough", type=Path)
    ap.add_argument("--fetch", nargs="?", const="", metavar="URL")
    ap.add_argument("--census", type=Path, help="level_census.py JSON")
    ap.add_argument("--gates", type=Path, help="existing same-game route for explicit step IDs")
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args()
    try:
        route = build(args)
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(json.dumps(route, indent=2) + "\n", encoding="utf-8")
    except (OSError, ValueError, KeyError, TypeError, AttributeError) as exc:
        ap.error(str(exc))
    print(f"{args.game}: {len(route['steps'])} steps from {route['source']} -> {args.out}")


if __name__ == "__main__":
    main()
