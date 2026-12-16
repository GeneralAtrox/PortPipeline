"""Console -> game profile resolution for the black-box VLM playtester.
Nearest existing: tools/blackbox/blackbox_win.py - held the N64-only KEYS table; this generalizes
keys, frame size, prompt role, hold timings, and launcher defaults per console and per game.

Resolution order (later overrides earlier):
  1. Built-in console profile (n64, dreamcast, saturn, gamecube, gba, genesis, xbox, xbox360, pc)
  2. Optional run-folder console profile: <run>/profiles/<console>.json
  3. Game guide: <run>/guides/<console>/<game>.json or <run>/guides/<game>.json
"""
import copy
import json
from pathlib import Path

VK_NAMES = {
    'BACKSPACE': 0x08, 'BACK': 0x08, 'TAB': 0x09, 'ENTER': 0x0D, 'RETURN': 0x0D,
    'SHIFT': 0x10, 'CTRL': 0x11, 'CONTROL': 0x11, 'ALT': 0x12, 'PAUSE': 0x13,
    'ESC': 0x1B, 'ESCAPE': 0x1B, 'SPACE': 0x20,
    'PGUP': 0x21, 'PGDN': 0x22, 'END': 0x23, 'HOME': 0x24,
    'ARROW_LEFT': 0x25, 'ARROW_UP': 0x26, 'ARROW_RIGHT': 0x27, 'ARROW_DOWN': 0x28,
    'INSERT': 0x2D, 'DELETE': 0x2E, 'DEL': 0x2E,
    'LSHIFT': 0xA0, 'RSHIFT': 0xA1, 'LCTRL': 0xA2, 'RCTRL': 0xA3,
    'LALT': 0xA4, 'RALT': 0xA5,
    **{f'F{n}': 0x6F + n for n in range(1, 13)},
    **{f'NUM{n}': 0x60 + n for n in range(10)},  # VK_NUMPAD0..9
}

CONSOLE_ALIASES = {
    'n64_mips': 'n64',
    'dc': 'dreamcast',
    'dreamcast_sh4': 'dreamcast',
    'saturn_sh2': 'saturn',
    'gc': 'gamecube',
    'gamecube_ppc': 'gamecube',
    'gba_arm7': 'gba',
    'md': 'genesis',
    'megadrive': 'genesis',
    'genesis_m68k': 'genesis',
    'xbox_x86': 'xbox',
    'x360': 'xbox360',
    'xbox360_ppc': 'xbox360',
    'win': 'pc',
    'windows': 'pc',
}

CAPABILITIES = dict.fromkeys((
    'skip_launcher', 'rom_arg', 'load_state', 'save_state', 'audio_dump', 'fixed_clock',
    'step_ipc', 'rdc_frame', 'retail_parity', 'data_dir', 'settings_none', 'no_dialog', 'dump_hashes',
), False)
CAPABILITIES['transport'] = 'window'

DEFAULT_HOLD = {'tap': 0.11, 'menu': 0.15, 'play': 0.35}
WASD = {'UP': 'W', 'DOWN': 'S', 'LEFT': 'A', 'RIGHT': 'D'}
# The right stick (camera) is the kit's numpad 4/6/8/2 (port/base/input_kbm_layout.h).
CAM = {'CAM_LEFT': 'NUM4', 'CAM_RIGHT': 'NUM6', 'CAM_UP': 'NUM8', 'CAM_DOWN': 'NUM2'}

