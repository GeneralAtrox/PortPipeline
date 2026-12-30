"""The work on a rented analysis server (spot_server.py made it): set it up, send games, run them, bring results home all the while, go on
on a new server after AWS took one back. Each command is one bounded call; D is the job's folder (D/server.json, D/mirror/<Game>).

  spot_job.py setup --dir D                                   waits for ssh, proves the server's own stops are on, installs the pinned tools
  spot_job.py push  --dir D --game G --disc FILE              the kit at this commit, the disc (send the .7z), and D/mirror/G when it has work
  spot_job.py run   --dir D --game G --console C --name N --disc FILE [--sample N]        the kit's own onboarding route, detached
  spot_job.py run   --dir D --game G -- tools/X.py args       any kit tool the same way; {ws}: the workspace there, {game}: its folder, {all}: a list of its prepared functions
  spot_job.py pull  --dir D [--minutes 45]                    copies what changed every EVERY_S until every run has ended, then checks all
  spot_job.py check --dir D                                   every file here against the server's sha256; what differs is fetched again

A run ends with the server's end time less TAIL_S. After a take-back: spot_server.py launch again into the same folder, then setup, push and run:
the workspace goes back to the same path, and the route goes on after the last function that came home. At most EVERY_S and one copy's
time of work is lost, while this laptop is on and pulling; with it off nothing is copied, and the server waits --hold minutes before
its idle stop (spot_first.sh). Nothing here calls AWS.

Nearest existing: onboard_remote.py (autoonboard.py --host): it holds one ssh call for the whole run and brings only the verdict files, so a
dropped line or a taken server loses the workspace. Its kit and disc sync, and machine_setup.py's install, are used here, not copied.
"""
import argparse
import json
import os
import pathlib
import shlex
import subprocess
import sys
import tarfile
import threading
import time

HERE = pathlib.Path(__file__).resolve().parent
KIT = HERE.parents[1]
sys.path[:0] = [str(HERE), str(HERE.parent)]
import onboard_remote as R  # noqa: E402

HOST, USER = "phangrade-analysis", "ubuntu"
HOME = f"/home/{USER}/dp"
RKIT, PY = f"{HOME}/.work/gm", f"{HOME}/venv/bin/python"
EVERY_S = 120  # between two copies home: with the copy itself well under the 5 minutes asked for
COPY_S = 1500  # one copy's bound (the first carries the Ghidra project)
TAIL_S = 600  # before the server's end time: the last copy home
IMAGES = ("*.gdi", "*.cue", "*.iso", "*.gcm", "*.rvz", "*.xbe", "*.xex")
NAME = r"[A-Za-z0-9_-]+"


def record(a):
    f = pathlib.Path(a.dir) / "server.json"
    rec = json.loads(f.read_text(encoding="utf-8")) if f.is_file() else sys.exit(f"no server record in {a.dir}: spot_server.py launch first")
    if rec.get("stand_in"):  # a folder on this machine laid out like the server's ~/dp: proves send, pull and check without a server
        return rec
    if rec["state"] != "running":
        sys.exit(f"the server is {rec['state']}: spot_server.py look, or launch again")
    opts = [f"HostName={rec['ip']}", f"User={USER}", f"IdentityFile={rec['key']}", "IdentitiesOnly=yes", f"UserKnownHostsFile={rec['known_hosts']}",
            "StrictHostKeyChecking=accept-new", "BatchMode=yes", "ConnectTimeout=15", "ServerAliveInterval=15", "ServerAliveCountMax=4"]
    os.environ["GM_REMOTE_OS"] = json.dumps({HOST: "linux"})
    os.environ["GM_SSH_OPTS"] = json.dumps({HOST: [x for o in opts for x in ("-o", o)]})
    return rec


def ssh(line, seconds=60, **kw):
    return subprocess.run(["ssh", *R.ssh_opts(HOST), HOST, line], capture_output=True, timeout=seconds, **({"stdin": subprocess.DEVNULL} | kw if "input" not in kw else kw))


