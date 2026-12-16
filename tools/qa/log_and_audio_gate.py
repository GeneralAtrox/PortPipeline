"""Post-run Stage 3/4 gate: silent runtime faults in run.log, the sound, and an unpaused headless replay.

Nearest existing: port/tools/audio_oracle.py and replay_compare.py compare two runs; this judges one finished run.
    py -3.12 tools/qa/log_and_audio_gate.py --log run.log [--rounds rounds.jsonl] [--audio mix.wav]
    ... --log run.log --exe port.exe --replay session.ptrec --console dc --disc X [--baseline-hashes frames.txt]
Prints a JSON verdict. Exit 0 pass, 1 a hard fault, 2 the gate could not be run. evaluate() is the same for import.
"""
import argparse
import json
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path += [str(ROOT / 'port/tools'), str(ROOT / 'tools/blackbox')]        # audio_oracle and blackbox_step
FAIL, WARN = 'fail', 'warn'
CLIP_FAIL_PCT, CLIP_WARN_PCT, STALL_VBLANKS, STILL_PCT = 1.0, 0.05, 900, 0.5
# category code severity pattern. A group "n" counts only when above zero; a group "t" names what was hit.
RULES = [(cat, code, sev, re.compile(rx)) for cat, code, sev, rx in (row.split(' ', 3) for row in r"""
dreamcast missing_host fail \b(?:CALL|tx: call) (?P<t>[0-9a-f]{8})\b(?! \(\(no loaded)[^\n]*no host function
dreamcast missing_host fail no host function at (?P<t>[0-9a-f]{8})
dreamcast overlay_miss fail OVERLAY MISS: call to (?P<t>[0-9a-f]{8})
dreamcast overlay_miss fail overlays: \d+ units, \d+ switches, (?P<n>\d+) calls with no loaded function
xbox guest_stop fail (?:^|\] )STOP (?!HOSTING)(?P<t>[^\n]+)
xbox refused_allocation fail (?P<n>\d+) allocations refused
xbox refused_allocation fail memory: contiguous request \d+ pages|d3d: no contiguous memory
xbox360 xma_unread fail (?P<n>\d+) frames that could not be read
audio sound_lost warn (?P<n>\d+) (?:(?:frames )?dropped because the device queue was full|underruns|device gaps)
saturn fallback fail FALLBACK #\d+[^\n]*?: (?P<t>[0-9a-f]{8}) has no translated function
saturn fallback fail fallbacks: (?P<n>\d+) address
saturn fallback_fault fail FALLBACK FAULT:|fallbacks: [^\n]*?\b(?P<n>\d+) fault\(s\)
generic crash fail \bFAULT (?P<t>[0-9a-f]{8}) at [0-9a-f]{8}|(?i:access violation|unhandled exception)
generic crash fail CRT pure virtual call|abort\(\) called|unhandled GBA (?:guest|BIOS)|END: (?:deadlock|the process)
generic hang fail WATCHDOG: \d+ s elapsed
generic bad_exit fail (?:END|EXIT):[^\n]*\((?:exit )?code (?P<n>-?[1-9]\d*)\)
generic bad_exit fail ^exit: [^\n]*\((?P<n>-?[1-9]\d*)\) after
generic stub fail (?i:\bstub hit\b|unimplemented)|\bSTUB #\d+ (?P<t>[0-9a-f]{8})
generic stub fail stubs hit: (?P<n>[1-9]\d*)|STUBS: [1-9]\d* distinct
""".strip().splitlines())]


def finding(category, code, severity, detail, count=1, **more):
    return dict(category=category, code=code, severity=severity, count=count, detail=detail[:200], **more)


