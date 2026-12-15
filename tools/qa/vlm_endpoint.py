"""One OpenAI-compatible model endpoint: its address, whether it is up, its kept-open connections.
Nearest existing: tools/qa/vlm_explore.py - names one URL for a request; it keeps no health.

The pool in vlm_workers holds its lock around usable(), load() and mark(); health() and post()
talk to the network and are called without it.
"""
import http.client
import time
from urllib.parse import urlsplit

CHAT = "/chat/completions"
BACKOFF_CAP = 30.0


class Endpoint:
    """url: host:port, a base (with any path prefix) or the full .../chat/completions, http or https."""

    def __init__(self, url):
        parts = urlsplit(url if "://" in url else "http://" + url)
        if parts.scheme not in ("http", "https") or not parts.hostname:
            raise ValueError(f"not a model endpoint: {url!r}")
        self.url, self.host = url, parts.hostname
        self.secure = parts.scheme == "https"
        self.port = parts.port or (443 if self.secure else 80)
        path = parts.path.rstrip("/")
        if path.endswith(CHAT):
            post, base = path, path[:-len(CHAT)]
        else:
            post, base = path + (CHAT if path.endswith("/v1") else "/v1" + CHAT), path
        self.post_path = post + ("?" + parts.query if parts.query else "")
        self.health_path = (base[:-3] if base.endswith("/v1") else base) + "/health"
        self.in_flight = self.failures = 0
        self.retry_at = self.ewma = 0.0
        self.checked = False
        self.idle = []

    def usable(self, now, slots):
        """slots is the server's parallel count. One request more may be sent, so that it waits at the server
        and starts as a slot frees, not an ssh round trip later."""
        if self.failures:  # half open: one trial after the back-off
            return now >= self.retry_at and self.in_flight == 0
        return self.in_flight < slots + 1

    def load(self, slots):
        """Smaller is better: healthy, then fewest in flight, then fastest of late."""
        return self.failures > 0, self.in_flight / slots, self.ewma

    def mark(self, ok):
        """Open the circuit with exponential back-off on failure; close it on success."""
        if ok:
            self.failures, self.retry_at = 0, 0.0
        else:
            self.failures += 1
            self.checked = False
            self.retry_at = time.monotonic() + min(BACKOFF_CAP, 0.5 * 2 ** min(self.failures, 10))

    def timed(self, seconds):
        self.ewma = seconds if not self.ewma else 0.8 * self.ewma + 0.2 * seconds

    def _connect(self, timeout):
        connect = http.client.HTTPSConnection if self.secure else http.client.HTTPConnection
        return connect(self.host, self.port, timeout=timeout)

    def health(self, timeout=3.0):
        """GET /health. A server without that route counts as up."""
        link = self._connect(timeout)
        try:
            link.request("GET", self.health_path)
            return link.getresponse().status in (200, 404, 405)
        except (OSError, http.client.HTTPException):
            return False
        finally:
            link.close()

    def post(self, body, timeout):
        """(status, data). A kept-open connection the server closed is replaced once, uncounted."""
        while True:
            try:
                link, reused = self.idle.pop(), True
            except IndexError:
                link, reused = self._connect(timeout), False
            try:
                link.request("POST", self.post_path, body, {"Content-Type": "application/json"})
                response = link.getresponse()
                data = response.read()
            except (ConnectionError, http.client.BadStatusLine):
                link.close()
                if reused:
                    continue
                raise
            except BaseException:
                link.close()
                raise
            self.idle.append(link)
            return response.status, data

    def close(self):
        while self.idle:
            self.idle.pop().close()