def sync_cmd(rec, *args):
    if rec.get("stand_in"):
        return [sys.executable, str(HERE / "spot_sync.py"), args[0], "--home", rec["stand_in"], *args[1:]]
    return ["ssh", *R.ssh_opts(HOST), HOST, f"{PY} -I {RKIT}/tools/AutoOnboard/spot_sync.py {shlex.join(args)}"]


def setup(a, rec):
    got = []
    for _ in range(30):
        try:
            r = ssh("cat /etc/phangrade-stop; systemctl is-active phangrade-stop.timer phangrade-end.service; ls /var/lib/phangrade-stop/ready; nproc; free -g | awk '/Mem/{print $2}'", 30)
        except subprocess.TimeoutExpired:
            continue
        got = r.stdout.decode().split()
        if got[:3] == [str(rec["end"]), "active", "active"] and r.returncode == 0:
            break
        time.sleep(10)  # its first boot is still going on
    else:
        sys.exit(f"NO STOPS: after 5 minutes the server does not say that end time {rec['end']} and both its stops are on (last answer: {got[:3]}). "
                 "End it now: spot_server.py end --pressed")
    print(f"the server's own stops are on (ends itself {time.strftime('%H:%M', time.localtime(rec['end']))}); {got[-2]} threads, {got[-1]} GB")
    return subprocess.run([sys.executable, str(HERE / "machine_setup.py"), "--host", HOST, "--install"], timeout=2700).returncode


def mirror(a, game=None):
    d = pathlib.Path(a.dir).resolve() / "mirror"
    return d / game if game else d


def push(a, rec):
    here, there = mirror(a, a.game), f"{HOME}/games/{a.game}"
    here.mkdir(parents=True, exist_ok=True)
    t0 = time.time()
    got = R.sync(HOST, KIT, RKIT, here, there, str(pathlib.Path(a.disc).resolve()), (), seconds=2700)
    if "error" in got:
        sys.exit(got["error"])
    print("\n".join(got["notes"]))
    if a.console:  # what a console's stages need from this laptop's settings goes over ssh's standard input, as the Game Monitor sends it
        import onboard_machinecfg
        res = onboard_machinecfg.send(HOST, a.console, KIT, RKIT)
        if res.get("error"):
            sys.exit(res["error"])
    if (here / "decomp").is_dir():  # work from an earlier server (or a workspace put there): back to the same path
        p = subprocess.Popen(["ssh", *R.ssh_opts(HOST), HOST, f"rm -rf {there}/.in && mkdir -p {there}/.in {there}/.work && tar xzf - -C {there}/.in && [ -f {there}/.in/.whole ] && rm {there}/.in/.whole && "
                              f"cp -al --remove-destination {there}/.in/. {there}/ && rm -rf {there}/.in"], stdin=subprocess.PIPE)
        watch = threading.Timer(COPY_S, p.kill)
        watch.start()
        with tarfile.open(fileobj=p.stdin, mode="w|gz", compresslevel=1) as tar:
            for part in sorted(x for x in here.iterdir() if x.name.startswith("decomp")) + [here / ".work" / "onboard"]:
                if part.exists():
                    tar.add(part, part.relative_to(here).as_posix())
            tar.addfile(tarfile.TarInfo(".whole"))  # put in place there only when all of it arrived
        p.stdin.close()
        rc = p.wait(COPY_S)
        watch.cancel()
        if rc:
            sys.exit(f"sending the workspace back ended with {rc}")
        print("the workspace that came home went back to the same path")
    print(f"sent in {time.time() - t0:.0f} s")
    return 0