def scan_log(text, allow_fallback=False, max_missing_wav=16):
    """One finding per (category, code): its line count, first line and the targets named."""
    found, wavs, missing_total = {}, set(), 0
    for line in text.splitlines():
        wav = re.search(r'(?:file: |not found: )(\S.*?\.wav)\b', line, re.I)
        if wav and 'not found' in line:
            wavs.add(wav.group(1).lower())
        total = re.search(r'files: \d+ opens, (\d+) not found', line)
        missing_total = max(missing_total, int(total.group(1)) if total else 0)
        for category, code, severity, pattern in RULES:
            hit = pattern.search(line)
            groups = hit.groupdict() if hit else {}
            if not hit or (groups.get('n') and not int(groups['n'])):
                continue
            if code == 'fallback' and allow_fallback:
                severity = WARN
            item = found.setdefault((category, code), finding(category, code, severity, line.strip(), 0, targets=[]))
            item['count'] += 1
            if groups.get('t') and groups['t'] not in item['targets'] and len(item['targets']) < 32:
                item['targets'].append(groups['t'])
    out = list(found.values())
    if wavs:
        count = max(len(wavs), missing_total)
        out.append(finding('xbox', 'missing_wav', FAIL if count > max_missing_wav else WARN,
                           f'{count} missing WAV lookups', count, targets=sorted(wavs)[:8]))
    return out


def clipping(pct):
    severity = FAIL if pct > CLIP_FAIL_PCT else WARN
    return [finding('audio', 'clipping', severity, f'{pct:.3f}% at full scale')] if pct > CLIP_WARN_PCT else []


def verdict_findings(text):
    """(findings, verdict) of the sound lines a run log ends with: the last "audio_frame verdict:" as a dict."""
    old = re.search(r'audio verdict: fail[^\n]*', text)
    out = [finding('audio', 'device_verdict', FAIL, old.group(0))] if old else []
    lines = re.findall(r'audio_frame verdict: ([^\n]+)', text)
    if not lines:
        return out, None
    v = {k: int(x) if x.isdigit() else x for k, x in re.findall(r'(\w+)=(\S+)', lines[-1])}
    if any(not isinstance(v.get(k), int) for k in ('submitted', 'expected', 'gaps', 'silent_runs', 'clipped')):
        return out + [finding('audio', 'verdict_unreadable', FAIL, str(v))], v
    if v.get('status') == 'unmeasured':
        return out + [finding('audio', 'unmeasured', WARN, 'the run counted no sound')], v
    if v['submitted'] != v['expected'] or v['gaps'] or v.get('status') == 'fail':
        detail = f"submitted={v['submitted']} expected={v['expected']} gaps={v['gaps']}"
        out.append(finding('audio', 'pcm_count', FAIL, detail))
    if v['submitted'] and v.get('audible') == 0:
        out.append(finding('audio', 'silent', FAIL, 'every submitted pair was zero'))
    if v['silent_runs']:
        out.append(finding('audio', 'silent_runs', WARN, f"{v['silent_runs']} runs of 100 ms of silence"))
    return out + clipping(50.0 * v['clipped'] / max(1, v['submitted'])), v


def audio_metrics(path):
    """(findings, metrics) for one capture, measured with port/tools/audio_oracle.py."""
    try:
        import audio_oracle
        import numpy as np
        x = audio_oracle.load(path)
        loud = np.flatnonzero(np.any(x != 0, axis=1))
        core = x[loud[0]:loud[-1] + 1] if len(loud) else x[:0]     # silence before and after the sound is not a drop
        metrics = dict(audio_oracle.levels(x), seconds=round(len(x) / audio_oracle.RATE, 3),
                       clipped_pct=float(100 * np.mean(np.abs(x) >= 32767)),
                       dropouts=audio_oracle.silence_gaps(core, np.ones_like(core)) if len(core) else 0)
    except Exception as error:                              # no capture, a short one, or no NumPy/SciPy
        return [finding('audio', 'capture_unreadable', FAIL, f'{type(error).__name__}: {error}')], {}
    out = [] if len(loud) else [finding('audio', 'silent', FAIL, f'{path} is digital silence')]
    if metrics['dropouts']:
        out.append(finding('audio', 'dropouts', WARN, f"{metrics['dropouts']} silences of 10 ms or more inside the "
                           'sound (some may be meant)', metrics['dropouts']))
    return out + clipping(metrics['clipped_pct']), metrics


