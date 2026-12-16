"""Coverage selection and shared local server options for the two stage 2 entry points.

Nearest existing: qa_incremental.py tracks ordinary stage runs without selecting levels or configuring a model.
"""
import os
from pathlib import Path
import re
import shutil
from types import SimpleNamespace

from tools.qa import vlm_server


LOCAL_PORT = 11558


class Stop(Exception):
    """Stop(status, note): FAIL (stamped), BLOCKED (the stage could not judge the game) or N/A."""


class Model:
    """The one vision model server shared across stages, started at the first that needs it."""

    def __init__(self, args):
        presets = vlm_server
        exe = os.environ.get('LLAMA_SERVER', 'llama-server')
        model = str(Path(args.vlm_model or os.environ.get('VLM_MODEL', presets.MODEL)).resolve())
        mmproj = str(Path(os.environ.get('VLM_MMPROJ', presets.MMPROJ)).resolve())
        self.args, self.held, self.urls, self.why = args, None, None, ''
        self.settings = SimpleNamespace(
            server=shutil.which(exe) or exe, model=model, mmproj=mmproj, local=True, host='', port=LOCAL_PORT,
            remote_port=LOCAL_PORT, alias='lumine2-en', lookup_ngram_min=0, draft_max=8,
            log=str(args.out / 'llama.log'), silence=60, load_timeout=240, **presets.PRESETS[args.vlm_preset])

    def endpoints(self):
        if self.args.vlm_url:
            return self.args.vlm_url
        if self.urls is None:
            self.urls = [self.args.endpoint] if getattr(self.args, 'endpoint', None) else []
            try:
                if not getattr(self.args, 'dry_run', False):
                    files = (self.settings.server, self.settings.model, self.settings.mmproj)
                    if missing := [f for f in files if not Path(f).is_file()]:
                        raise OSError(f'missing {", ".join(missing)}')
                    self.held = vlm_server.Server(self.settings).__enter__()
                self.urls.insert(0, f'http://127.0.0.1:{LOCAL_PORT}')
            except (OSError, RuntimeError, TimeoutError) as error:
                self.why = str(error)
        if not self.urls:
            raise Stop('BLOCKED', f'no model server ({self.why}) and no --endpoint')
        return self.urls


def add(parser):
    parser.add_argument('--coverage', choices=('smoke', 'standard', 'complete'),
                        help='first level, chapter/mission samples, or every level (omit for legacy sweep)')
    parser.add_argument('--vlm-play', action='store_true', help='play each selected level over step IPC')
    parser.add_argument('--vlm-decisions', type=int, default=20, help='decisions per level (default 20)')
    parser.add_argument('--vlm-url', action='append', help='existing llama-server base URL instead of local launch')
    parser.add_argument('--vlm-model', help='local GGUF path, or model ID with --vlm-url')
    parser.add_argument('--vlm-preset', choices=sorted(vlm_server.PRESETS), default='rtx5080-volume')
    parser.add_argument('--qasnap-compare', action='store_true',
                        help='compare QASNAP01 checkpoints on a paused helper (currently Dreamcast)')
    parser.add_argument('--emu-helper', type=lambda p: Path(p).resolve(), help='snapshot-capable helper executable')


def validate(parser, args):
    if args.vlm_decisions < 1:
        parser.error('--vlm-decisions must be positive')
    if args.qasnap_compare and not args.emu_helper:
        parser.error('--qasnap-compare requires --emu-helper')
    if args.coverage == 'complete' and getattr(args, 'only', None):
        parser.error('--only would restrict --coverage complete')


def custom(args):
    return bool(args.coverage or args.vlm_play or args.qasnap_compare)


def incomplete(args, manifest, rows):
    discovered = max(len(manifest['levels']), manifest.get('census_levels') or 0)
    return args.coverage == 'complete' and len(rows) < discovered


def forward(args, model):
    words = ['--coverage', args.coverage] if args.coverage else []
    if args.vlm_play:
        words += ['--vlm-play', '--vlm-decisions', str(args.vlm_decisions), '--vlm-preset', args.vlm_preset]
        for url in model.endpoints():
            words += ['--vlm-url', url]
        if args.vlm_url and args.vlm_model:
            words += ['--vlm-model', args.vlm_model]
    if args.qasnap_compare:
        return words + ['--qasnap-compare', '--emu-helper', args.emu_helper]
    if args.vlm_play:
        return words
    return words + ['--save-checkpoints', '--ref-compare', 'all', '--triage-on-flag', 'passes,rdc']


def timeout(args, count):
    # Each decision can require a separate replay. Keep per-command watchdogs even on long rosters.
    calls = args.vlm_decisions if args.vlm_play else 1
    return max(4 * 3600, count * (900 + 1800 * calls)) if custom(args) else 4 * 3600


def select(levels, coverage, only):
    if only:
        return [level for level in levels if level['id'] in only]
    if coverage == 'smoke':
        return levels[:1]
    if coverage != 'standard' or len(levels) <= 3:
        return levels
    groups = {}
    for i, level in enumerate(levels):
        key = level.get('chapter'), level.get('mission')
        if key == (None, None):
            label = f"{level['id']} {level.get('label', '')}"
            key = tuple(re.findall(r'(chapter|mission)[ _-]*(\d+)', label.lower())[:2])
        groups.setdefault(key, []).append(i)
    indices = {0, len(levels) // 2, len(levels) - 1}
    indices.update(group[len(group) // 2] for group in groups.values())
    return [levels[i] for i in sorted(indices)]
