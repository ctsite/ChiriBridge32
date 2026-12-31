#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The website's demo: the bridge's own page with a made-up bridge behind it,
which runs in the visitor's browser (site/assets/demo.js).

    python3 tools/build_demo.py --out DIR [--version 1.2.3]

Writes DIR/demo/index.html, which takes the script from DIR/assets/.
tools/build_site.py does both for the whole site. The page is the one of
tools/build_web.py, and what the bridge and the robots say at the start is
asked of tools/mock_server.py and its simulated robots, so neither can fall
behind. Only what happens when somebody taps something is written a second
time, in demo.js. The names in the home are those of tools/mock_names.json.

Standard library only, and without Node.js: the page is a little larger than
on a bridge, everywhere the same.
"""

import argparse
import json
import re
import shutil
import sys
import tempfile
import time
from pathlib import Path
from types import SimpleNamespace

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_web  # noqa: E402
import i18n  # noqa: E402
import mock_server as mock  # noqa: E402
import robot as robots  # noqa: E402
import rrmap  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
IP = "192.0.2.42"
SPEED = 10                          # times as fast as real robots
ON_BRIDGE = 2                       # of the account's robots; the others can be added
AT_WORK = 1                         # the one that has begun already
SOURCE = re.search(r'CHB_OTA_URL "https://([^"]+)/release\.json"', (ROOT / "config/user_config.h").read_text("utf-8"))[1]
# What a robot answers without doing anything, besides its settings.
ASKS = ("get_multi_maps_list", "get_network_info", "get_serial_number", "get_timezone", "get_fw_features", "get_current_sound",
        "app_get_init_status", "get_room_mapping")


def runs(cells):
    """[value, how often, value, how often, ...]"""
    out = []
    for v in cells:
        if out and out[-2] == v:
            out[-1] += 1
        else:
            out += [v, 1]
    return out


def floor(f):
    bits = lambda mask: runs(mask[r] >> c & 1 for r in range(f.height) for c in range(f.width))  # noqa: E731
    return {"w": f.width, "h": f.height, "left": f.left, "top": f.top, "dock": [*f.charger, f.charger_angle],
            "cells": runs(f.grid), "rug": runs(f.carpet), "free": [bits(f.mask()), bits(f.mask(True))],
            "nogo": [rrmap.corners(b) for b in f.no_go], "nomop": [rrmap.corners(b) for b in f.no_mop], "walls": f.walls,
            "area": {n: r.area for n, r in f.rooms.items()}}


def said(bridge, name):
    """What the mock answers for the bridge itself, without its web server."""
    out = {}
    h = mock.Handler.__new__(mock.Handler)
    h.server, h._query = SimpleNamespace(bridge=bridge), {}
    h.send = lambda code, data=None, *a, **k: out.update(data=data)
    getattr(h, "get_" + name)()
    return out["data"]


def vacuum(v, n):
    r = v.robot
    asks = {m: r.call(m) for m in ASKS if m not in robots.NEEDS or robots.NEEDS[m] in r.can}
    keep = ("begin", "end", "duration", "area", "error", "complete", "start_type", "clean_type", "finish_reason",
            "dust_collection_status", "avoid_count", "wash_count", "map_flag", "cleaned_area", "rooms", "boxes")
    return {"detail": v.detail(), "can": sorted(r.can), "asks": asks, "flag": n if r.spec.floors > 1 else 0, "newer": v.newer,
            "codes": {"fan": r.fan_list, "water": r.spec.water, "route": r.spec.route},
            "now": {"fan": r.fan, "water": r.water, "route": r.route},
            "settings": r.settings, "volume": r.volume, "led": r.led, "carpet": r.carpet_mode, "dryer": r.dryer,
            "dnd": r.dnd, "dnd_actions": r.dnd_actions, "valley": r.valley, "custom": r.custom, "wear": r.wear,
            "records": [{k: x[k] for k in keep} for x in r.records], "total": r.total, "schedules": v.schedules(),
            "rooms": [[{"id": x.number, "name": x.name} for x in f.rooms.values()] if "rooms" in r.can else []
                      for f in rrmap.FLOORS[:r.spec.floors]]}


def home(code, words, version):
    """Everything one language's demo begins with."""
    mock.one_language(code)
    b = mock.Bridge(mock.parse_scenario("mode=normal,admin=set,vac=charged,speed=0,usage=none"), 80)
    b.version = version
    for dev in b.devices:
        dev["name"] = words["demo_shared"] if dev["id"] in mock.SHARED else dev["name"]
    out = {name: said(b, name) for name in ("bridge", "network", "timezone", "firmware", "mqtt", "bridge_debug")}
    out["info"] = dict(b.info("home", True), ip=IP, wifi_ssid=words["demo_ssid"])
    out["account"] = b.account_view()
    out["status"] = b.bridge_summary()
    out["firmware"].update(source=SOURCE)
    out["bridge"]["network"]["ssid"] = words["demo_ssid"]
    out["bridge"]["firmware"]["built"] = time.strftime("%Y-%m-%d %H:%M:%S")
    out["pairing"] = {}
    for b.platform in ("homekit", "matter"):
        out["pairing"][b.platform] = said(b, "pairing")
    out["networks"] = [dict(n, ssid=ssid) for n, ssid in zip(mock.NETWORKS, (words["demo_ssid"], words["demo_ssid"] + " 5"))]
    out["scenes"] = [[n, name, [[i, method, params] for i, method, params in steps]] for n, name, steps in mock.SCENES]
    # The first four of the account; the bridge has the first of them.
    out["vacs"] = [vacuum(v, n) for n, v in enumerate(b.vacs + [mock.Vac(b, b.devices[3])])][:4]
    unfit = dict(mock.UNFIT[1], name=words["demo_washer"], product="", shared=False, online=True, added=False)
    out["found"] = [dict(x, added=False) for x in said(b, "vacs_found")["found"] if x["fit"] == "ok"][:4] + [unfit]
    return out


