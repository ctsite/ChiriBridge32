#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The firmware in the emulator against the simulated cloud and robots.

    . tools/env.sh && tools/build.sh emulator
    python tools/sim/cloud.py --speed 10     # in one terminal
    python tools/emulator.py --fresh         # in another
    python3 test/emulator/e2e.py [part ...]

Parts run in this order and later ones need the earlier ones on a fresh
bridge: setup, robots, commands, map, rpc, schedules, camera, faults, mqtt,
platform, pauses, overtaken, usage, logs, backup, update. Name some to repeat only those.
update sends the image the build made (CHB_BUILD_ROOT) to the bridge that runs it.
"""
import base64
import gzip
import http.client
import json
import os
import socket
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

from mini_broker import Broker

BRIDGE = "http://127.0.0.1:8033"
CLOUD = "http://127.0.0.1:18081"
failed = []
count = 0


def ok(what, good, more=""):
    global count
    count += 1
    if not good:
        failed.append(what)
        print(f"  FAILED {what} {more}", flush=True)
    return good


def api(method, path, body=None, timeout=30, raw=False):
    """(status, JSON or bytes, headers)"""
    data = body if isinstance(body, bytes) else None if body is None else json.dumps(body).encode()
    q = urllib.request.Request(BRIDGE + path, data=data, method=method)
    # The check of Host wants the bridge's own name or address.
    q.add_header("Host", "chiribridge32-0000.local")
    if method != "GET":
        q.add_header("X-ChiriBridge", "1")
        q.add_header("Content-Type", "application/json")
        if data is None:
            q.data = b""
    try:
        with urllib.request.urlopen(q, timeout=timeout) as r:
            st, b, h = r.status, r.read(), r.headers
    except urllib.error.HTTPError as e:
        st, b, h = e.code, e.read(), e.headers
    if raw:
        return st, b, h
    try:
        return st, json.loads(b) if b else None, h
    except ValueError:
        return st, b, h


def ctl(path, **args):
    with urllib.request.urlopen(f"{CLOUD}/{path}?{urllib.parse.urlencode(args)}", timeout=10) as r:
        return json.loads(r.read())


def until(what, f, s=30, step=0.5):
    end = time.time() + s
    while time.time() < end:
        x = f()
        if x:
            return ok(what, True) and x
        time.sleep(step)
    ok(what, False, f"not within {s} s")
    return None


def vacs():
    return {v["name"]: v for v in api("GET", "/api/status")[1]["vacs"]}


def vac(name="Dusty"):
    return vacs().get(name, {})


def cmd(name, **body):
    return api("POST", f"/api/vacs/{vac(name)['id']}/command", body)


class Events(threading.Thread):
    """The WebSocket's events, as the page hears them."""

    def __init__(self):
        super().__init__(daemon=True)
        host, port = BRIDGE.split("//")[1].split(":")
        self.s = socket.create_connection((host, int(port)), 10)
        self.s.sendall((f"GET /api/ws HTTP/1.1\r\nHost: chiribridge32-0000.local\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                        f"Origin: http://chiribridge32-0000.local\r\nSec-WebSocket-Version: 13\r\n"
                        f"Sec-WebSocket-Key: {base64.b64encode(b'0123456789abcdef').decode()}\r\n\r\n").encode())
        self.f = self.s.makefile("rb")
        self.hello = self.f.readline()
        while self.f.readline().strip():
            pass
        self.s.settimeout(None)
        self.got = []
        self.start()

    def run(self):
        try:
            while True:
                a, b = self.f.read(2)
                n = b & 127
                n = int.from_bytes(self.f.read(2), "big") if n == 126 else int.from_bytes(self.f.read(8), "big") if n == 127 else n
                d = self.f.read(n)
                if a & 15 == 1:
                    self.got.append(json.loads(d))
        except (OSError, ValueError):
            pass

    def seen(self, **want):
        return any(all(e.get(k) == v for k, v in want.items()) for e in self.got)