CONSOLE_PROFILES = {
    'n64': {
        'label': 'N64',
        'system_role': 'Play the N64 game from the current screenshot.',
        'frame_size': [320, 240],
        'play_button': [0.88, 0.93],
        'keys': {
            **WASD,
            'START': 'ENTER', 'A': 'X', 'B': 'Z',
            'C_UP': 'I', 'C_DOWN': 'K', 'C_LEFT': 'J', 'C_RIGHT': 'L',
            'L': 'Q', 'R': 'E', 'Z': 'LSHIFT',
            'CAM_LEFT': 'J', 'CAM_RIGHT': 'L', 'CAM_UP': 'I', 'CAM_DOWN': 'K',
        },
        'tap_buttons': ['START', 'A', 'B', 'L', 'R', 'Z', 'C_UP', 'C_DOWN', 'C_LEFT', 'C_RIGHT'],
        'hold': dict(DEFAULT_HOLD),
        'controls': {
            'buttons': ['START', 'A', 'B', 'UP', 'DOWN', 'LEFT', 'RIGHT', 'WAIT'],
            'prompts': ['A confirms, B backs out. Directions move stick. WAIT releases keys.'],
        },
    },
    'dreamcast': {
        'label': 'Dreamcast',
        'system_role': 'Play the Dreamcast game from the current screenshot.',
        'frame_size': [320, 240],
        'play_button': None,
        'keys': {**WASD, 'START': 'ENTER', 'A': 'Z', 'B': 'X', 'X': 'C', 'Y': 'V', 'L': 'Q', 'R': 'E',
                 'CAM_LEFT': 'Q', 'CAM_RIGHT': 'E'},
        'tap_buttons': ['START', 'A', 'B', 'X', 'Y', 'L', 'R'],
        'hold': dict(DEFAULT_HOLD),
        'controls': {
            'buttons': ['START', 'A', 'B', 'X', 'Y', 'UP', 'DOWN', 'LEFT', 'RIGHT', 'WAIT'],
            'prompts': ['A confirms, B backs out. Directions move stick/D-pad. WAIT releases keys.'],
        },
    },
    'saturn': {
        'label': 'Sega Saturn',
        'system_role': 'Play the Sega Saturn game from the current screenshot.',
        'frame_size': [320, 240],
        'play_button': None,
        'keys': {
            **WASD,
            'START': 'ENTER', 'A': 'Z', 'B': 'X', 'C': 'C',
            'X': 'J', 'Y': 'K', 'Z': 'L', 'L': 'Q', 'R': 'E',
            'CAM_LEFT': 'Q', 'CAM_RIGHT': 'E',
        },
        'tap_buttons': ['START', 'A', 'B', 'C', 'X', 'Y', 'Z', 'L', 'R'],
        'hold': dict(DEFAULT_HOLD),
        'controls': {
            'buttons': ['START', 'A', 'B', 'C', 'UP', 'DOWN', 'LEFT', 'RIGHT', 'WAIT'],
            'prompts': ['A/C confirm, B backs out. Directions move D-pad. WAIT releases keys.'],
        },
    },
    'gamecube': {
        'label': 'GameCube',
        'system_role': 'Play the GameCube game from the current screenshot.',
        'frame_size': [320, 240],
        'play_button': None,
        'keys': {
            **WASD,
            'START': 'ENTER', 'A': 'X', 'B': 'Z', 'X': 'C', 'Y': 'V',
            'Z': 'LSHIFT', 'L': 'Q', 'R': 'E',
            'C_UP': 'I', 'C_DOWN': 'K', 'C_LEFT': 'J', 'C_RIGHT': 'L',
            **CAM,
        },
        'tap_buttons': ['START', 'A', 'B', 'X', 'Y', 'Z', 'L', 'R', 'C_UP', 'C_DOWN', 'C_LEFT', 'C_RIGHT'],
        'hold': dict(DEFAULT_HOLD),
        'controls': {
            'buttons': ['START', 'A', 'B', 'X', 'Y', 'UP', 'DOWN', 'LEFT', 'RIGHT', 'WAIT'],
            'prompts': ['A confirms, B backs out. Directions move stick. WAIT releases keys.'],
        },
    },
    'gba': {
        'label': 'GBA',
        'system_role': 'Play the GBA game from the current screenshot.',
        'frame_size': [240, 160],
        'play_button': None,
        'keys': {**WASD, 'START': 'ENTER', 'SELECT': 'BACKSPACE', 'A': 'X', 'B': 'Z', 'L': 'Q', 'R': 'E'},
        'tap_buttons': ['START', 'SELECT', 'A', 'B', 'L', 'R'],
        'hold': dict(DEFAULT_HOLD),
        'controls': {
            'buttons': ['START', 'SELECT', 'A', 'B', 'UP', 'DOWN', 'LEFT', 'RIGHT', 'WAIT'],
            'prompts': ['A confirms, B backs out. Directions move D-pad. WAIT releases keys.'],
        },
    },
    'genesis': {
        'label': 'Genesis',
        'system_role': 'Play the Sega Genesis game from the current screenshot.',
        'frame_size': [320, 240],
        'play_button': None,
        'keys': {**WASD, 'START': 'ENTER', 'A': 'Z', 'B': 'X', 'C': 'C', 'X': 'J', 'Y': 'K', 'Z': 'L'},
        'tap_buttons': ['START', 'A', 'B', 'C', 'X', 'Y', 'Z'],
        'hold': dict(DEFAULT_HOLD),
        'controls': {
            'buttons': ['START', 'A', 'B', 'C', 'UP', 'DOWN', 'LEFT', 'RIGHT', 'WAIT'],
            'prompts': ['START/A/C confirm, B backs out. Directions move D-pad. WAIT releases keys.'],
        },
    },
    'xbox': {
        'label': 'Xbox',
        'system_role': 'Play the Xbox game from the current screenshot.',
        'frame_size': [320, 240],
        'play_button': None,
        'keys': {
            **WASD,
            'START': 'ENTER', 'BACK': 'BACKSPACE', 'A': 'X', 'B': 'Z', 'X': 'C', 'Y': 'V',
            'BLACK': 'J', 'WHITE': 'K', 'LT': 'Q', 'RT': 'E',
            **CAM,
        },
        'tap_buttons': ['START', 'BACK', 'A', 'B', 'X', 'Y', 'BLACK', 'WHITE', 'LT', 'RT'],
        'hold': dict(DEFAULT_HOLD),
        'controls': {
            'buttons': ['START', 'A', 'B', 'X', 'Y', 'UP', 'DOWN', 'LEFT', 'RIGHT', 'WAIT'],
            'prompts': ['A confirms, B backs out. Directions move stick. WAIT releases keys.'],
        },
    },
    'xbox360': {
        'label': 'Xbox 360',
        'system_role': 'Play the Xbox 360 game from the current screenshot.',
        'frame_size': [384, 216],
        'play_button': None,
        'keys': {
            **WASD,
            'START': 'ENTER', 'BACK': 'BACKSPACE', 'A': 'X', 'B': 'Z', 'X': 'C', 'Y': 'V',
            'LB': 'Q', 'RB': 'E', 'LT': 'J', 'RT': 'K',
            **CAM,
        },
        'tap_buttons': ['START', 'BACK', 'A', 'B', 'X', 'Y', 'LB', 'RB', 'LT', 'RT'],
        'hold': dict(DEFAULT_HOLD),
        'controls': {
            'buttons': ['START', 'A', 'B', 'X', 'Y', 'UP', 'DOWN', 'LEFT', 'RIGHT', 'WAIT'],
            'prompts': ['A confirms, B backs out. Directions move stick. WAIT releases keys.'],
        },
    },
    'pc': {
        'label': 'PC',
        'system_role': 'Play the PC game from the current screenshot.',
        'frame_size': [384, 216],
        'play_button': None,
        'keys': {
            **WASD,
            'CONFIRM': 'ENTER', 'CANCEL': 'ESC', 'START': 'ENTER', 'A': 'ENTER', 'B': 'ESC',
            'SPACE': 'SPACE', 'TAB': 'TAB', 'SHIFT': 'LSHIFT',
            'E': 'E', 'F': 'F', 'Q': 'Q', 'R': 'R',
            **CAM,
        },
        'tap_buttons': ['CONFIRM', 'CANCEL', 'START', 'A', 'B', 'SPACE', 'TAB', 'E', 'F', 'Q', 'R'],
        'hold': dict(DEFAULT_HOLD),
        'controls': {
            'buttons': ['CONFIRM', 'CANCEL', 'UP', 'DOWN', 'LEFT', 'RIGHT', 'WAIT'],
            'prompts': ['CONFIRM (Enter) selects, CANCEL (Esc) backs out/pauses. WASD moves. WAIT releases keys.'],
        },
    },
}


