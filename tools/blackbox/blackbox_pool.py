"""Shared client pool for llama-server endpoints (run them with --parallel K --cont-batching).
Nearest existing: tools/qa/vlm_workers.py - a future-based pool for port explorers; this one blocks the caller.

Per endpoint: at most K+1 requests in flight, persistent keep-alive connections, health and
least-loaded routing. Across windows: deficit-fair priority queue. Identical requests
(same frame and prompt) are answered once, by SHA-256. A hedged request stays on the first
endpoint (its slot keeps the prompt cached) and goes to a second one only when that is slow.
"""
import copy
import hashlib
import http.client
import json
import queue
import threading
import time
from collections import OrderedDict
from urllib.parse import urlsplit

CHAT = '/v1/chat/completions'


class PoolError(RuntimeError):
    pass


class Endpoint:
    def __init__(self, url, parallel):
        parts = urlsplit(url if '://' in url else 'http://' + url)
        if parts.scheme not in ('http', 'https') or not parts.hostname:
            raise ValueError('expected an HTTP or HTTPS endpoint')
        self.https = parts.scheme == 'https'
        self.prefix = parts.path.rstrip('/')
        self.url = url
        self.host = parts.hostname
        self.port = parts.port or (443 if self.https else 80)
        self.limit = parallel + 1
        self.in_flight = 0
        self.failures = 0
        self.retry_at = 0.0
        self.ewma = 0.0
        self.served = 0
        self.idle = []

    def connect(self, timeout):
        cls = http.client.HTTPSConnection if self.https else http.client.HTTPConnection
        return cls(self.host, self.port, timeout=timeout)

    def usable(self, now):
        if self.failures:
            # Half open: one trial request after the back-off.
            return now >= self.retry_at and self.in_flight == 0
        return self.in_flight < self.limit

    def load(self):
        return (self.failures > 0, self.in_flight / self.limit, self.ewma)