def part_setup():
    st, i, _ = api("GET", "/api/info")
    ok("info", st == 200 and i["mode"] == "setup" and i["psram"], i)
    ok("reach", api("GET", "/api/reach")[1]["via"] == "home")
    ok("closed before a password", api("GET", "/api/status")[0] == 401)
    st, page, h = api("GET", "/", raw=True)
    ok("page", st == 200 and h["Content-Encoding"] == "gzip" and b"ChiriBridge32" in gzip.decompress(page))
    q = urllib.request.Request(BRIDGE + "/api/admin/decline", data=b"", method="POST")
    try:
        urllib.request.urlopen(q, timeout=10)
        ok("no header, no change", False)
    except urllib.error.HTTPError as e:
        ok("no header, no change", e.code == 403)
    ok("decline a password", api("POST", "/api/admin/decline")[0] == 200)
    ok("time", api("PUT", "/api/time", {"tz_offset_min": 480, "now": int(time.time()), "tz_name": "Asia/Taipei", "tz_rule": "CST-8"})[0] == 200)
    until("clock", lambda: api("GET", "/api/bridge")[1]["running"]["clock_synced"])
    st, r, _ = api("POST", "/api/account/code", {"email": "someone@example.com"}, 60)
    ok("sign-in code", st == 202 and r["step"] == "code_sent", (st, r))
    st, r, _ = api("POST", "/api/account", {"email": "someone@example.com", "code": "000000"}, 60)
    ok("wrong code", st == 410 and r["error"] == "code_wrong", (st, r))
    st, r, _ = api("POST", "/api/account", {"email": "someone@example.com", "code": "123456"}, 60)
    ok("sign in", st == 200 and r["step"] == "ok", (st, r))
    ok("account", api("GET", "/api/status")[1]["account"]["state"] == "ok")


def part_robots():
    st, r, _ = api("GET", "/api/vacs/found?refresh=1", timeout=60)
    f = {v["name"]: v for v in r["found"]}
    ok("found", st == 200 and len(f) == 5, r)
    ok("the washer doesn't fit", f["Floor washer"]["fit"] != "ok")
    ok("the shared one", f["Neighbour's helper"]["shared"])
    ids = [v["id"] for v in r["found"] if v["fit"] == "ok" and not v["shared"]]
    st, r, _ = api("PUT", "/api/vacs", {"ids": ids}, 60)
    ok("add", st == 200 and r["added"] == 3, (st, r))
    until("all answer", lambda: len(vacs()) == 3 and all(v.get("seen_s") is not None for v in vacs().values()), 60)
    until("one at home", lambda: vac()["local"], 60)
    v = vacs()
    ok("others through the cloud", not v["Crumb"]["local"] and not v["Grandpa"]["local"])
    ok("battery and state", all(v[n]["battery"] and v[n]["phase"] != "offline" for n in v), v)
    d = api("GET", f"/api/vacs/{v['Dusty']['id']}")[1]
    ok("detail", len(d["rooms"]) > 3 and "camera" in d["caps"] and "wash" in d["caps"], d["caps"])
    ok("room names", all(x["name"] for x in d["rooms"]), d["rooms"])
    ok("what a new robot shows in Apple Home", {k for k, on in d["show"].items() if on} == {"scenes", "dock", "is_done", "is_stuck"}, d["show"])
    ok("rename", api("PATCH", f"/api/vacs/{d['id']}", {"name": "樓下"})[0] == 200 and "樓下" in vacs())
    ok("and back", api("PATCH", f"/api/vacs/{d['id']}", {"name": "Dusty"})[0] == 200)
    ok("show", api("PATCH", f"/api/vacs/{d['id']}", {"show": {"rooms": True}})[0] == 200)
    ok("shown", api("GET", f"/api/vacs/{d['id']}")[1]["show"]["rooms"])
    st, r, _ = api("GET", "/api/scenes", timeout=60)
    ok("routines", st == 200 and len(r["scenes"]) >= 3, r)


def ready():
    until("all robots answered", lambda: all(v.get("seen_s") is not None for v in vacs().values()), 60)


