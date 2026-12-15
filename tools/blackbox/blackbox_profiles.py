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

DEFAULT_HOLD = {'tap': 0.11, 'menu': 0.15, 'play': 0.35}
WASD = {'UP': 'W', 'DOWN': 'S', 'LEFT': 'A', 'RIGHT': 'D'}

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
        'keys': {**WASD, 'START': 'ENTER', 'A': 'Z', 'B': 'X', 'X': 'C', 'Y': 'V', 'L': 'Q', 'R': 'E'},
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
    if custom_path.exists():
        extra = json.loads(custom_path.read_text(encoding='utf-8-sig'))
        for field in ('label', 'system_role', 'frame_size', 'play_button', 'tap_buttons'):
            if field in extra:
                profile[field] = copy.deepcopy(extra[field])
        if 'keys' in extra:
            profile['keys'].update(extra['keys'])
        if 'hold' in extra:
            profile['hold'].update(extra['hold'])
        if 'controls' in extra:
            profile['controls'].update(extra['controls'])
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

    keys = dict(profile['keys'])
    if 'keys' in game_controls:
        keys.update(resolve_keys(game_controls['keys']))
    elif 'keys' in merged:
        keys.update(resolve_keys(merged['keys']))

    tap_buttons = set(profile['tap_buttons'])
    if 'tap_buttons' in game_controls:
        tap_buttons = set(game_controls['tap_buttons'])

    hold = dict(profile['hold'])
    if 'hold' in game_controls:
        hold.update(game_controls['hold'])

    frame_size = tuple(merged['frame_size']) if 'frame_size' in merged else profile['frame_size']
    system_role = merged.get('system_role', profile['system_role'])
    play_button = profile['play_button']
    if 'launch' in merged and 'play_button' in merged['launch']:
        pb = merged['launch']['play_button']
        play_button = tuple(pb) if pb is not None else None

    merged['console'] = profile['console']
    merged['_profile'] = {
        'console': profile['console'],
        'label': profile['label'],
        'system_role': system_role,
        'frame_size': frame_size,
        'play_button': play_button,
        'keys': keys,
        'tap_buttons': tap_buttons,
        'hold': hold,
    }
    return merged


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