def canonical_console(name):
    if not name:
        return 'n64'
    key = str(name).strip().lower()
    return CONSOLE_ALIASES.get(key, key)


def resolve_vk(value):
    """Turn an int VK code or friendly key name ('ENTER', 'ESC', 'W', 'F1') into a Win32 VK int."""
    if isinstance(value, int) and not isinstance(value, bool):
        return value
    if isinstance(value, str):
        token = value.strip().upper()
        if token in VK_NAMES:
            return VK_NAMES[token]
        if len(token) == 1 and ('A' <= token <= 'Z' or '0' <= token <= '9'):
            return ord(token)
        if token.startswith('0X'):
            return int(token, 16)
        if token.isdigit():
            return int(token)
    raise ValueError(f'unknown key binding: {value!r}')


def resolve_keys(mapping):
    return {action: resolve_vk(code) for action, code in mapping.items()}


def load_console_profile(name, run_dir=None):
    """Return a resolved console profile dict (built-in merged with optional profiles/<console>.json)."""
    console = canonical_console(name)
    base_dir = Path(run_dir) if run_dir is not None else Path.cwd()
    custom_path = base_dir / 'profiles' / f'{console}.json'
    if console not in CONSOLE_PROFILES and not custom_path.exists():
        known = ', '.join(sorted(CONSOLE_PROFILES))
        raise ValueError(f'unknown console profile {name!r} (known: {known})')

    profile = copy.deepcopy(CONSOLE_PROFILES.get(console, CONSOLE_PROFILES['pc']))
    profile['console'] = console
    profile['capabilities'] = CAPABILITIES.copy()
    if custom_path.exists():
        extra = json.loads(custom_path.read_text(encoding='utf-8-sig'))
        for field in ('label', 'system_role', 'frame_size', 'play_button', 'tap_buttons'):
            if field in extra:
                profile[field] = copy.deepcopy(extra[field])
        for field in ('keys', 'hold', 'controls', 'capabilities'):
            profile[field].update(extra.get(field, {}))
    profile['keys'] = resolve_keys(profile['keys'])
    profile['frame_size'] = tuple(profile['frame_size'])
    profile['play_button'] = tuple(profile['play_button']) if profile['play_button'] is not None else None
    profile['tap_buttons'] = set(profile['tap_buttons'])
    return profile