def part_commands():
    ready()
    e = Events()
    ok("websocket", b"101" in e.hello, e.hello)
    d = api("GET", f"/api/vacs/{vac()['id']}")[1]
    ids = [r["id"] for r in d["rooms"]]
    ok("mode", cmd("Dusty", mode="vacuum")[0] == 202)
    until("mode set", lambda: vac()["mode"] == "vacuum")
    ok("mode again", cmd("Dusty", mode="vacuum_mop")[0] == 202)
    until("mode set again", lambda: vac()["mode"] == "vacuum_mop")
    ok("suction", cmd("Dusty", fan=d["fans"][-2])[0] == 202)
    until("suction set", lambda: vac()["fan"] == d["fans"][-2])
    ok("two rooms", cmd("Dusty", rooms=ids[:2], repeat=1)[0] == 202)
    until("cleans rooms", lambda: vac()["cleaning"] == 3 and vac()["phase"] == "cleaning")
    ok("another room", cmd("Dusty", rooms=ids[2:3])[0] == 202)
    until("that one's name", lambda: vac()["room"] == ids[2] and vac()["phase"] == "cleaning")
    ok("pause", cmd("Dusty", do="pause")[0] == 202)
    until("paused", lambda: vac()["phase"] == "paused")
    ok("resume", cmd("Dusty", do="resume")[0] == 202)
    until("goes on", lambda: vac()["phase"] == "cleaning")
    ok("stop", cmd("Dusty", do="stop")[0] == 202)
    until("stopped", lambda: vac()["cleaning"] == 0)
    ok("dock", cmd("Dusty", do="dock")[0] == 202)
    until("on the dock", lambda: vac()["phase"] in ("charging", "charged", "docked"), 90)
    ok("nonsense", cmd("Dusty", do="fly")[0] == 400)
    ok("no such rooms there", cmd("Grandpa", rooms=[99])[0] in (400, 409))
    ok("the old one", cmd("Grandpa", do="start")[0] == 202)
    until("cleans through the cloud", lambda: vac("Grandpa")["phase"] == "cleaning")
    ok("and back", cmd("Grandpa", do="dock")[0] == 202)
    s = api("GET", "/api/scenes", timeout=60)[1]["scenes"][0]
    ok("routine", api("POST", f"/api/scenes/{s['id']}/run", timeout=60)[0] == 202, s)
    until("routine runs", lambda: any(vac(n).get("cleaning") for n in ("Dusty", "Crumb")))
    for n in ("Dusty", "Crumb"):
        cmd(n, do="stop")
        cmd(n, do="dock")
    ok("events came", e.seen(type="vac") or any("vac" in str(x.get("type")) for x in e.got), e.got[:2])


def part_map():
    for n in ("Dusty", "Grandpa"):
        p = f"/api/vacs/{vac(n)['id']}/map"

        def read():
            st, b, h = api("GET", p, raw=True)
            return (b, h) if st == 200 and b else None
        m = until(f"map of {n}", read, 40)
        if m:
            ok(f"{n}'s map unpacks", gzip.decompress(m[0])[:2] == b"rr", m[0][:20])
            ok(f"{n}'s has a number", int(m[1]["X-Map-Seq"]) > 0)
            ok(f"{n}'s isn't sent twice", api("GET", f"{p}?after={m[1]['X-Map-Seq']}", raw=True)[0] in (200, 204))


def part_rpc():
    v = vac()["id"]

    def rpc(method, params=None, robot=v):
        return api("POST", f"/api/vacs/{robot}/rpc", {"method": method, "params": [] if params is None else params}, 60)
    for m in ("get_consumable", "get_clean_summary", "get_multi_maps_list", "get_dnd_timer", "get_sound_volume", "get_customize_clean_mode",
              "get_dust_collection_mode", "get_wash_towel_mode", "app_get_dryer_setting", "get_child_lock_status", "get_network_info"):
        st, r, _ = rpc(m)
        ok(m, st == 200 and r.get("result") is not None, (st, r))
    ok("volume", rpc("change_sound_volume", [35])[0] == 200 and "35" in json.dumps(rpc("get_sound_volume")[1]))
    for m in ("reset_map", "app_factory_reset", "miIO.ota", "del_map"):
        st, r, _ = rpc(m)
        ok(f"never {m}", st == 403 and r["error"] == "blocked", (st, r))
    st, r, _ = rpc("app_dance")
    ok("unknown", st == 409, (st, r))
    st, r, _ = rpc("get_clean_summary")
    rec = r["result"]["records"] if isinstance(r["result"], dict) else r["result"][3]
    if ok("records", len(rec) > 0, r):
        ok("one record", rpc("get_clean_record", [rec[0]])[0] == 200)
        st, b, _ = api("GET", f"/api/vacs/{v}/records/{rec[0]}/map", raw=True, timeout=60)
        ok("its map", st == 200 and gzip.decompress(b)[:2] == b"rr", (st, b[:80]))