def stall_findings(path):
    """blackbox_coop.py's rounds.jsonl: too many vertical blanks over which the picture and its HUD rows held."""
    start, last, worst = None, None, (0, 0)
    for line in Path(path).read_text(encoding='utf-8', errors='replace').splitlines():
        try:
            row = json.loads(line)
            vblank, end = row['vblank'], row['vblank'] + row['ran']
            still = row['state']['change'] <= STILL_PCT and row['state']['hud'] <= STILL_PCT
        except (ValueError, KeyError, TypeError):
            continue
        if still:                                # it compares with the look before, so a held span starts there
            start = start if start is not None else vblank if last is None else last
            worst = max(worst, (end - start, start))
        start, last = start if still else None, vblank
    held = f'picture held for {worst[0]} vertical blanks from {worst[1]}'
    return [finding('progression', 'stall', FAIL, held)] if worst[0] > STALL_VBLANKS else []


def run_replay(exe, replay, console, disc, out, stop, baseline=None, extra=(), timeout=900):
    """One unpaused headless replay (no --step-ipc): (findings, facts, capture path or None, log text)."""
    exe, replay, disc, out = (Path(p).resolve() for p in (exe, replay, disc, out))
    if console == 'genesis':                     # not one of blackbox_step's consoles
        flags = ['--rom', str(disc), '--headless', '--no-dialog', '--live-input', 'off', '--settings', 'none',
                 '--record', 'off', '--audio', 'off', '--seconds', '0', '--frames', str(stop)]
        option, name = '--wav', 'mix.wav'
    else:
        from blackbox_step import CONSOLES, console_args
        disc_option, console_extra = CONSOLES[console]
        flags = console_args(console, disc) + ['--stop-at', str(stop)]
        option, name = ('--audio-pcm', 'mix.pcm') if console_extra else ('--audio-dump', 'mix.wav')
        option = None if disc_option == '--image' else option       # the Xbox 360 runtime has no capture option
    command = [str(exe), *flags, '--data-directory', str(out / 'data'), '--log', str(out / 'run.log'),
               '--replay', str(replay), *([option, str(out / name)] if option else [])]
    if baseline:                                 # hashes of every frame: only the list reaches the disk
        command += ['--dump-every', '1', '--dump-hashes', str(out / 'frames.txt'), '--dump-hash-v', '2',
                    '--dump-dir', str(out / 'frames')]
    command += [str(a) for a in extra]
    (out / 'tmp').mkdir(parents=True, exist_ok=True)
    for old in ('run.log', 'mix.wav', 'mix.pcm', 'frames.txt'):     # nothing left by an earlier run may pass this one
        (out / old).unlink(missing_ok=True)
    env = dict(os.environ, TEMP=str(out / 'tmp'), TMP=str(out / 'tmp'), SDL_AUDIO_DRIVER='dummy', SDL_AUDIODRIVER='dummy')
    findings, facts = [], dict(command=command, stop=stop)
    try:
        with (out / 'stdout.log').open('wb') as sink:
            facts['exit'] = subprocess.run(command, cwd=exe.parent, env=env, stdout=sink, stderr=subprocess.STDOUT,
                                           creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
                                           timeout=timeout).returncode
        if facts['exit'] != 0:
            findings.append(finding('replay', 'replay_exit', FAIL, f"the replay exited {facts['exit']}"))
    except subprocess.TimeoutExpired:            # run() has already ended the process it started
        findings.append(finding('replay', 'replay_timeout', FAIL, f'no end after {timeout} s'))
    if baseline:                                 # frames.txt lines are "name WxH hash"
        want, got = ({p[0]: p[1:] for p in map(str.split, f.read_text(errors='replace').splitlines()) if len(p) == 3}
                     if f.is_file() else {} for f in (Path(baseline), out / 'frames.txt'))
        differ = sorted(k for k in want.keys() | got.keys() if want.get(k) != got.get(k))
        facts.update(frames=len(got), frames_differ=len(differ), first_differ=differ[:1])
        if differ or not want:
            findings.append(finding('replay', 'frame_parity', FAIL, f'{len(differ)} of {len(want)} baseline frames '
                                    f'differ (replay made {len(got)})', len(differ)))
    log = out / 'run.log'
    text = log.read_text(encoding='utf-8', errors='replace') if log.is_file() else ''
    return findings, facts, out / name if option else None, text