def job_script(a, rec):
    """The bash text of one run: unpack a packed disc once, run, keep the exit code. It ends by itself TAIL_S before the server does."""
    game = f"{HOME}/games/{a.game}"
    head = [f"cd {RKIT}", f"export TMPDIR={HOME}/.work/tmp PYTHONUTF8=1", f"left=$(( {rec['end']} - $(date +%s) - {TAIL_S} ))",
            'if [ "$left" -lt 60 ]; then echo "too near the end time"; exit 124; fi']
    if a.tool:
        every = f"{game}/.work/analysis/all.txt"
        words = [w.replace("{ws}", f"{game}/decomp").replace("{game}", game).replace("{all}", every) for w in a.tool]
        return "\n".join([*head, f"ls {game}/decomp/harness > {every}", f'timeout -k 60 "$left" {PY} {shlex.join(words)}'])
    disc = shlex.quote(f"{game}/{pathlib.Path(a.disc).name}")
    if a.disc.lower().endswith((".7z", ".zip")) and a.console not in ("xbox360",):  # the 360 disc stage opens its archive itself
        find = " -o ".join(f"-iname '{x}'" for x in IMAGES)
        head += [f"[ -e {game}/disc-in/.done ] || {{ 7z x -y -o{game}/disc-in {disc} > /dev/null && touch {game}/disc-in/.done; }} || exit 3",
                 f"DISC=$(find {game}/disc-in -type f \\( {find} \\) | sort | head -1)", '[ -n "$DISC" ] || { echo "no disc image in the archive"; exit 3; }']
    else:
        head += [f"DISC={disc}"]
    return "\n".join([*head, *([f"export DP_ONBOARD_SAMPLE={int(a.sample)}"] if a.sample else []),
                      f'timeout -k 60 "$left" {PY} tools/AutoOnboard/autoonboard.py --project {game} --here --dedicated --console {a.console} '
                      f'--name {shlex.quote(a.name or a.game)} --disc "$DISC" --coverage --until gaps --seconds "$left" --partial-again 9'])


def run(a, rec):
    assert a.tool or (a.console and a.disc), "run needs --console and --disc, or a kit tool after --"
    text = job_script(a, rec)
    d = f"{HOME}/games/{a.game}/.work/analysis"
    start = (f"mkdir -p {d} {HOME}/.work/tmp && cd {d} && if [ -f pid ] && [ ! -f rc ] && [ -d /proc/$(cat pid) ]; then echo BUSY; exit 0; fi; rm -f rc; "
             f"tr -d '\\r' > job.sh; setsid nohup bash -c 'bash {d}/job.sh > {d}/log 2>&1; echo $? > {d}/rc' < /dev/null > /dev/null 2>&1 & echo $! > {d}/pid; echo STARTED")
    if a.show:
        print(text)
        return 0
    r = ssh(start, 60, input=text.encode())
    print(f"{a.game}: {r.stdout.decode().strip() or r.stderr.decode()[-300:]}")
    return 0 if b"STARTED" in r.stdout else 1


def safe(root, name):
    p = pathlib.PurePosixPath(name)
    assert not p.is_absolute() and ".." not in p.parts and ":" not in name and "\\" not in name, f"refused name from the server: {name}"
    q = str(root.joinpath(*p.parts))
    return "\\\\?\\" + q if os.name == "nt" else q


def pull_once(a, rec):
    """One copy: every file written under a temporary name, then put in place. Returns sent.json, or None when the stream was cut."""
    root = mirror(a)
    root.mkdir(parents=True, exist_ok=True)
    mark = pathlib.Path(a.dir) / "pulled.json"
    since = json.loads(mark.read_text())["at"] if mark.is_file() else 0.0
    p = subprocess.Popen(sync_cmd(rec, "send", "--since", repr(since)), stdout=subprocess.PIPE, stderr=subprocess.PIPE, stdin=subprocess.DEVNULL)
    err = []
    threading.Thread(target=lambda: err.append(p.stderr.read()), daemon=True).start()
    watch = threading.Timer(COPY_S, p.kill)
    watch.start()
    sent = None
    try:
        with tarfile.open(fileobj=p.stdout, mode="r|gz") as tar:
            for m in tar:
                assert m.isreg(), f"not a plain file: {m.name}"
                data = tar.extractfile(m).read()
                if m.name == ".spot/sent.json":
                    sent = json.loads(data)
                    continue
                dst = safe(root, m.name)
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                with open(dst + ".part", "wb") as f:
                    f.write(data)
                os.utime(dst + ".part", (m.mtime, m.mtime))
                os.replace(dst + ".part", dst)
    except (tarfile.TarError, EOFError, OSError) as e:
        print(f"copy cut: {e}; {b''.join(err).decode(errors='replace')[-200:]}")
        sent = None
    finally:
        watch.cancel()
        p.kill()
        p.wait(30)
    if sent:
        mark.write_text(json.dumps({"at": sent["at"], "runs": sent["runs"]}))
    return sent