def part_schedules():
    for n in ("Dusty", "Grandpa"):
        p = f"/api/vacs/{vac(n)['id']}/schedules"
        st, r, _ = api("GET", p, timeout=60)
        if not ok(f"{n}'s schedules", st == 200 and len(r["schedules"]) == 2, (st, r)):
            continue
        new = {"h": 6, "m": 45, "days": [1, 3, 5]}
        if n == "Dusty":
            rooms = api("GET", f"/api/vacs/{vac(n)['id']}")[1]["rooms"]
            new |= {"rooms": [rooms[0]["id"]], "mode": "vacuum", "repeat": 1}
        st, r, _ = api("POST", p, new, 90)
        ok(f"{n}: a new one", st == 200, (st, r))

        def mine():
            return [s for s in api("GET", p, timeout=60)[1]["schedules"] if (s["h"], s["m"]) in ((6, 45), (7, 5))]
        s = mine()
        if not ok(f"{n}: it is there", len(s) == 1 and s[0]["days"] == [1, 3, 5] and s[0]["on"], s):
            continue
        ok(f"{n}: off", api("PUT", f"{p}/{urllib.parse.quote(s[0]['id'])}", {"on": False}, 90)[0] == 200 and not mine()[0]["on"])
        st, r, _ = api("PUT", f"{p}/{urllib.parse.quote(mine()[0]['id'])}", new | {"h": 7, "m": 5, "days": [0], "on": True}, 90)
        ok(f"{n}: changed", st == 200, (st, r))
        s = mine()
        ok(f"{n}: once, changed", len(s) == 1 and s[0]["h"] == 7 and s[0]["days"] == [0] and s[0]["on"], s)
        ok(f"{n}: removed", api("DELETE", f"{p}/{urllib.parse.quote(s[0]['id'])}", timeout=90)[0] == 200 and not mine())
    # Saved by half: the robot has it, the cloud not. Nothing may stay.
    p = f"/api/vacs/{vac()['id']}/schedules"
    ctl("fault", job_create=1, robot="top")
    st, r, _ = api("POST", p, {"h": 5, "m": 5, "days": [2]}, 90)
    ok("a failed one is an error", st >= 400, (st, r))
    ok("and leaves nothing", len(api("GET", p, timeout=60)[1]["schedules"]) == 2)


def part_camera():
    v = vac()["id"]
    p = f"/api/vacs/{v}/camera"
    st, r, _ = api("POST", p + "/start", {}, 60)
    ok("camera wants its PIN", st == 403 and r["error"] == "pin_needed", (st, r))
    st, r, _ = api("POST", p + "/start", {"pin": "9999"}, 60)
    ok("wrong PIN", st == 403 and r["error"] == "pin_wrong", (st, r))
    st, r, _ = api("POST", p + "/start", {"pin": "1234", "quality": "HD"}, 60)
    if not ok("camera starts", st == 200 and r["client_id"] and r["turn"]["url"].startswith("turn"), (st, r)):
        return
    sdp = base64.b64encode(json.dumps({"type": "offer", "sdp": "v=0\r\n"}).encode()).decode()
    st, a, _ = api("POST", f"/api/vacs/{v}/rpc", {"method": "send_sdp_to_robot", "params": {"app_sdp": sdp}}, 60)
    ok("offer", st in (200, 409), (st, a))
    ok("alive", api("POST", p + "/alive")[0] == 200)
    ok("camera stops", api("POST", p + "/stop", timeout=60)[0] == 200)
    ok("not remembered", not api("GET", f"/api/vacs/{v}")[1]["camera_pin"])


def part_faults():
    ctl("rejected", clear=1)
    ctl("fault", local_silent="on", robot="top")
    until("the cloud takes over", lambda: not vac()["local"], 60)
    ok("commands still arrive", cmd("Dusty", do="locate")[0] == 202)
    ctl("fault", local_silent="off", robot="top")
    until("home again", lambda: vac()["local"], 120)
    d = api("GET", f"/api/vacs/{vac()['id']}")[1]
    cmd("Dusty", rooms=[d["rooms"][0]["id"]])
    until("cleans", lambda: vac()["phase"] == "cleaning")
    ctl("fault", locked=3, robot="top")
    ok("home while it says locked", cmd("Dusty", do="dock")[0] == 202)
    until("it goes in the end", lambda: vac()["phase"] in ("returning", "charging", "charged", "washing", "emptying", "drying"), 15)
    ctl("fault", error=5, robot="top")
    until("an error shows", lambda: vac()["phase"] == "error" and vac()["error"] == 5, 40)
    ctl("fault", error="off", robot="top")
    until("and goes", lambda: vac()["error"] == 0, 40)
    ctl("fault", offline="on", robot="middle")
    until("offline", lambda: vac("Crumb")["phase"] == "offline", 90)
    ctl("fault", offline="off", robot="middle")
    until("online", lambda: vac("Crumb")["phase"] != "offline", 90)
    ctl("drop")
    until("the cloud's connection is gone", lambda: not api("GET", "/api/status")[1]["account"]["cloud"], 20)
    until("the cloud's connection comes back", lambda: api("GET", "/api/status")[1]["account"]["cloud"], 60)


