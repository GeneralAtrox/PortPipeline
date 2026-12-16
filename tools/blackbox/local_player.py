"""One seat (1P..4P) of a live local agent session: a tiny cached prompt, a 2-beat plan, a reflex cut.
Nearest existing: tools/blackbox/blackbox_session.py - one player per window with full-size prompts and a step pipe;
here four seats share one live screen, each on its own sticky slot (0..3) with a system prompt that stays in the KV
cache, a < 35-token user turn (phase, the Director's 1-line order, a taboo) and a GBNF reply of 12-16 tokens.
"""
import json
import re
from collections import deque
from pathlib import Path

from coop_director import ALTERNATIVES

GUIDES = Path(__file__).resolve().parent / 'guides'
DEFAULT_BUTTONS = ['WAIT', 'START', 'A', 'B', 'X', 'Y', 'UP', 'DOWN', 'LEFT', 'RIGHT', 'UP_LEFT', 'UP_RIGHT',
                   'DOWN_LEFT', 'DOWN_RIGHT']
SCENES = ('intro', 'menu', 'select', 'ready', 'play')
MENU_HOLD_VB = 8
TABOO_REPEATS = 3


def load_guide(game, console=None):
    """(the game's guides/<console>/<Game>.json or a plain default, the tactical guides/<Game>.md text or '')."""
    data = None
    folders = [GUIDES / console] if console else []
    folders += [p for p in GUIDES.iterdir() if p.is_dir()] if GUIDES.is_dir() else []
    for folder in folders:
        for path in folder.glob('*.json'):
            if path.stem.lower() == (game or '').lower():
                data = json.loads(path.read_text(encoding='utf-8'))
                break
        if data:
            break
    md = GUIDES / f'{game}.md'
    text = md.read_text(encoding='utf-8') if game and md.is_file() else ''
    return data or dict(game=game or 'game', title=game or 'the game', controls=dict(buttons=DEFAULT_BUTTONS, prompts=[
        'A confirms, B backs out, START starts. Directions walk. WAIT presses nothing.']), actions={}, frames={}), text


def inputs(guide, word):
    """The host inputs of one action word: the guide's table, else its parts (UP_RIGHT -> UP, RIGHT)."""
    table = guide.get('actions') or {}
    if word in table:
        return list(table[word])
    if word == 'WAIT':
        return []
    return [p for p in word.split('_') if p in {'A', 'B', 'C', 'X', 'Y', 'Z', 'L', 'R', 'START', 'UP', 'DOWN',
                                                    'LEFT', 'RIGHT'}]


def hold_for(guide, word):
    """Vertical blanks one beat of word holds: walking longer, attacks short (guide 'frames'), at most 45."""
    f = guide.get('frames') or {}
    parts = set(word.split('_'))
    if parts & {'X', 'B', 'Y'}:
        n = f.get('attack', 8) + f.get('settle', 6)
    elif 'A' in parts:
        n = f.get('jump', 12) + f.get('settle', 6)
    else:
        n = f.get('move', 22) + f.get('settle', 6)
    return max(4, min(45, int(n)))


def grammar(buttons, play):
    acts = ' | '.join('"%s"' % b for b in buttons)
    if play:
        return 'root ::= "{\\"s\\":\\"play\\",\\"a\\":\\"" act " " act "\\"}"\nact ::= ' + acts + '\n'
    scenes = ' | '.join('"%s"' % s for s in SCENES)
    return 'root ::= "{\\"s\\":\\"" scene "\\",\\"a\\":\\"" act "\\"}"\nscene ::= ' + scenes + '\nact ::= ' + acts + '\n'


def parse(reply):
    text = reply['choices'][0]['message']['content']
    m = re.search(r'\{.*\}', text, re.S)
    obj = json.loads(m.group(0) if m else text)
    return dict(s=str(obj.get('s', '')), a=str(obj.get('a', 'WAIT')))


class PlayerAgent:
    def __init__(self, seat, guide, model='lumine2-en'):
        self.seat, self.guide, self.model = seat, guide, model
        roles = (guide.get('coop') or {}).get('roles') or []
        role = roles[seat] if seat < len(roles) else dict(name=f'P{seat + 1}', text=f'You are Player {seat + 1}.')
        self.role_name, self.role_text = role.get('name', f'P{seat + 1}'), role.get('text', '')
        self.temperature = float(role.get('temperature', 0.3))
        self.buttons = list((guide.get('controls') or {}).get('buttons') or DEFAULT_BUTTONS)
        self.order = ''              # the Director's latest 1-line order for this seat
        self.queue = deque()         # beats still to send: (inputs, hold_vb)
        self.recent = deque(maxlen=3)
        self.taboo = None
        self.scene = None            # what the model last called the screen

    def system(self):
        controls = ' '.join((self.guide.get('controls') or {}).get('prompts') or [])
        return (f"You are {self.seat + 1}P ({self.role_name}): {self.role_text}\n"
                f"Game: {self.guide.get('title', 'the game')}. Controls: {controls}\n"
                'Reply JSON {"s":scene,"a":plan}.')

    def payload(self, image_url, phase):
        note = f' Never {self.taboo}.' if self.taboo else ''
        text = f"Phase:{phase}. Order:{self.order or 'fight'}.{note}"
        buttons = [b for b in self.buttons if b != self.taboo] or self.buttons
        return dict(model=self.model, temperature=self.temperature, max_tokens=24, seed=101 + self.seat,
                    chat_template_kwargs=dict(enable_thinking=False), grammar=grammar(buttons, phase == 'play'),
                    messages=[dict(role='system', content=self.system()),
                              dict(role='user', content=[dict(type='image_url', image_url=dict(url=image_url)),
                                                         dict(type='text', text=text)])])

    def accept(self, answer, phase, allow_start=False, stalled=False):
        """The model's answer becomes this seat's next beats. START is filtered in play unless the Director let the
        seat in (a CONTINUE or a drop-in); a plan that keeps stalling the picture is made taboo for a few turns."""
        self.scene = answer.get('s') if answer.get('s') in SCENES else self.scene
        words = [w for w in answer.get('a', 'WAIT').split() if w][:2 if phase == 'play' else 1] or ['WAIT']
        if phase == 'play' and not allow_start:
            alt = ALTERNATIVES[self.seat % len(ALTERNATIVES)]
            words = [alt[i % len(alt)] if w == 'START' else w for i, w in enumerate(words)]
        plan = ' '.join(words)
        self.recent.append((plan, stalled))
        if len(self.recent) == TABOO_REPEATS and all(p == plan and s for p, s in self.recent):
            self.taboo = words[0]
            self.recent.clear()
        elif self.taboo and words[0] != self.taboo:
            self.taboo = None if len(self.recent) >= 2 else self.taboo
        self.queue.clear()
        for w in words:
            self.queue.append((inputs(self.guide, w), hold_for(self.guide, w) if phase == 'play' else MENU_HOLD_VB))
        return plan

    def reflex(self):
        """A flash, a fade or a black wipe: the plan was made for a screen that is gone."""
        self.queue.clear()

    def next_beat(self):
        return self.queue.popleft() if self.queue else None
