"""Compatibility imports for the benchmark rounds' probes and replay scripts.
Nearest existing: tools/blackbox/cycle_guard.py - the guard itself; this keeps its old import name.
"""
from cycle_guard import (CycleGuard, FADE_LUMA, FAMILIES, MOTION_PCT, NUDGES, PIXEL_DELTA,
                         SAME_SCREEN_PCT, STALL_PCT, TABOO_TURNS, THUMB, changed_pct,
                         frame_hash, full_same, hud_same, thumb, transition)

TabooGuard = CycleGuard