def part_mqtt():
    st, r, _ = api("PUT", "/api/mqtt", {"enabled": True, "host": ""})
    ok("a broker needs an address", st == 400 and r["error"] == "bad_host", (st, r))
    b = Broker()
    # From inside QEMU this computer is 10.0.2.2.
    ok("MQTT settings", api("PUT", "/api/mqtt", {"enabled": True, "host": "10.0.2.2", "port": b.port, "topic": "chiri_test",
                                                 "discovery": True})[0] == 202)
    ok("the bridge is online", b.wait("tele/chiri_test/LWT", lambda p: p == "Online", timeout=20))
    ok("the page says so", until("connected", lambda: api("GET", "/api/mqtt")[1]["state"] == "connected"))
    m = b.wait("tele/chiri_test/dusty/STATE")
    state = json.loads(m[1]) if m else {}
    ok("a robot's state", m and state["Phase"] and 0 < state["Battery"] <= 100 and state["Online"], m)
    for r in ("dusty", "crumb", "grandpa"):
        ok(f"{r} is online", b.wait(f"tele/chiri_test/{r}/LWT", lambda p: p == "Online"))
    ok("Home Assistant hears of it", b.wait("homeassistant/vacuum/#"))
    found = {t.split("/")[1] for _, t, p, _ in b.messages if t.startswith("homeassistant/") and p}
    ok("each kind of entity", {"vacuum", "sensor", "binary_sensor", "select", "button"} <= found, found)
    broken = [t for _, t, p, _ in b.messages if t.startswith("homeassistant/") and p and not isinstance(json.loads(p), dict)]
    ok("which it can read", not broken, broken)

    def says(command, payload, answer, robot="dusty"):
        n = len(b.messages)
        b.publish(f"cmnd/chiri_test/{robot}/{command}", payload)
        ok(f"{command} {payload}", b.wait(f"stat/chiri_test/{robot}/RESULT", lambda p: json.loads(p) == answer, n),
           [x[1:3] for x in b.messages[n:]])
        return n
    says("Fan", "balanced", {"Fan": "balanced"})
    time.sleep(3)
    n = says("Fan", "turbo", {"Fan": "turbo"})
    ok("the state follows", b.wait("tele/chiri_test/dusty/STATE", lambda p: json.loads(p)["Fan"] == "turbo", n, 20))
    says("Fan", "hurricane", {"Command": "Error", "Error": "bad_value", "Input": "Fan"})
    says("Dance", "now", {"Command": "Error", "Error": "unknown_command", "Input": "Dance"})
    n = says("Action", "start", {"Action": "start"}, "crumb")
    ok("it cleans", b.wait("tele/chiri_test/crumb/STATE", lambda p: json.loads(p)["Phase"] == "cleaning", n, 20))
    n = says("Action", "stop", {"Action": "stop"}, "crumb")
    ok("it stops", b.wait("tele/chiri_test/crumb/STATE", lambda p: json.loads(p)["Phase"] != "cleaning", n, 20))
    says("Action", "dock", {"Action": "dock"}, "crumb")
    says("Rpc", "reset_map", {"Command": "Error", "Error": "blocked", "Input": "Rpc", "Method": "reset_map"})
    n = len(b.messages)
    b.away(True)
    b.publish("cmnd/chiri_test/grandpa/Action", "start", retain=True)
    until("noticed", lambda: api("GET", "/api/mqtt")[1]["state"] != "connected", 20)
    b.away(False)
    ok("it comes back", b.wait("tele/chiri_test/LWT", lambda p: p == "Online", n, 60))
    time.sleep(2)
    ok("a command kept from meanwhile does nothing", vac("Grandpa").get("phase") != "cleaning")
    ok("MQTT off", api("PUT", "/api/mqtt", {"enabled": False})[0] == 202)
    ok("offline said", b.wait("tele/chiri_test/LWT", lambda p: p == "Offline", n))
    b.close()


def info(**want):
    try:
        i = api("GET", "/api/info", timeout=2)[1]
    except OSError:
        return None
    return i if i and all(i.get(k) == v for k, v in want.items()) else None


