"""Per-player HUD columns on a shared screen: who is in a Continue countdown, whose column is empty.
Nearest existing: tools/blackbox/cycle_guard.py - compares whole thumbnails for loops; this reads fixed columns of
the full picture, one per player, for the two things a player must answer at once (CONTINUE: press START; gone: rejoin).

The guide's coop.hud block names the layout: {"columns": 4, "height": 70}. A countdown is green text in the column;
a yellow one needs a template of its word (a .npy yellow mask cut from a real countdown, given on the command line:
game pictures are not kept in the repository).
Without columns, use stable edges in normalized [left, top, right, bottom] regions. A profile may set
"rois", or one "roi", plus "edge_threshold" (luma), "min_edges" and "stability" (fraction retained).
"""
import numpy as np

GREEN_PIXELS = 60        # green countdown text in a column
WORD_SCORE = 0.6         # template match of the yellow word
WORD_ROWS = (28, 66)
EMPTY_PIXELS = 5         # fewer strict-yellow pixels than this: no bar, no label
REJOIN_AFTER = 2         # plans in a row with an empty column while others are live
REJOIN_GAP = 6           # plans between two tries
REJOIN_TRIES = 6
BAR_DELTA = 8            # bar pixels gained or lost in one column: a hit, a health pickup, a bomb
BAR_ROWS = (24, 44)      # the health bars at 640x480: above them are the labels and the scenery


class Hud:
    def __init__(self, spec, players, template=None):
        spec = spec or {}
        self.columns = spec.get('columns', 0)
        default = [(0, 0, 1, .18), (0, .80, .33, 1), (.67, .80, 1, 1)]
        self.rois = spec.get('rois') or ([spec['roi']] if 'roi' in spec else default)
        self.edge_threshold = spec.get('edge_threshold', 40)
        self.min_edges = spec.get('min_edges', 12)
        self.stability = spec.get('stability', .55)
        self.visible = False
        self.last_image = None
        self.height = spec.get('height', 70)
        self.players = min(players, self.columns)
        self.template = np.load(str(template)) if template else None
        self.counting = [False] * players
        self.absent = [0] * players
        self.tries = [0] * players
        self.last_try = [-99] * players
        self.plans = 0
        self.episodes = [0] * players
        self.marks = None                  # the last picture's bar counts

    def _columns(self, image):
        top = np.asarray(image.convert('RGB'))[:self.height].astype(np.int16)
        width = top.shape[1] // self.columns
        for p in range(self.players):
            yield p, top[:, p * width:(p + 1) * width]

    def _edges(self, image):
        gray = np.asarray(image.convert('L').resize((320, 240)), dtype=np.int16)
        for left, top, right, bottom in self.rois:
            crop = gray[round(top * 240):round(bottom * 240), round(left * 320):round(right * 320)]
            # Signed edges reject a moving background that happens to have similar density.
            diff = np.concatenate([np.diff(crop, axis=i).ravel() for i in (0, 1)])
            yield np.where(np.abs(diff) >= self.edge_threshold, np.sign(diff), 0)

    def _generic(self, image, update):
        edges = list(self._edges(image))
        visible, hits = False, 0
        for now, old in zip(edges, self.marks or edges):
            count = np.count_nonzero(now)
            retained = np.count_nonzero((now != 0) & (now == old))
            if retained >= self.min_edges and retained >= self.stability * max(count, np.count_nonzero(old)):
                visible = True
                hits += int(np.count_nonzero(now != old) >= BAR_DELTA)
        if update:
            self.last_image, self.marks, self.visible = image, edges, visible
        return visible, hits

    def activity(self, image):
        """Regions with changes around stable edges, or columns with a health change. Only the bar's
        yellow and its red damage flash count, so water, lamps and moving fighters do not read as hits."""
        if not self.columns:
            return self._generic(image, True)[1]
        marks = []
        for _, c in self._columns(image):
            r, g, b = (c[BAR_ROWS[0]:BAR_ROWS[1], :, i] for i in range(3))
            marks.append((int(((r > 200) & (g > 170) & (b < 80)).sum()), int(((r > 190) & (g < 60) & (b < 60)).sum())))
        before, self.marks = self.marks, marks
        if before is None:
            return 0
        return sum(1 for (y0, r0), (y1, r1) in zip(before, marks) if abs(y1 - y0) >= BAR_DELTA or abs(r1 - r0) >= BAR_DELTA)

    def countdowns(self, image):
        """Which players show a Continue countdown now."""
        flags = [False] * len(self.counting)
        if not self.columns:
            return flags
        for p, c in self._columns(image):
            r, g, b = c[..., 0], c[..., 1], c[..., 2]
            green = int(((g > 200) & (r < 50) & (b < 50))[:60].sum()) >= GREEN_PIXELS
            word = 0.0
            if not green and self.template is not None:
                import cv2
                mask = ((r > 150) & (g > 120) & (b < 110)).astype(np.float32)[WORD_ROWS[0]:WORD_ROWS[1]]
                word = float(cv2.matchTemplate(mask, self.template, cv2.TM_CCOEFF_NORMED).max())
            flags[p] = green or word >= WORD_SCORE
        if self.players >= 3 and sum(flags) >= self.players - 1:      # a whole-screen effect, not countdowns
            return [False] * len(self.counting)
        return flags

    def empty(self, image):
        out = [False] * len(self.counting)
        if not self.columns:
            return out
        for p, c in self._columns(image):
            strict = (c[..., 0] > 200) & (c[..., 1] > 170) & (c[..., 2] < 80)
            out[p] = int(strict[8:60].sum()) < EMPTY_PIXELS
        return out

    def hidden(self, image):
        """The reflex can check intermediate frames without changing the activity baseline."""
        if self.columns:
            return all(self.empty(image)[:self.players])
        return not (self.visible if image is self.last_image else self._generic(image, False)[0])

    def new_countdowns(self, image):
        """Players whose countdown appeared since the last call (the reflex: START at once)."""
        flags = self.countdowns(image)
        fresh = {p for p, on in enumerate(flags) if on and not self.counting[p]}
        for p in fresh:
            self.episodes[p] += 1
        self.counting = flags
        return fresh

    def plan_start(self, image):
        """Once per plan: (countdown flags, players to rejoin, columns in use)."""
        self.plans += 1
        fresh = self.new_countdowns(image)
        flags = list(self.counting)
        empty = self.empty(image)
        live = sum(1 for p in range(self.players) if not empty[p])
        rejoin = []
        for p in range(self.players):
            self.absent[p] = self.absent[p] + 1 if empty[p] and not flags[p] else 0
            if (self.absent[p] >= REJOIN_AFTER and live >= 2 and self.tries[p] < REJOIN_TRIES
                    and self.plans - self.last_try[p] >= REJOIN_GAP):
                self.tries[p] += 1
                self.last_try[p] = self.plans
                rejoin.append(p)
        return flags, rejoin, live, fresh