def find_guide(game, console=None, run_dir=None):
    """Locate a game guide in guides/<console>/<game>.json or guides/<game>.json."""
    base_dir = Path(run_dir) if run_dir is not None else Path.cwd()
    guides_dir = base_dir / 'guides'
    candidates = []
    if console:
        canon = canonical_console(console)
        candidates.append((guides_dir / canon / f'{game}.json', canon))
        if console != canon:
            candidates.append((guides_dir / console / f'{game}.json', canon))
    candidates.append((guides_dir / f'{game}.json', None))
    for path, inferred in candidates:
        if path.exists():
            return path, inferred
    if not console and guides_dir.exists():
        matches = sorted(guides_dir.glob(f'*/{game}.json'))
        if len(matches) == 1:
            return matches[0], canonical_console(matches[0].parent.name)
        if len(matches) > 1:
            found = ', '.join(str(m.relative_to(base_dir)) for m in matches)
            raise ValueError(f'multiple guides match {game!r}; pass --console ({found})')
    raise FileNotFoundError(f'no guide found for {game!r} under {guides_dir}')


def resolve_route(route, console=None, run_dir=None):
    """Merge a console profile under a game guide dict, returning a new resolved route."""
    merged = copy.deepcopy(route)
    chosen = console or merged.get('console') or 'n64'
    profile = load_console_profile(chosen, run_dir=run_dir)

    controls = copy.deepcopy(profile['controls'])
    game_controls = merged.get('controls', {})
    controls.update({k: v for k, v in game_controls.items() if k not in ('keys', 'hold', 'tap_buttons')})
    merged['controls'] = controls

    profile['keys'].update(resolve_keys(game_controls.get('keys', merged.get('keys', {}))))
    profile['hold'].update(game_controls.get('hold', {}))
    profile['tap_buttons'] = set(game_controls.get('tap_buttons', profile['tap_buttons']))
    profile['frame_size'] = tuple(merged.get('frame_size', profile['frame_size']))
    profile['system_role'] = merged.get('system_role', profile['system_role'])
    caps = profile['capabilities']
    overrides = merged.get('capabilities', {})
    if 'transport' in overrides:
        caps['step_ipc'] = False
    caps.update(overrides)
    for key, value in caps.items():
        if key == 'transport' or (key == 'rom_arg' and isinstance(value, str) and value.startswith('--')):
            continue
        if key not in CAPABILITIES or not isinstance(value, bool):
            raise ValueError(f'invalid capability {key}={value!r}')
    if caps['transport'] not in ('window', 'step_ipc'):
        raise ValueError('capabilities.transport must be window or step_ipc')
    if caps.get('step_ipc'):
        caps['transport'] = 'step_ipc'
    button = merged.get('launch', {}).get('play_button', profile['play_button'])
    profile['play_button'] = tuple(button) if button and not caps.get('skip_launcher') else None
    merged['console'] = profile['console']
    merged['capabilities'] = caps
    merged['_profile'] = profile
    return merged