def pull(a, rec):
    end, last_say, cut = time.time() + a.minutes * 60, 0, 0
    while True:
        t0 = time.time()
        sent = pull_once(a, rec)
        if sent is None:
            cut += 1
            if cut >= 4:
                sys.exit("four copies in a row failed: the server is gone or unreachable. What came home is whole up to the last good copy "
                         "(pulled.json). spot_server.py look, then launch again, setup, push, run")
        else:
            cut = 0
            going = [g for g, r in sent["runs"].items() if r["running"]]
            if time.time() - last_say > 600 or not going or sent["taken_back"] == "taken":
                last_say = time.time()
                print(f"{time.strftime('%H:%M')} {sent['files']} files, {sent['bytes'] / 2**20:.0f} MB in {time.time() - t0:.0f} s; "
                      + "; ".join(f"{g}: {'running' if r['running'] else 'ended, rc ' + str(r['rc'])}, {r['judged']} judged" for g, r in sent["runs"].items()), flush=True)
            if sent["taken_back"] == "taken":
                print("AWS IS TAKING THE SERVER BACK: the workers were asked to stop; copying until it goes", flush=True)
                time.sleep(5)
                continue
            if not going:
                return check(a, rec)
        if time.time() > end:
            print("still running; run pull again")
            return 75
        time.sleep(max(5, EVERY_S - (time.time() - t0)))


def check(a, rec):
    """Every lean file on the server is here with the same sha256, and nothing else is."""
    import hashlib
    r = subprocess.run(sync_cmd(rec, "list"), capture_output=True, timeout=COPY_S, stdin=subprocess.DEVNULL)
    if r.returncode:
        sys.exit(f"the server's list did not come: {r.stderr.decode(errors='replace')[-300:]}")
    there, bad, n, extra = json.loads(r.stdout), [], 0, 0
    for game, files in there.items():
        root = mirror(a, game)
        for rel, (size, sha) in files.items():
            n += 1
            try:
                with open(safe(root, rel), "rb") as f:
                    same = hashlib.sha256(f.read()).hexdigest() == sha
            except OSError:
                same = False
            if not same:
                bad.append(f"{game}/{rel}")
        old = [p for p in root.glob("decomp*/**/*") if p.is_file() and p.relative_to(root).as_posix() not in files]
        if len(old) > len(files) // 20 + 20:  # not a few retired functions: another workspace, or one that never went back whole
            sys.exit(f"CHECK FAILED: {game}: {len(old)} files here are not on the server, which has {len(files)}: nothing removed, a person must look")
        for p in old:  # retired there since it came home: the copy must not keep it
            p.unlink()
        extra += len(old)
    print(f"CHECK {'ok' if not bad else 'FAILED'}: {n} files on the server, {len(bad)} missing or different here {bad[:5]}, {extra} retired ones removed here")
    if bad:
        (pathlib.Path(a.dir) / "pulled.json").unlink(missing_ok=True)
        print("the next pull copies everything again")
    return 1 if bad else 0


def main(argv=None):
    import re
    argv = list(sys.argv[1:] if argv is None else argv)
    tool = argv[argv.index("--") + 1:] if "--" in argv else []
    argv = argv[:argv.index("--")] if "--" in argv else argv
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("cmd", choices=("setup", "push", "run", "pull", "check"))
    ap.add_argument("--dir", required=True)
    for k in ("game", "disc", "console", "name"):
        ap.add_argument(f"--{k}", default="")
    ap.add_argument("--sample", type=int, default=0)
    ap.add_argument("--minutes", type=int, default=45)
    ap.add_argument("--show", action="store_true", help="run: print the script, start nothing")
    a = ap.parse_args(argv)
    a.tool = tool
    assert a.cmd not in ("push", "run") or re.fullmatch(NAME, a.game), "--game: a folder name of letters, digits, _ and -"
    return {"setup": setup, "push": push, "run": run, "pull": pull, "check": check}[a.cmd](a, record(a))


if __name__ == "__main__":
    sys.exit(main())