def restarted(what, f):
    """f makes the bridge restart: it is gone for a moment and comes back."""
    n = api("GET", "/api/bridge")[1]["running"]["boot_count"]
    ok(what, f()[0] in (200, 202))

    def again():
        try:
            return api("GET", "/api/bridge", timeout=2)[1]["running"]["boot_count"] > n
        except (OSError, KeyError, TypeError):
            return False
    until("it restarts", again, 40)


def part_platform():
    ok("no platform yet", api("POST", "/api/platform/start")[0] in (200, 409))
    codes = {}
    for p in ("homekit", "matter"):
        now = info()["platform"]
        if now is None:
            ok(f"choose {p}", api("PUT", "/api/platform", {"platform": p})[0] == 200)
            ok(f"start {p}", api("POST", "/api/platform/start", timeout=60)[0] == 200)
        elif now != p:
            restarted(f"change to {p}", lambda p=p: api("PUT", "/api/platform", {"platform": p}))
            if info()["mode"] == "setup":
                api("POST", "/api/platform/start", timeout=60)
        c = until(f"{p}'s code", lambda: (lambda r: r[1] if r[0] == 200 else None)(api("GET", "/api/pairing")), 30)
        ok(f"{p}'s QR code", c and c["platform"] == p and c["code"] and c["setup_uri"].startswith("X-HM://" if p == "homekit" else "MT:") and
           c["qr"]["size"] >= 21 and not c["paired"], c)
        codes[p] = (c["code"], c["setup_uri"])
        log = json.dumps(api("GET", "/api/logs")[1])
        ok(f"{p}'s code isn't in the log", not [x for x in codes[p] if x in log or x.replace("-", "") in log])
        m = api("GET", "/api/bridge")[1]["memory"]
        print(f"  {p}: {m['heap_free'] // 1024} KB of internal memory free, at least {m['heap_min'] // 1024}, largest block {m['heap_largest'] // 1024}")
        ok(f"{p} leaves memory", m["heap_free"] > 50000, m)
        ok(f"robots work with {p}", len(vacs()) == 3)

    # Neither of them.
    def off(what):
        b = api("GET", "/api/bridge")[1]
        m = b["memory"]
        ok(f"{what}: off", info()["platform"] == "off" and b["services"]["platform"] == "off" and b["services"]["controllers"] == 0, b["services"])
        ok(f"{what}: nothing to pair with", [api(*x)[0] for x in (("GET", "/api/pairing"), ("DELETE", "/api/pairing"), ("POST", "/api/platform/start"))] == [409] * 3)
        ok(f"{what}: robots work", until("the robots answer", lambda: len(vacs()) == 3 and vac().get("seen_s") is not None, 60))
        print(f"  off: {m['heap_free'] // 1024} KB of internal memory free, largest block {m['heap_largest'] // 1024}")
    ok("nothing unknown", api("PUT", "/api/platform", {"platform": "of"})[0] == 400 and api("PUT", "/api/platform", {"platform": ""})[0] == 400)
    restarted("both off", lambda: api("PUT", "/api/platform", {"platform": "off"}))
    off("after a restart")
    ok("off already", api("PUT", "/api/platform", {"platform": "off"})[0] == 200 and api("GET", "/api/info")[0] == 200)
    if info()["mode"] == "setup":
        ok("setup ends", api("POST", "/api/setup/finish")[0] == 200 and info()["mode"] == "normal")
    ok("only once", api("POST", "/api/setup/finish")[0] == 403)
    kept = api("POST", "/api/backup", {}, raw=True)[1]
    restarted("HomeKit again", lambda: api("PUT", "/api/platform", {"platform": "homekit"}))
    c = until("its code", lambda: (lambda r: r[1] if r[0] == 200 else None)(api("GET", "/api/pairing")), 30)
    ok("the same code as before", c and (c["code"], c["setup_uri"]) == codes["homekit"], c)
    restarted("a backup made while off", lambda: api("POST", "/api/restore", kept))
    off("after restoring")
    restarted("HomeKit for the rest", lambda: api("PUT", "/api/platform", {"platform": "homekit"}))
    until("it runs", lambda: api("GET", "/api/pairing")[0] == 200, 30)