def page(words):
    """The bridge's page, with words for what the demo leaves out."""
    with tempfile.TemporaryDirectory() as tmp:
        data = Path(tmp, "i18n")
        shutil.copytree(ROOT / "i18n", data)
        for code in words:
            f = data / "ui" / (code + ".json")
            f.write_text(json.dumps({**json.loads(f.read_text("utf-8")), "e.demo": words[code]["demo_no"], "rej.demo": words[code]["demo_no"]}, ensure_ascii=False), "utf-8")
        text = build_web.build(data, plain=True)[0].decode("utf-8")
    # Not a page to keep on a phone's home screen: it says how only where it has a name for the icon.
    text, n = re.subn(r'<link rel="apple-touch-icon"[^>]*>|<meta (?:class="hsn" )?name="(?:apple-)?(?:mobile-web-app-capable|mobile-web-app-title|application-name)"[^>]*>', "", text)
    if n != 5:
        raise build_web.BuildError("the page's head has other lines for the home screen than the demo knows")
    return text


def build(out, script, version=None, base=i18n.I18N_DIR):
    """script: where demo.js is, seen from the site's root."""
    reg = i18n.load_registry(base)
    words = i18n.load_site(reg, base)
    version = version or (ROOT / "version.txt").read_text("utf-8").strip()
    homes = {code: home(code, words[code], version) for code in words}
    data = {
        "at": int(time.time()), "speed": SPEED, "on": ON_BRIDGE, "at_work": AT_WORK, "needs": robots.NEEDS, "parts": mock.PARTS,
        "blocked": sorted(mock.BLOCKED), "fallback": reg["default"], "match": i18n.detect_table(reg),
        "words": {c: dict({k: words[c]["demo_" + k] for k in ("bar", "back", "reset")},
                          home="../" + reg["by_code"][c]["site"]["dir"], html=reg["by_code"][c]["html"]) for c in words},
        "floors": [floor(f) for f in rrmap.FLOORS], "homes": homes}
    text = page(words)
    if text.count("</head>") != 1:
        raise build_web.BuildError("the page has no single </head>")
    head = ('<meta name="robots" content="noindex"><script>window.CHB_DEMO=%s</script><script src="../%s"></script></head>'
            % (build_web.js_literal(data, sort_keys=False), script))
    (Path(out) / "demo").mkdir(parents=True, exist_ok=True)
    (Path(out) / "demo" / "index.html").write_text(text.replace("</head>", head), "utf-8")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--version", help="the version it says it runs; else that of version.txt")
    a = p.parse_args()
    (a.out / "assets").mkdir(parents=True, exist_ok=True)
    shutil.copyfile(ROOT / "site/assets/demo.js", a.out / "assets/demo.js")
    build(a.out, "assets/demo.js", a.version)
