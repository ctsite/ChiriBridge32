#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Watches a bridge for hours, with visitors that keep it busy.

    python3 test/board/soak.py http://192.0.2.42 --hours 8 --out folder

It only reads: no setting, robot or account is touched, so any bridge can be
watched. With an admin password, put it in a file and pass --password-file.

--load  none   a look every half minute
        light  one open page, as in ordinary use
        heavy  pages opened and closed all the time, several at once, and
               visitors who leave in the middle of a request

samples.jsonl gets a line per look, events.log what happened. The end says
what failed: a restart, low voltage, memory that keeps shrinking, requests
without an answer. Ctrl-C ends it early, with the same report.
"""
import argparse
import base64
import http.client
import json
import os
import random
import socket
import statistics
import sys
import threading
import time
from pathlib import Path
from urllib.parse import urlsplit

SETTLE = 600        # a new start needs memory for things that then stay
# Memory lost per hour, and at least altogether, that counts as a leak, in KB.
LEAK = {"free": ("internal memory", 2, 6), "psram": ("PSRAM", 20, 60)}
SILENT = 60         # seconds without any answer


class Bridge:
    def __init__(self, url, password):
        u = urlsplit(url)
        self.host, self.port, self.password, self.cookie = u.hostname, u.port or 80, password, None
        self.lock = threading.Lock()

    def ask(self, method, path, body=None, timeout=15):
        """(status, body, seconds). Raises OSError or HTTPException without an answer."""
        c = http.client.HTTPConnection(self.host, self.port, timeout=timeout)
        h = {"Content-Type": "application/json", "X-ChiriBridge": "1"} if method != "GET" else {}
        if self.cookie:
            h["Cookie"] = self.cookie
        t = time.monotonic()
        try:
            c.request(method, path, json.dumps(body) if body is not None else ("" if method != "GET" else None), h)
            r = c.getresponse()
            b = r.read()
            if path == "/api/login" and r.status == 200:
                self.cookie = r.getheader("Set-Cookie", "").split(";")[0]
            return r.status, b, time.monotonic() - t
        finally:
            c.close()

    def get(self, path, timeout=15):
        st, b, s = self.ask("GET", path, timeout=timeout)
        if st == 401 and self.password:  # every restart ends the sessions
            with self.lock:
                self.ask("POST", "/api/login", {"password": self.password})
            st, b, s = self.ask("GET", path, timeout=timeout)
        return st, b, s


class Watch:
    def __init__(self, bridge, out, every):
        self.every = every
        self.b, self.out, self.samples, self.events = bridge, out, [], []
        self.times, self.asked, self.lost, self.odd = [], 0, 0, {}
        self.answered, self.longest, self.busy = time.monotonic(), 0.0, threading.Lock()
        self.stop = threading.Event()

    def say(self, what, bad=False):
        line = f"{time.strftime('%m-%d %H:%M:%S')} {'BAD ' if bad else '    '}{what}"
        print(line, flush=True)
        if bad:
            self.events.append(what)
        with open(self.out / "events.log", "a", encoding="utf-8") as f:
            f.write(line + "\n")

    def tried(self, path, f):
        """Counts one request of a visitor: f() gives (status, body, seconds)."""
        try:
            st, body, s = f()
        except (OSError, http.client.HTTPException) as e:
            with self.busy:
                self.asked += 1
                self.lost += 1
                k = f"{path}: {type(e).__name__}"
                self.odd[k] = self.odd.get(k, 0) + 1
            return None
        now = time.monotonic()
        with self.busy:
            self.asked += 1
            self.times.append(s)
            self.longest = max(self.longest, now - self.answered)
            self.answered = now
            if st != 200:
                k = f"{path}: {st}"
                self.odd[k] = self.odd.get(k, 0) + 1
        return body if st == 200 else None

    def look(self):
        body = self.tried("/api/bridge", lambda: self.b.get("/api/bridge"))
        if not body:
            return self.say("no answer to /api/bridge")
        d = json.loads(body)
        r, m, n = d["running"], d["memory"], d["network"]
        s = {"t": round(time.time()), "up": r["uptime_s"], "boot": r["boot_count"], "why": r["restart_reason"], "brownouts": r.get("brownouts", 0),
             "free": m["heap_free"], "min": m["heap_min"], "largest": m["heap_largest"], "psram": m["psram_free"], "rssi": n.get("rssi"),
             "version": d["firmware"]["version"], "platform": d["services"]["platform"]}
        if self.samples:
            p = self.samples[-1]
            if s["boot"] != p["boot"] or s["up"] < p["up"]:
                self.say(f"it restarted: {s['why']}, after {p['up']} s {json.dumps(r['crash']) if r.get('crash') else ''}", True)
                self.keep_log()
            if s["brownouts"] > p["brownouts"]:
                self.say(f"low voltage, {s['brownouts']} times since the power was connected", True)
        self.samples.append(s)
        with open(self.out / "samples.jsonl", "a", encoding="utf-8") as f:
            f.write(json.dumps(s) + "\n")

    def keep_log(self):
        """What the bridge's log says, warnings and errors on their own."""
        try:
            st, body, _ = self.b.get("/api/logs")
        except (OSError, http.client.HTTPException):
            return
        if st != 200:
            return
        lines = json.loads(body)["lines"]
        (self.out / f"log-{time.strftime('%m%d-%H%M%S')}.json").write_text(json.dumps(lines, ensure_ascii=False, indent=0), encoding="utf-8")
        return [x for x in lines if x["lv"] != "I"]

    # ---- Visitors ----

    def socket(self, seconds):
        """An open page's live updates, for so long. True when it was let in."""
        try:
            with socket.create_connection((self.b.host, self.b.port), 10) as s:
                name = self.b.host if self.b.port == 80 else f"{self.b.host}:{self.b.port}"
                s.sendall((f"GET /api/ws HTTP/1.1\r\nHost: {name}\r\nOrigin: http://{name}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\n"
                           f"Sec-WebSocket-Key: {base64.b64encode(os.urandom(16)).decode()}\r\n" + (f"Cookie: {self.b.cookie}\r\n" if self.b.cookie else "") + "\r\n").encode())
                s.settimeout(5)
                first = s.recv(1024)
                end = time.monotonic() + seconds
                while time.monotonic() < end and not self.stop.is_set():
                    try:
                        if not s.recv(4096):
                            break
                    except socket.timeout:
                        pass
                return b" 101 " in first
        except OSError:
            return False

    def page(self):
        for path in ("/", "/api/info", "/api/status", "/api/bridge", "/api/logs"):
            if self.tried(path, lambda: self.b.get(path)) is None:
                self.stop.wait(3)  # as the page does, before it tries again
                return False
        return True

    def leaver(self):
        """Somebody whose phone goes away in the middle of it."""
        try:
            with socket.create_connection((self.b.host, self.b.port), 10) as s:
                s.sendall(random.choice([b"", b"GET / HT", b"GET / HTTP/1.1\r\nHost: x\r\n", f"GET / HTTP/1.1\r\nHost: {self.b.host}\r\n\r\n".encode()]))
                time.sleep(random.uniform(0, 3))
        except OSError:
            pass

    def light(self):
        while not self.stop.is_set():
            if self.page() and not self.socket(300):
                self.stop.wait(3)

    def heavy(self, seed):
        r = random.Random(seed)
        while not self.stop.is_set():
            r.choice([self.page, self.page, self.leaver, lambda: self.socket(r.uniform(1, 40))])()
            self.stop.wait(r.uniform(0, 4))

    # ---- The end ----

    def report(self, load):
        s = self.samples
        if len(s) < 2:
            self.say("too few answers to say anything", True)
            return
        hours = (s[-1]["t"] - s[0]["t"]) / 3600
        # Only the stretch since the last start, once it has settled.
        i = max([k for k in range(1, len(s)) if s[k]["boot"] != s[k - 1]["boot"]] or [0])
        run = [x for x in s[i:] if x["up"] > SETTLE]
        if len(run) > 60:
            # Medians of the first and last quarter: a visitor more or less doesn't count.
            q = len(run) // 4
            for key, (name, slope, loss) in LEAK.items():
                if run[0][key] is None:
                    continue
                a, z = (statistics.median(x[key] for x in part) / 1024 for part in (run[:q], run[-q:]))
                rate = (a - z) / ((run[-1]["t"] - run[0]["t"]) / 3600 * 0.75)
                self.say(f"{name}: {a:.1f} KB free at first, {z:.1f} KB at the end, {-rate:+.2f} KB an hour", a - z > loss and rate > slope)
        else:
            self.say("too short to say whether memory shrinks")
        self.say(f"least free ever {min(x['min'] for x in s) / 1024:.1f} KB, smallest largest block {min(x['largest'] for x in s) / 1024:.1f} KB")
        t = sorted(self.times)
        if t:
            self.say(f"{self.asked} requests, {self.lost} without an answer; half within {t[len(t) // 2] * 1000:.0f} ms, 95 % within {t[int(len(t) * .95)] * 1000:.0f} ms, slowest {t[-1]:.1f} s",
                     self.lost > max(3, self.asked * (.02 if load == "heavy" else .005)))
        self.say(f"longest silence {self.longest:.0f} s", self.longest > SILENT + self.every)
        if self.odd:
            self.say(f"other answers: {self.odd}")
        rssi = [x["rssi"] for x in s if x["rssi"]]
        if rssi:
            self.say(f"Wi-Fi {min(rssi)} to {max(rssi)} dBm")
        for x in reversed(self.keep_log() or []):
            self.say(f"log: {x['t']} {x['lv']} {x['tag']} {x['msg'][:160]}")
        self.say(f"{s[-1]['version']}, {s[-1]['platform']}, load {load}, {hours:.2f} hours: {len(self.events)} failures")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("bridge", help="its address, for example http://192.0.2.42")
    p.add_argument("--hours", type=float, default=1)
    p.add_argument("--load", choices=("none", "light", "heavy"), default="light")
    p.add_argument("--out", type=Path, required=True, help="a folder for what it finds")
    p.add_argument("--password-file", type=Path)
    p.add_argument("--every", type=float, default=30, help="seconds between looks")
    a = p.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    w = Watch(Bridge(a.bridge, a.password_file.read_text().strip() if a.password_file else None), a.out, a.every)
    w.look()
    if not w.samples:
        sys.exit("The bridge doesn't answer, or wants a password.")
    w.say(f"begins: {json.dumps(w.samples[0])}")
    visitors = [w.light] if a.load == "light" else [lambda n=n: w.heavy(n) for n in range(4)] if a.load == "heavy" else []
    for f in visitors:
        threading.Thread(target=f, daemon=True).start()
    end = time.monotonic() + a.hours * 3600
    try:
        while time.monotonic() < end:
            time.sleep(min(a.every, max(0, end - time.monotonic())))
            w.look()
    except KeyboardInterrupt:
        pass
    w.stop.set()
    time.sleep(6)
    w.report(a.load)
    sys.exit(1 if w.events else 0)


if __name__ == "__main__":
    main()
