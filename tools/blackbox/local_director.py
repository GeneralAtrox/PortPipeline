"""The 5th agent of a live local session: the Director on slot 4, giving each seat a 1-line order every 5-10 s.
Nearest existing: tools/blackbox/coop_director.py - a deterministic team coordinator (START blocking, clone breaking,
marches) run inside one joint request; this one is a model with the game's tactical guide, the live telemetry
(get_telemetry) and the frame, woken on a timer or at once by a stage change, a still or quiet team, a CONTINUE, or
a health fault, and it asks for a scene dump or QASNAP when it sees a soft-lock, a black screen or corruption.
"""
import json
import re
import time

PHASES = ('intro', 'menu', 'select', 'ready', 'play')
ANOMALIES = ('none', 'softlock', 'black_screen', 'visual_corrupt', 'stub_fault', 'desync_hud')
CAPTURES = ('none', 'scene_dump', 'qasnap')
SEATS = ('1P', '2P', '3P', '4P')
WAKE_DEBOUNCE_S = 1.5
CAPTURE_COOLDOWN_S = 60.0
FREEZE_WAKE_VB = 180
FREEZE_CAPTURE_VB = 300
STILL_PCT = 1.0
ORDER_MAX = 80
DIGEST_CHARS = 1400


def digest(md, limit=DIGEST_CHARS):
    """The guide's text without headings' marks and blank runs, cut to fit the cached system prompt."""
    text = re.sub(r'^#+\s*', '', md or '', flags=re.M)
    text = re.sub(r'\n{2,}', '\n', text).strip()
    return text[:limit]


def grammar(players):
    text = 'text ::= [a-zA-Z0-9 ,.;:()+/_-]{1,%d}' % ORDER_MAX
    orders = ' "," '.join('"\\"%s\\":\\"" text "\\""' % s for s in SEATS[:players])
    seat = ' | '.join('"\\"%s\\""' % s for s in SEATS[:players])
    enum = lambda name, vals: '%s ::= %s' % (name, ' | '.join('"%s"' % v for v in vals))
    return '\n'.join([
        'root ::= "{\\"phase\\":\\"" phase "\\",\\"orders\\":{" orders "},\\"allow_start_seats\\":[" seats? '
        '"],\\"anomaly\\":\\"" anomaly "\\",\\"capture\\":\\"" capture "\\",\\"reason\\":\\"" text "\\"}"',
        'orders ::= ' + orders, 'seats ::= seat ("," seat){0,3}', 'seat ::= ' + seat,
        enum('phase', PHASES), enum('anomaly', ANOMALIES), enum('capture', CAPTURES), text, ''])


def ascii_line(s):
    return ''.join(c for c in str(s) if 32 <= ord(c) < 127)[:ORDER_MAX]


def parse(reply):
    text = reply['choices'][0]['message']['content']
    m = re.search(r'\{.*\}', text, re.S)
    obj = json.loads(m.group(0) if m else text)
    orders = obj.get('orders') if isinstance(obj.get('orders'), dict) else {}
    return dict(phase=obj.get('phase') if obj.get('phase') in PHASES else None,
                orders={k: ascii_line(v) for k, v in orders.items() if k in SEATS and v},
                allow_start_seats=[s for s in obj.get('allow_start_seats') or [] if s in SEATS],
                anomaly=obj.get('anomaly') if obj.get('anomaly') in ANOMALIES else 'none',
                capture=obj.get('capture') if obj.get('capture') in CAPTURES else 'none',
                reason=ascii_line(obj.get('reason', '')))


