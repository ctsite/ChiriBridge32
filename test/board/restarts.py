#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Restarts a bridge on a board over and over, and looks at it after every start.

    python3 test/board/restarts.py http://192.0.2.42 --out folder --restarts 10
    python3 test/board/restarts.py http://192.0.2.42 --out folder --platforms 5
    python3 test/board/restarts.py http://192.0.2.42 --out folder --uploads 5 --image chiribridge32.bin

--restarts N   plain restarts
--platforms N  rounds of HomeKit, Matter and off. The platform it had comes
               back at the end, also after a failure or Ctrl-C
--stay MIN     in the first round, keep HomeKit and Matter busy for so long
               each (soak.py's heavy load)
--uploads N    installs this image, each time into the other slot

It waits while somebody watches a live video, and stops at the first failure.
No robot is given a command. With an admin password, put it in a file and pass
--password-file.

starts.jsonl gets a line per start, events.log what happened.
"""
import argparse
import hashlib
import http.client
import json
import signal
import statistics
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from soak import Bridge  # noqa: E402

BACK = 90       # seconds until it answers again
READY = 120     # until the robots and the cloud are there
REST = 20       # between ready and the next restart


class Failed(Exception):
    pass


class Run:
    def __init__(self, bridge, out):
        self.b, self.out, self.starts = bridge, out, []
        self.codes = {}

    def say(self, what):
        line = f"{time.strftime('%m-%d %H:%M:%S')} {what}"
        print(line, flush=True)
        with open(self.out / "events.log", "a", encoding="utf-8") as f:
            f.write(line + "\n")

    def ask(self, path, timeout=15):
        """The answer as JSON, or None without one."""
        try:
            st, body, _ = self.b.get(path, timeout)
            return json.loads(body) if st == 200 else None
        except (OSError, http.client.HTTPException, ValueError):
            return None

    def need(self, path):
        for _ in range(4):
            d = self.ask(path)
            if d is not None:
                return d
            time.sleep(3)
        raise Failed(f"no answer to {path}")

    def send(self, method, path, body=None):
        st, answer, _ = self.b.ask(method, path, body, 30)
        if st == 401 and self.b.password:
            self.b.ask("POST", "/api/login", {"password": self.b.password})
            st, answer, _ = self.b.ask(method, path, body, 30)
        return st, answer

    def nobody_watches(self):
        """Waits until no camera is in use."""
        said = False
        while True:
            busy = False
            for v in self.need("/api/status")["vacs"]:
                try:
                    st, body = self.send("POST", f"/api/vacs/{v['id']}/rpc", {"method": "get_homesec_connect_status"})
                    r = json.loads(body).get("result") if st == 200 else None
                except (OSError, http.client.HTTPException, ValueError):
                    r = None
                if isinstance(r, dict) and r.get("client_id", "none") != "none":
                    busy = True
            if not busy:
                return
            if not said:
                self.say("somebody watches a live video; waiting")
                said = True
            time.sleep(30)

    def state(self):
        b, s = self.need("/api/bridge"), self.need("/api/status")
        return {"boot": b["running"]["boot_count"], "why": b["running"]["restart_reason"], "crash": b["running"].get("crash"),
                "up": b["running"]["uptime_s"], "brownouts": b["running"].get("brownouts", 0),
                "free": b["memory"]["heap_free"], "min": b["memory"]["heap_min"], "largest": b["memory"]["heap_largest"],
                "platform": b["services"]["platform"], "version": b["firmware"]["version"], "slot": self.need("/api/firmware")["slot"],
                "robots": len(s["vacs"]), "home": sum(bool(v.get("local")) for v in s["vacs"]), "cloud": bool(s["account"].get("cloud"))}

    def restart(self, what, do, why, **want):
        """do() makes the bridge restart, and afterwards it must be as wanted."""
        self.nobody_watches()
        was = self.state()
        t = time.monotonic()
        st, answer = do()
        if st not in (200, 202):
            raise Failed(f"{what}: refused with {st} {answer[:100]}")
        asked = time.monotonic() - t
        # Gone for a moment, then back with the next number.
        t = time.monotonic()
        while True:
            d = self.ask("/api/bridge", 1)
            if d and d["running"]["boot_count"] != was["boot"]:
                break
            if time.monotonic() - t > BACK:
                raise Failed(f"{what}: not back after {BACK} s")
            time.sleep(0.2)
        back = time.monotonic() - t
        # A crash shows only on the start right after it, and the log is in RAM.
        n = len(self.starts) + 1
        self.keep(f"start-{n:03d}")
        there = {}
        while True:
            s = self.state()
            ota = self.need("/api/firmware")["ota"]
            now = {"home": s["home"] >= was["home"], "cloud": s["cloud"] >= was["cloud"],
                   # A new image has passed its own test.
                   "firmware": ota["phase"] in ("idle", "done"),
                   "platform": s["platform"] in (None, "off") or self.ask("/api/pairing") is not None}
            for k, v in now.items():
                if v:
                    there.setdefault(k, round(time.monotonic() - t, 1))
            if all(now.values()):
                break
            if time.monotonic() - t > READY:
                raise Failed(f"{what}: after {READY} s still waiting for {[k for k, v in now.items() if not v]}, {ota}")
            time.sleep(1)
        ready = time.monotonic() - t
        time.sleep(REST)
        s = self.state()
        s.update(what=what, asked=round(asked, 1), back=round(back, 1), ready=round(ready, 1), there=there)
        self.starts.append(s)
        with open(self.out / "starts.jsonl", "a", encoding="utf-8") as f:
            f.write(json.dumps(s) + "\n")
        self.say(f"{what}: back after {back:.1f} s, all there after {ready:.0f} s {there}, {s['free'] // 1024} KB free, least {s['min'] // 1024}, largest block {s['largest'] // 1024}")
        want = {"boot": was["boot"] + 1, "why": why, "crash": None, "brownouts": was["brownouts"], "platform": was["platform"],
                "version": was["version"], "slot": was["slot"], "robots": was["robots"], **want}
        wrong = {k: (s[k], v) for k, v in want.items() if s[k] != v}
        if wrong:
            self.keep(f"start-{n:03d}-wrong")
            raise Failed(f"{what}: " + ", ".join(f"{k} is {a}, not {v}" for k, (a, v) in wrong.items()))

    def keep(self, name):
        d = self.ask("/api/logs")
        if d:
            (self.out / f"{name}.json").write_text(json.dumps(d["lines"], ensure_ascii=False, indent=0), encoding="utf-8")

    def platform(self, p):
        self.restart(f"to {p}", lambda: self.send("PUT", "/api/platform", {"platform": p}), "platform_switch", platform=p)
        if p != "off":
            # Only a hash: a pairing code belongs in no file.
            c = self.need("/api/pairing")
            h = hashlib.sha256((c["code"] + c["setup_uri"]).encode()).hexdigest()
            if self.codes.setdefault(p, h) != h:
                raise Failed(f"{p} has another pairing code than before")

    def upload(self, image):
        def do():
            c = http.client.HTTPConnection(self.b.host, self.b.port, timeout=120)
            h = {"Content-Type": "application/octet-stream", "X-ChiriBridge": "1"}
            if self.b.cookie:
                h["Cookie"] = self.b.cookie
            try:
                c.request("POST", "/api/firmware/upload", image, h)
                r = c.getresponse()
                return r.status, r.read()
            finally:
                c.close()
        slot = self.need("/api/firmware")["slot"]
        # Also signs in again, should the last restart have ended the session.
        self.restart("upload", do, "update", slot=next(x for x in ("ota_0", "ota_1") if x != slot), version=self.version(image))

    @staticmethod
    def version(image):
        """From the description every ESP-IDF image has behind its first headers."""
        if len(image) < 288 or image[0] != 0xE9 or image[32:36] != b"\x32\x54\xcd\xab":
            raise Failed("this isn't an ESP-IDF image")
        return image[48:80].split(b"\0")[0].decode()


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("bridge", help="its address, for example http://192.0.2.42")
    p.add_argument("--out", type=Path, required=True, help="a folder for what it finds")
    p.add_argument("--restarts", type=int, default=0)
    p.add_argument("--platforms", type=int, default=0)
    p.add_argument("--stay", type=float, default=0, metavar="MIN")
    p.add_argument("--uploads", type=int, default=0)
    p.add_argument("--image", type=Path)
    p.add_argument("--password-file", type=Path)
    a = p.parse_args()
    if a.uploads and not a.image:
        p.error("--uploads needs --image")
    a.out.mkdir(parents=True, exist_ok=True)
    r = Run(Bridge(a.bridge, a.password_file.read_text().strip() if a.password_file else None), a.out)
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(1))
    failed = None
    first = None
    try:
        image = a.image.read_bytes() if a.uploads else b""
        s = r.state()
        first = s["platform"]
        r.say(f"begins: {json.dumps(s)}")
        for _ in range(a.restarts):
            r.restart("restart", lambda: r.send("POST", "/api/restart"), "restart")
        for n in range(a.platforms):
            for q in ("homekit", "matter", "off"):
                if r.need("/api/bridge")["services"]["platform"] != q:
                    r.platform(q)
                if a.stay and n == 0 and q != "off":
                    r.say(f"{a.stay:g} busy minutes with {q}")
                    c = [sys.executable, str(Path(__file__).resolve().parent / "soak.py"), a.bridge, "--load", "heavy", "--hours", str(a.stay / 60),
                         "--every", "15", "--out", str(a.out / q)]
                    if subprocess.run(c + (["--password-file", str(a.password_file)] if a.password_file else [])).returncode:
                        raise Failed(f"the busy minutes with {q}")
        for _ in range(a.uploads):
            r.upload(image)
    except (Failed, OSError, http.client.HTTPException, KeyError) as e:
        failed = str(e) if isinstance(e, Failed) else repr(e)
        r.say(f"FAILED {failed}")
        r.keep("failed")
    except KeyboardInterrupt:
        r.say("ended early")
    finally:
        try:
            if first and r.need("/api/bridge")["services"]["platform"] != first:
                r.platform(first)
        except (Failed, OSError, http.client.HTTPException, KeyError) as e:
            failed = failed or str(e)
            r.say(f"FAILED to go back to {first}: {e}")
    for what in dict.fromkeys(s["what"] for s in r.starts):
        x = [s for s in r.starts if s["what"] == what]
        r.say(f"{what}, {len(x)} times: back after {statistics.median(s['back'] for s in x):.1f} s, at most {max(s['back'] for s in x):.1f}; "
              f"all there after at most {max(s['ready'] for s in x):.0f} s; at least {min(s['free'] for s in x) // 1024} KB free, "
              f"lowest {min(s['min'] for s in x) // 1024}, largest block at least {min(s['largest'] for s in x) // 1024}")
    r.say(f"{len(r.starts)} starts, " + (f"FAILED: {failed}" if failed else "no failure"))
    sys.exit(bool(failed))


if __name__ == "__main__":
    main()
