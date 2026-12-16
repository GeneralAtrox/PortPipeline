"""A stand-in for VlmEndpointPool that answers from a seeded script, to test the team runner without a model.
Nearest existing: tools/blackbox/blackbox_pool.py - the real pool; this has its ask() signature and returns the same
(parsed reply, info) pair, with a reply shaped like llama-server's so joint_parser() runs on it.

Modes: 'scripted' picks a seeded mix of walking and attacks per player; 'clone' gives every player the same plan (X),
to prove the director breaks cloning; 'stuck' plans WAIT, to prove the director orders a march.
"""
import random
import json
import re
import time

MIX = ['RIGHT', 'RIGHT_X', 'X', 'B', 'A', 'UP_RIGHT', 'DOWN_RIGHT', 'A_B', 'RIGHT_B', 'LEFT_X', 'LEFT']


class MockPool:
    def __init__(self, mode='scripted', seed=7, delay=0.0):
        self.mode, self.delay = mode, delay
        self.rng = random.Random(seed)
        self.stats = dict(requests=0)
        self.endpoints = []

    def check(self, timeout=3.0):
        return ['mock']

    def ask(self, session, payload, parse=None, priority=1, hedge=None):
        self.stats['requests'] += 1
        grammar = payload['grammar']
        players = len(re.findall(r'p\d\\":', grammar))
        first = grammar.split('p1\\":')[1].split('p2')[0].split('\n')[0]
        beats = len(re.findall(r'\b(?:approach|action)\b', first))
        fixed = {'clone': 'X', 'stuck': 'WAIT'}.get(self.mode)
        answer = dict(s='play')
        for p in range(players):
            answer[f'p{p + 1}'] = ' '.join(fixed or self.rng.choice(MIX) for _ in range(beats))
        if self.delay:
            time.sleep(self.delay)
        reply = dict(choices=[dict(message=dict(content=json.dumps(answer)))])
        return parse(reply), dict(endpoint='mock', latency_ms=self.delay * 1000, queue_ms=0.0, cached=False)

    def close(self):
        pass