def build_launch_args(profile, guide, out, pipe=None):
    """Only offer declared flags. Explicit launch.args override generated options."""
    spec = guide.get('launch', {})
    caps = {**profile.get('capabilities', {}), **guide.get('capabilities', {})}
    args = list(spec.get('args', []))
    supplied = {arg.split('=', 1)[0] for arg in args}
    generated = []
    out = Path(out).resolve()
    if caps.get('rom_arg'):
        flag = caps['rom_arg'] if isinstance(caps['rom_arg'], str) else '--rom'
        rom = spec.get('rom', guide.get('rom'))
        if flag not in supplied and rom:
            for item in rom if isinstance(rom, list) else [rom]:
                generated.extend([flag, str(item)])
    for key in ('skip_launcher', 'no_dialog', 'fixed_clock', 'retail_parity', 'settings_none'):
        flag = '--settings' if key == 'settings_none' else '--' + key.replace('_', '-')
        if caps.get(key) and flag not in supplied:
            generated.extend([flag, 'none'] if key == 'settings_none' else [flag])
    defaults = dict(data_dir=out / 'data', load_state=None, save_state=out / 'save.state',
                    audio_dump=out / 'mix.wav', dump_hashes=out / 'frames.txt', rdc_frame=None)
    for key, default in defaults.items():
        flag = '--' + key.replace('_', '-')
        if not caps.get(key) or flag in supplied:
            continue
        value = spec.get(key, guide.get(key, default))
        if value is not None:
            generated.extend([flag, str(value)])
            if key == 'rdc_frame' and '--rdc-out' not in supplied:
                generated.extend(['--rdc-out', str(out)])
    if caps.get('transport') == 'step_ipc' or caps.get('step_ipc'):
        if not pipe or '--step-ipc' in supplied:
            raise ValueError('the runner must supply a unique step pipe')
        generated.extend(['--step-ipc', str(pipe)])
    return generated + args


def launch_values(spec, out):
    """Resolve run-relative placeholders for both transports."""
    run = Path.cwd()
    state = Path(out or run, 'state').resolve()

    def fill(text):
        if '{state}' in text:
            state.mkdir(exist_ok=True)
        return text.replace('{run}', str(run)).replace('{state}', str(state))

    return ([fill(word) for word in spec.get('args', [])],
            {key: fill(value) for key, value in spec.get('env', {}).items()})


def load_game_route(game, console=None, run_dir=None):
    """Load a game guide from disk and resolve it against its console profile."""
    path, inferred = find_guide(game, console=console, run_dir=run_dir)
    raw = json.loads(path.read_text(encoding='utf-8-sig'))
    return resolve_route(raw, console=console or raw.get('console') or inferred, run_dir=run_dir)


def hold_for_profile(action, scene, route=None):
    """Return key-hold seconds using the resolved console/game profile."""
    profile = (route or {}).get('_profile')
    if not profile:
        if action in ('START', 'A', 'B') or action.startswith('C_'):
            return DEFAULT_HOLD['tap']
        return DEFAULT_HOLD['play'] if scene == 'play' else DEFAULT_HOLD['menu']
    hold = profile.get('hold', DEFAULT_HOLD)
    per_button = hold.get('buttons', {})
    if action in per_button:
        return float(per_button[action])
    if action in profile.get('tap_buttons', ()) or action.startswith('C_'):
        return float(hold.get('tap', DEFAULT_HOLD['tap']))
    return float(hold.get('play', DEFAULT_HOLD['play']) if scene == 'play' else hold.get('menu', DEFAULT_HOLD['menu']))