class VlmEndpointPool:
    def __init__(self, urls, parallel=2, timeout=35.0, cache_size=512, attempts=3):
        if not urls:
            raise ValueError('no endpoints')
        self.endpoints = [Endpoint(u, parallel) for u in urls]
        self.timeout = timeout
        self.attempts = max(attempts, len(self.endpoints) + 1)
        self.cache = OrderedDict()
        self.cache_size = cache_size
        self.pending = {}
        self.waiting = []
        self.service = {}
        self.clock = 0.0
        self.seq = 0
        self.cv = threading.Condition()
        self.stats = dict(requests=0, cache_hits=0, coalesced=0, retries=0, hedged=0, hedge_wins=0)

    def slots(self):
        """Requests the pool keeps in flight: each endpoint's slots and one waiting behind them."""
        return sum(e.limit for e in self.endpoints)

    def parallel_slots(self):
        """Server slots across all endpoints."""
        return sum(e.limit - 1 for e in self.endpoints)

    # ---- health ----
    def check(self, timeout=3.0):
        """GET /health on every endpoint. Returns the healthy URLs."""
        good = []
        for e in self.endpoints:
            conn = e.connect(timeout)
            try:
                conn.request('GET', e.prefix + '/health')
                ok = conn.getresponse().status == 200
            except (OSError, http.client.HTTPException):
                ok = False
            finally:
                conn.close()
            with self.cv:
                self._mark(e, ok)
                self.cv.notify_all()
            if ok:
                good.append(e.url)
        return good

    def erase_slots(self, timeout=5.0):
        """POST /slots/{id}?action=erase on every slot, so the next request on each slot
        reuses no tokens. Needs no server restart. Returns one record per slot."""
        done = []
        for e in self.endpoints:
            for slot in range(e.limit - 1):
                conn = e.connect(timeout)
                start = time.monotonic()
                try:
                    conn.request('POST', f'{e.prefix}/slots/{slot}?action=erase', b'{}',
                                 {'Content-Type': 'application/json'})
                    response = conn.getresponse()
                    data = response.read()
                finally:
                    conn.close()
                if response.status != 200:
                    raise PoolError(f'{e.url} slot {slot} erase HTTP {response.status}: {data[:200]!r}')
                done.append(dict(endpoint=e.url, slot=slot, reply=json.loads(data),
                                 ms=(time.monotonic() - start) * 1000))
        return done

    def _mark(self, endpoint, ok):
        if ok:
            endpoint.failures = 0
            endpoint.retry_at = 0.0
        else:
            endpoint.failures += 1
            endpoint.retry_at = time.monotonic() + min(30.0, 0.5 * 2 ** endpoint.failures)

    # ---- scheduling ----
    def _acquire(self, session, priority, avoid, deadline, prefer=None):
        with self.cv:
            # A session that was idle cannot bank more than one request of credit.
            self.service[session] = max(self.service.get(session, 0.0), self.clock - 1.0)
            self.seq += 1
            ticket = (priority, session, self.seq)
            self.waiting.append(ticket)
            try:
                while True:
                    now = time.monotonic()
                    first = min(self.waiting, key=lambda t: (t[0], self.service[t[1]], t[2]))
                    free = [e for e in self.endpoints if e.usable(now)]
                    if now < deadline and first is ticket and free:
                        others = [e for e in free if e not in avoid]
                        chosen = prefer if prefer in (others or free) else min(others or free, key=Endpoint.load)
                        chosen.in_flight += 1
                        self.clock = max(self.clock, self.service[session])
                        self.service[session] += 1.0
                        return chosen
                    if now >= deadline:
                        states = {e.url: (e.in_flight, e.failures) for e in self.endpoints}
                        raise PoolError(f'no endpoint free before the deadline: {states}')
                    self.cv.wait(min(0.05, deadline - now))
            finally:
                self.waiting.remove(ticket)
                self.cv.notify_all()

    def _release(self, endpoint, session, ok, seconds):
        with self.cv:
            endpoint.in_flight -= 1
            self._mark(endpoint, ok)
            if ok:
                endpoint.served += 1
                endpoint.ewma = seconds if not endpoint.ewma else 0.8 * endpoint.ewma + 0.2 * seconds
                # Charge real time: the dispatch charge of 1.0 is corrected to seconds.
                self.service[session] += seconds - 1.0
            else:
                self.service[session] -= 1.0
            self.cv.notify_all()

    # ---- transport ----
    def _remaining(self, deadline):
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError('request deadline expired')
        return min(self.timeout, remaining)

    def _post(self, endpoint, body, deadline):
        """One POST on a kept-alive connection; a stale reused socket is retried once."""
        for attempt in range(2):
            timeout = self._remaining(deadline)
            with self.cv:
                conn = endpoint.idle.pop() if endpoint.idle else None
            reused = conn is not None
            if conn is None:
                conn = endpoint.connect(timeout)
            try:
                conn.timeout = timeout
                if conn.sock is not None:
                    conn.sock.settimeout(timeout)
                conn.request('POST', endpoint.prefix + CHAT, body, {'Content-Type': 'application/json'})
                if conn.sock is not None:
                    conn.sock.settimeout(self._remaining(deadline))
                response = conn.getresponse()
                if conn.sock is not None:
                    conn.sock.settimeout(self._remaining(deadline))
                data = response.read()
                self._remaining(deadline)
            except (ConnectionError, http.client.RemoteDisconnected):
                conn.close()
                if reused and not attempt:
                    continue
                raise
            except (OSError, http.client.HTTPException):
                conn.close()
                raise
            with self.cv:
                endpoint.idle.append(conn)
            return response.status, data

    def _send(self, session, priority, body, parse, deadline, avoid=(), prefer=None, picked=None):
        tried = list(avoid)
        last = None
        for attempt in range(self.attempts):
            queued = time.monotonic()
            endpoint = self._acquire(session, priority, tried, deadline, prefer)
            if picked is not None:
                picked.append(endpoint)
            start = time.monotonic()
            ok = False
            try:
                status, data = self._post(endpoint, body, deadline)
                if status >= 500:
                    last = PoolError(f'{endpoint.url} HTTP {status}')
                elif status != 200:
                    ok = True
                    raise PoolError(f'{endpoint.url} HTTP {status}: {data[:200]!r}')
                else:
                    ok = True
                    reply = json.loads(data)
                    value = parse(reply) if parse else reply
                    seconds = time.monotonic() - start
                    info = dict(endpoint=endpoint.url, latency_ms=seconds * 1000,
                                queue_ms=(start - queued) * 1000, cached=False)
                    return value, info
            except (OSError, http.client.HTTPException) as error:
                last = error
            finally:
                self._release(endpoint, session, ok, time.monotonic() - start)
            tried.append(endpoint)
            with self.cv:
                self.stats['retries'] += 1
        raise PoolError(f'request failed on every attempt: {last!r}')

    def _hedged(self, session, priority, body, parse, deadline, hedge):
        """The first endpoint gets the request; if it has not answered after hedge seconds another gets it too, and
        the first good answer wins (the slower one is left to finish)."""
        results, picked = queue.Queue(), []
        primary = self.endpoints[0]
        payload = json.loads(body)
        if 'id_slot' in payload:            # the named slot is the primary's: elsewhere it is another run's
            payload['id_slot'] = -1
        spare = json.dumps(payload).encode()
        with self.cv:                       # still busy with a stalled request: do not queue behind it
            first = primary if not primary.in_flight else None

        def go(name, avoid, prefer):
            try:
                sent_body = body if prefer is primary else spare
                results.put((True, self._send(name, priority, sent_body, parse, deadline, avoid, prefer, picked)))
            except Exception as error:
                results.put((False, error))

        threading.Thread(target=go, args=(session, (), first), daemon=True).start()
        sent, got = 1, None
        try:
            got = results.get(timeout=hedge)
        except queue.Empty:
            with self.cv:
                self.stats['hedged'] += 1
            threading.Thread(target=go, args=(session + '~hedge', tuple(picked), None), daemon=True).start()
            sent = 2
        for _ in range(sent):
            if got is None:
                got = results.get(timeout=max(.1, deadline - time.monotonic()) + 1)
            ok, value = got
            if ok:
                if sent == 2 and value[1]['endpoint'] != primary.url:
                    with self.cv:
                        self.stats['hedge_wins'] += 1
                return value
            got = None
        raise PoolError(f'hedged request failed on every endpoint: {value!r}')

    # ---- public ----
    def ask(self, session, payload, parse=None, priority=1, hedge=None):
        """Returns (parsed reply, info). parse() may raise; bad replies are never cached."""
        # Never sort keys: the server writes its answer in the schema's property order.
        deadline = time.monotonic() + self.timeout * 2
        body = json.dumps(payload).encode()
        cacheable = payload.get('temperature', 0) == 0 and self.cache_size > 0
        key = hashlib.sha256(body).hexdigest() if cacheable else None
        waited = False
        while cacheable:
            with self.cv:
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    raise PoolError('timed out waiting for an identical request')
                if key in self.cache:
                    self.cache.move_to_end(key)
                    self.stats['coalesced' if waited else 'cache_hits'] += 1
                    info = dict(endpoint=None, latency_ms=0.0, queue_ms=0.0, cached=True)
                    return copy.deepcopy(self.cache[key]), info
                other = self.pending.get(key)
                if other is None:
                    self.pending[key] = threading.Event()
                    break
            waited = True
            if not other.wait(remaining):
                raise PoolError('timed out waiting for an identical request')
        try:
            if hedge and len(self.endpoints) > 1:
                value, info = self._hedged(session, priority, body, parse, deadline, hedge)
            else:
                value, info = self._send(session, priority, body, parse, deadline)
            with self.cv:
                self.stats['requests'] += 1
                if cacheable:
                    self.cache[key] = copy.deepcopy(value)
                    while len(self.cache) > self.cache_size:
                        self.cache.popitem(last=False)
            return value, info
        finally:
            if cacheable:
                with self.cv:
                    self.pending.pop(key).set()

    def close(self):
        with self.cv:
            for e in self.endpoints:
                while e.idle:
                    e.idle.pop().close()