def part_pauses():
    """Requests that stop in the middle: they may go on, but not hold up everybody else."""
    host, port = BRIDGE.removeprefix("http://").split(":")

    def begin(head, body=b""):
        s = socket.create_connection((host, int(port)), 10)
        s.sendall(head.encode() + body)
        time.sleep(0.3)
        return s

    def waited(what, most):
        t = time.monotonic()
        st = api("GET", "/api/info")[0]
        t = time.monotonic() - t
        ok(f"{what} keeps others waiting for {t:.1f} s", st == 200 and t < most, f"at most {most} s")
    s = begin("")
    waited("a connection without a request", 1)
    s.close()
    s = begin("GET / HT")
    waited("half a request", 5)
    s.close()
    data = b'{"signed_only": true}'
    head = (f"PUT /api/firmware HTTP/1.1\r\nHost: chiribridge32-0000.local\r\nX-ChiriBridge: 1\r\nContent-Type: application/json\r\nContent-Length: {len(data)}\r\n\r\n")
    s = begin(head, data[:5])
    time.sleep(4)
    s.sendall(data[5:])
    s.settimeout(10)
    ok("a body with a pause in it arrives", b" 200 " in s.recv(1024).split(b"\r\n")[0] + b" ")
    s.close()
    s = begin(head, data[:5])
    waited("a body that never ends", 17)
    s.close()


def part_overtaken():
    """A robot reports a change while the bridge still waits for its last answer."""
    until("the robot answers", lambda: vac().get("seen_s") is not None, 60)
    ctl("fault", slow=6, robot="top")
    page = Events()  # a page that opens makes the bridge read at once
    time.sleep(1)
    page.s.shutdown(socket.SHUT_RDWR)
    ctl("fault", error=5, robot="top")
    until("the change shows with the next answer", lambda: vac()["error"] == 5, 20)
    ctl("fault", slow=0, robot="top")
    ctl("fault", error="off", robot="top")
    until("and goes", lambda: vac()["error"] == 0, 40)


def part_usage():
    """Usage statistics: nothing without a yes, a report soon after one, and nothing after a no."""
    def usage(**put):
        st, r, _ = api("PUT", "/api/usage", put) if put else api("GET", "/api/usage")
        return ok(f"usage statistics {put}", st == 200, f"{st} {r}") and r
    until("the bridge knows whose version it runs", lambda: "share" in (info().get("usage") or {}), 60)
    ok("nobody has answered yet", info()["usage"] == {"share": None, "seen": False}, info()["usage"])
    r = usage()["report"]
    ok("there is no number before a yes", r["id"] is None, r)
    ok("its robots", r["robots"] == len(vacs()) == sum(m["robots"] for m in r["models"]), r)
    usage(seen=True)
    time.sleep(20)
    ok("asked, but not answered: nothing is sent", ctl("reports") == [] and info()["usage"]["share"] is None)
    usage(share=True)
    until("the first report", lambda: len(ctl("reports")) == 1, 60)
    got, now = (ctl("reports") or [{}])[0], usage()
    ok("it is what the page shows", got.get("report") == "first" and got.get("id") and now["last_sent"] and
       {**got, "report": 0, "uptime_h": 0} == {**now["report"], "report": 0, "uptime_h": 0}, [got, now])
    restarted("a restart that was asked for", lambda: api("POST", "/api/restart"))
    until("the answer outlives it", lambda: (info().get("usage") or {}).get("share") is True, 60)
    after = usage()["report"]
    # QEMU calls every start "power on"; test_usage tests the reasons.
    ok("the restart is counted", sum(after["restarts"].values()) == 1 and after["id"] == got.get("id"), after)
    off = usage(share=False)
    ok("a no takes the number away", off["share"] is False and off["report"]["id"] is None and not off["last_sent"], off)
    ok("one report, no more", len(ctl("reports")) == 1)


def part_logs():
    st, r, _ = api("GET", "/api/logs")
    ok("logs", st == 200 and r["lines"])
    bad = [x for x in r["lines"] if x["lv"] == "E"]
    for x in bad[:20]:
        print("  log:", x["t"], x["tag"], x["msg"])
    b = api("GET", "/api/bridge")[1]
    print("  memory:", b["memory"])
    ok("no crash", "crash" not in b["running"], b["running"])
    rej = ctl("rejected")
    ok("the cloud turned nothing down", not rej if isinstance(rej, list) else not rej.get("rejected", rej), json.dumps(rej)[:1500])