class DirectorAgent:
    def __init__(self, guide, guide_md, players, model='lumine2-en', interval=6.0):
        self.guide, self.md, self.players, self.model = guide, guide_md, players, model
        self.interval = max(5.0, min(10.0, float(interval)))
        self.last_wake = 0.0
        self.last_capture = -CAPTURE_COOLDOWN_S
        self.prev_fields = {}
        self.prev_thumb = None
        self.still = self.quiet = 0
        self.gaps = None
        self.last = None             # the last parsed answer
        self.events = []

    def system(self):
        return ('You direct a team of %d game-playing agents on one shared screen in %s. Read the frame and the '
                'telemetry, then give each seat one crisp imperative order (<= 80 ASCII chars): its lane, its target, '
                'what to avoid. Never let anyone press START in play unless a seat must join or CONTINUE. Flag a '
                'soft-lock, a black screen or visual corruption and ask for a capture. Guide:\n%s\nReply JSON with '
                'phase, orders, allow_start_seats, anomaly, capture, reason.'
                % (self.players, self.guide.get('title', 'the game'), digest(self.md)))

    def observe(self, thumb, hud_live, changed_pct=None):
        """Per frame the session looks at: still and quiet rounds, for the wake triggers."""
        if self.prev_thumb is not None and changed_pct is not None:
            self.still = self.still + 1 if changed_pct(self.prev_thumb, thumb) < STILL_PCT else 0
        self.prev_thumb = thumb
        self.quiet = 0 if hud_live else self.quiet + 1

    def wake(self, now, telemetry, seat_prompts=False):
        """Why the Director should run now, or None. Events wake it at most every 1.5 s; the timer every interval."""
        t = telemetry or {}
        fields, health = t.get('fields') or {}, t.get('health') or {}
        why = None
        stage = {k: v for k, v in fields.items() if k in ('stage', 'room', 'area', 'mission')}
        if stage and self.prev_fields and stage != self.prev_fields:
            why = 'stage change'
        self.prev_fields = stage or self.prev_fields
        gaps = health.get('audio_gaps')
        if self.gaps is not None and gaps is not None and gaps > self.gaps + 5:
            why = why or 'audio gaps'
        self.gaps = gaps if gaps is not None else self.gaps
        if health.get('freeze_vb', 0) >= FREEZE_WAKE_VB:
            why = why or 'frozen picture'
        if self.still >= 3 or self.quiet >= 3:
            why = why or ('still team' if self.still >= 3 else 'quiet team')
        if seat_prompts:
            why = why or 'continue / rejoin'
        if why and now - self.last_wake >= WAKE_DEBOUNCE_S:
            return why
        return 'timer' if now - self.last_wake >= self.interval else None

    def payload(self, image_url, telemetry, seats):
        """seats: per seat its last 3 plans and stall count, as one short line each."""
        t = {k: v for k, v in (telemetry or {}).items() if k in ('vblank', 'fps', 'game_hz', 'coop_join', 'fields',
                                                                 'counts', 'health')}
        text = 'Telemetry:' + json.dumps(t, separators=(',', ':'))[:900] + '\nSeats:' + '; '.join(seats)
        return dict(model=self.model, temperature=0.2, max_tokens=180, seed=505,
                    chat_template_kwargs=dict(enable_thinking=False), grammar=grammar(self.players),
                    messages=[dict(role='system', content=self.system()),
                              dict(role='user', content=[dict(type='image_url', image_url=dict(url=image_url)),
                                                         dict(type='text', text=text)])])

    def capture_wanted(self, answer, telemetry, now):
        """(kind, reason) when a capture should be taken now: the model's ask or the deterministic freeze gate."""
        if now - self.last_capture < CAPTURE_COOLDOWN_S:
            return None
        freeze = ((telemetry or {}).get('health') or {}).get('freeze_vb', 0)
        if answer and answer.get('capture', 'none') != 'none':
            kind, why = answer['capture'], f"{answer.get('anomaly')}: {answer.get('reason')}"
        elif freeze >= FREEZE_CAPTURE_VB:
            kind, why = 'scene_dump', f'picture frozen for {freeze} vblanks'
        else:
            return None
        self.last_capture = now
        self.events.append(dict(t=time.time(), capture=kind, reason=why))
        return kind, why[:120]

    def accept(self, answer, now):
        self.last_wake, self.last = now, answer
        self.still = self.quiet = 0
        return answer