def evaluate(log=None, rounds=None, audio=None, replay=None, allow_fallback=False, max_missing_wav=16):
    """The verdict. replay: run_replay's keyword arguments; stop defaults to the run log's last vertical blank."""
    findings, facts, verdict = [], None, None
    texts = [Path(log).read_text(encoding='utf-8', errors='replace')] if log else []
    if replay:
        ends = re.findall(r'(?:END|EXIT|exit):[^\n]*?after (\d+) (?:vertical blanks|frames)', ''.join(texts))
        stop = replay.get('stop') or (int(ends[-1]) if ends else None)
        if not stop:
            raise ValueError('the replay needs --stop-at: the run log names no last vertical blank')
        findings, facts, capture, text = run_replay(**dict(replay, stop=stop))
        texts.append(text)
        audio = audio or capture
    findings += scan_log('\n'.join(texts), allow_fallback, max_missing_wav)
    for text in texts:                           # each run ends with its own sound verdict
        more, parsed = verdict_findings(text)
        findings += [m for m in more if m not in findings]
        verdict = parsed or verdict
    heard, metrics = audio_metrics(audio) if audio else ([], {})
    findings += heard
    if not audio and not verdict:
        findings.append(finding('audio', 'unmeasured', WARN, 'no capture and no audio_frame verdict: sound unchecked'))
    findings += stall_findings(rounds) if rounds else []
    failures = sum(f['severity'] == FAIL for f in findings)
    return {'pass': not failures, 'failures': failures, 'warnings': len(findings) - failures, 'findings': findings,
            'audio': dict(verdict=verdict, capture=metrics), 'replay': facts}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for name, text in (('--log', "the run's run.log"), ('--rounds', "blackbox_coop.py's rounds.jsonl, for stalls"),
                       ('--audio', 'a WAV or 48 kHz stereo .pcm the run captured'), ('--replay', 'a .ptrec'),
                       ('--exe', 'the binary to replay it on'), ('--disc', 'its disc, ISO, ROM or image'),
                       ('--out', "the replay's folder (default: audio_gate beside the recording)"),
                       ('--baseline-hashes', "a --dump-every 1 frames.txt the replay's frames must equal")):
        ap.add_argument(name, help=text)
    ap.add_argument('--console', default='dreamcast', help='as blackbox_step.py names them, or genesis')
    ap.add_argument('--stop-at', type=int, help="default: the run log's last vertical blank")
    ap.add_argument('--arg', action='append', default=[], help='one more argument of the binary (--arg=--pads ...)')
    ap.add_argument('--timeout', type=int, default=900, help="the replay's limit in seconds")
    ap.add_argument('--allow-fallback', action='store_true', help='Saturn interpreter fallback only warns')
    ap.add_argument('--max-missing-wav', type=int, default=16, help='more missing WAV files than this fail')
    a = ap.parse_args(argv)
    if bool(a.replay) != bool(a.exe) or (a.replay and not a.disc):
        ap.error('--exe, --replay and --disc go together')
    if not (a.log or a.replay or a.audio or a.rounds):
        ap.error('give --log, --replay, --audio or --rounds')
    out = a.replay and Path(a.out or Path(a.replay).resolve().parent / 'audio_gate')
    replay = a.replay and dict(exe=a.exe, replay=a.replay, console=a.console, disc=a.disc, out=out, stop=a.stop_at,
                               baseline=a.baseline_hashes, extra=a.arg, timeout=a.timeout)
    try:
        result = evaluate(a.log, a.rounds, a.audio, replay, a.allow_fallback, a.max_missing_wav)
    except (OSError, ValueError, KeyError) as error:
        print(f'gate not run: {type(error).__name__}: {error}', file=sys.stderr)
        return 2
    if replay and result['pass']:                # a passing capture is spent; a failing one stays to be heard
        for name in ('mix.wav', 'mix.pcm'):
            (out / name).unlink(missing_ok=True)
    print(json.dumps(result, indent=1))
    return 0 if result['pass'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