def part_backup():
    st, b, _ = api("POST", "/api/backup", {}, raw=True)
    j = json.loads(b)
    ok("backup", st == 200 and "Dusty" in b.decode(), (st, b[:200]))
    st, r, _ = api("POST", "/api/restore/check", b)
    ok("it is one", st == 200 and r["same_bridge"] and r["vacs"], (st, r))
    ok("something else isn't", api("POST", "/api/restore/check", b'{"a": 1}')[0] == 400)
    ok("restore", api("POST", "/api/restore", b)[0] == 202)
    time.sleep(3)

    def back():
        try:
            return api("GET", "/api/info", timeout=2)[1]
        except OSError:
            return None
    until("back after restoring", back, 40)
    until("with its robots", lambda: len(vacs()) == 3 and vac().get("seen_s") is not None, 60)
    return j


def slowly(data):
    yield data[:20000]
    time.sleep(8)
    yield data[20000:]


def upload(data, size=None):
    q = urllib.request.Request(BRIDGE + "/api/firmware/upload", data=data, method="POST", headers={
        "Host": "chiribridge32-0000.local", "X-ChiriBridge": "1", "Content-Type": "application/octet-stream"})
    if size:
        q.add_header("Content-Length", str(size))
    try:
        with urllib.request.urlopen(q, timeout=60) as r:
            return r.status, json.loads(r.read() or b"null")
    except urllib.error.HTTPError as e:
        return e.code, json.loads(e.read())
    except OSError as e:  # a refused upload may end before all of it is sent
        return 0, {"error": str(e)}


def part_update():
    c = http.client.HTTPConnection("127.0.0.1", 8033, timeout=90)
    said = []
    # The bridge has no use for this body, and looks outside, so any answer will do.
    for method, path, body in (("POST", "/api/firmware/check", b'{"a":1}'), ("GET", "/api/firmware", None)):
        c.request(method, path, body, {"Host": "chiribridge32-0000.local", "X-ChiriBridge": "1", "Content-Type": "application/json"})
        r = c.getresponse()
        said.append((r.status, json.loads(r.read())))
    c.close()
    ok("a body nobody read isn't the next request", said[0][0] in (200, 502) and said[1][0] == 200, said)
    if said[0][0] == 200:  # the update server is in reach
        ok("this version is known to be official", said[0][1]["back"] is False, said[0][1])
    built = Path(os.environ.get("CHB_BUILD_ROOT", Path(__file__).resolve().parents[2] / "build")) / "emulator"
    image = (built / "chiribridge32.bin").read_bytes()
    unsigned = (built / "chiribridge32-unsigned.bin").read_bytes()
    slot = api("GET", "/api/firmware")[1]["slot"]
    ok("official versions only", api("PUT", "/api/firmware", {"signed_only": True})[1]["signed_only"] is True)
    changed = bytearray(image)
    changed[len(changed) // 2] ^= 1
    for what, data, error in (("something else", b"\x00" * 5000, "not_firmware"), ("unsigned", unsigned, "unsigned"),
                              ("half of it", image[:len(image) // 2], "damaged"), ("a changed byte", bytes(changed), "damaged")):
        st, r = upload(data)
        ok(f"{what} is refused", st == 400 and r["error"] == error, (st, r))
    st, r = upload(slowly(image[:len(image) // 8]), len(image) // 8)
    ok("a pause doesn't end an upload", st == 400 and r["error"] == "damaged", (st, r))
    ok("the same version runs on", api("GET", "/api/firmware")[1]["slot"] == slot)
    restarted("the signed one is taken", lambda: upload(image))
    ok("from the other slot", api("GET", "/api/firmware")[1]["slot"] != slot, slot)
    until("it passed its test", lambda: api("GET", "/api/firmware")[1]["ota"]["phase"] in ("done", "idle"), 90)
    ok("with its settings", len(vacs()) == 3)


PARTS = ["setup", "robots", "commands", "map", "rpc", "schedules", "camera", "faults", "mqtt", "platform", "pauses", "overtaken", "usage", "logs", "backup", "update"]


def main():
    for p in sys.argv[1:] or PARTS:
        t = time.time()
        n = len(failed)
        try:
            globals()["part_" + p]()
        except Exception as e:  # one part's end isn't the others'
            import traceback
            failed.append(p)
            print(f"  FAILED {p}: {e!r}\n   ", traceback.format_exc().splitlines()[-3].strip())
        print(f"{p}: {'ok' if len(failed) == n else 'FAILED'} ({time.time() - t:.0f} s)", flush=True)
    print(f"{count} checks, {len(failed)} failed" + "".join(f"\n  {f}" for f in failed))
    sys.exit(bool(failed))


if __name__ == "__main__":
    main()
