#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A fake ChiriBridge32 for working on the web UI without hardware.

    python3 tools/mock_server.py [--port 8080] [--scenario key=value,...]

Builds the page with tools/build_web.py, serves it, and answers the whole
HTTP API of docs/http-api.md, including the /api/ws WebSocket, with made-up
data. The robots are those of tools/sim/robot.py: they drive, draw their map
and run down their battery, and what a page tells them to do they do. There
is no cloud in between; for the bridge's own firmware against a simulated
cloud see docs/testing.md. Standard library only.

Every value here is fake: the network names, the 192.0.2.x (TEST-NET-1)
addresses, the 02:00:00 MAC addresses, the pairing codes and the versions.
The account takes any address with the code 123456, or any password but
"wrong"; the camera's PIN is 1234.

Hotspot or home network: a request to http://localhost:<port> counts as
coming from the setup hotspot, and one to http://127.0.0.1:<port> as coming
from the home network. The bridge reports 127.0.0.1:<port> as its home
address, so the "joined" screen's automatic move can be acted out in one
desktop browser. Override with via=hotspot or via=home.

Scenarios pick how things are and the outcome of each action. Set them with
--scenario, or while running with GET /api/mock?key=value (from the address
bar) or POST /api/mock {"key": "value"}. GET /api/mock/reset starts over.
"""

import argparse
import base64
import hashlib
import json
import os
import random
import re
import socket
import struct
import subprocess
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, unquote, urlsplit

# The shared modules; no bytecode cache in the source tree.
sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(1, str(Path(__file__).resolve().parent / "sim"))
import i18n  # noqa: E402
import robot as robots  # noqa: E402
import rrmap  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
DIST = ROOT / "web" / "dist"
I18N_SRC = i18n.I18N_DIR

SCENARIOS = {
    "mode": (["setup", "normal"], "start in setup mode or after setup"),
    "admin": (["unset", "set", "declined"], "admin password already set (password: chiribridge), or declined"),
    "via": (["auto", "hotspot", "home"], "where requests come from; auto: by host name"),
    "wifi": (["ok", "wrong_password", "not_found", "no_ip"], "outcome of joining Wi-Fi"),
    "account": (["ok", "none", "expired", "rejected", "code_wrong", "too_many", "terms", "unreachable", "failed",
                 "no_memory"], "after setup: signed in, not, or expired; the others are how signing in ends"),
    "found": (["ok", "empty", "unfit", "unreachable"],
              "the account's devices: robots, none, only some that can't be used, or no answer"),
    "vacs": (["3", "0", "1", "6"], "robots on the bridge after setup; with 6, one is shared and one never answered"),
    "vac": (["charged", "charging", "cleaning", "rooms", "paused", "returning", "stuck", "idle", "offline", "dust",
             "wash", "dry"], "what the first robot does at the start (speed=0 keeps it there)"),
    "error": (["5"], "the error code of vac=stuck; any number"),
    "dock_error": (["0", "34", "38", "39", "42", "44", "46", "53"], "the first robot's dock error; any number"),
    "map": (["ok", "busy", "none", "offline"], "the maps: read, in use by the app, none yet, or no way to the cloud"),
    "local": (["yes", "cloud"], "robots answer on the home network, or through the cloud, which needs the account"),
    "command": (["ok", "refused", "timeout"], "what robots do when told something; asking them always works"),
    "camera": (["ok", "in_use", "no_turn"], "live video: starts, somebody else watches, or starts without a relay"),
    "speed": (["1", "10", "60", "0"], "how fast the robots live; any number, 0 stops them"),
    "psram": (["yes", "no"], "a board with PSRAM, or one that can't serve robots"),
    "platform": (["homekit", "matter", "off", "none"], "the platform after setup; none: nothing was chosen"),
    "platforms": (["both", "homekit"], "image with Matter, or HomeKit only, chosen from the start"),
    "start": (["ok", "failed"], "starting the platform at the pairing screen"),
    "update": (["none", "available", "check_failed"], "the bridge's daily look, and Check for Updates"),
    "upload": (["auto", "ok", "unsigned", "bad_signature", "damaged", "install_failed", "wrong_chip", "wrong_build",
                "not_firmware"], "firmware upload; auto: by content (0xE9 first byte, else not_firmware)"),
    "build": (["official", "own"], "the running version is the project's, or somebody's own, which may go back"),
    "channels": (["both", "stable"], "update channels offered: Stable and Beta, or Stable only, as a build of one's own may"),
    "size": (["known", "unknown"], "Install: download size known, or not (pct null)"),
    "sessions": (["drop", "keep"], "whether a restart ends login sessions"),
    "mqtt": (["ok", "error"], "MQTT connection result"),
    "usage": (["off", "ask", "again", "unanswered", "on", "checking", "none"],
              "usage statistics: off, never asked, answered before a report told more, asked but not answered, on, the bridge still finding "
              "out whose version it runs, or a build without them"),
    "usage_save": (["ok", "fail"], "saving the choice about usage statistics"),
    "power": (["steady", "brownouts", "crash"], "the last restart: a normal one, low voltage, or a crash"),
    "ws": (["on", "off"], "live updates over /api/ws, or refused so the page falls back to polling"),
}
DEFAULTS = {k: v[0][0] for k, v in SCENARIOS.items()}
NUMBERS = {"error", "dock_error", "speed"}  # take any number besides the ones listed

ADMIN_PASSWORD = "chiribridge"
CAMERA_PIN = "1234"
BRIDGE_ID = "7F3A"
# Matter fabrics once paired: Apple Home's two (the home, and the iPhone's
# own list), plus Google Home after setup.
FABRICS = [
    {"id": 1, "vendor_id": 0x1349, "label": "Home"},
    {"id": 2, "vendor_id": 0x1384, "label": ""},
    {"id": 3, "vendor_id": 0x6006, "label": "Google Home"},
]
VERSION = "0.1.0"
PREVIOUS = "0.0.9"
# What each channel offers: its latest version and that version's notes.
RELEASES = {
    "stable": ("0.2.0", ["Mock release note: faster maps", "Mock release note: new log lines",
                         "Mock release note: fixes a made-up bug"]),
    "beta": ("0.3.0-beta.1", ["Mock beta note: a new robot to try", "Mock beta note: schedules for each room"]),
}
HOSTNAME = "chiribridge32-%s" % BRIDGE_ID.lower()
HOTSPOT_NET = (0xC0A80400, 0xFFFFFF00)
OTA_BUSY = ("download", "upload", "verify", "restart", "confirm")

NETWORKS = [
    {"ssid": "Home Network", "rssi": -48, "level": 3, "secure": True, "channel": 6},
    {"ssid": "Home Network IoT", "rssi": -55, "level": 3, "secure": True, "channel": 6},
    {"ssid": "我家的網路", "rssi": -63, "level": 2, "secure": True, "channel": 11},
    {"ssid": "ゲストWi-Fi", "rssi": -69, "level": 2, "secure": True, "channel": 1},
    {"ssid": "A Very Long Network Name That Does Not Fit On One Line", "rssi": -74, "level": 1, "secure": True,
     "channel": 3},
    {"ssid": "Open Network", "rssi": -80, "level": 1, "secure": False, "channel": 1},
]

# Rooms get their names from people, who mix languages.
FLOOR_NAMES = ("一樓", "Upstairs")
ROOM_NAMES = (("客廳", "Kitchen", "餐廳", "Hallway", "主臥室", "Bathroom", "書房"),
              ("Bedroom", "小孩房", "Landing", "浴室", "Guest room"))


def name_rooms(floors, rooms):
    for floor, name, names in zip(rrmap.FLOORS, floors, rooms):
        floor.name = name
        for number, room in zip(sorted(floor.rooms), names):
            floor.rooms[number].name = room


name_rooms(FLOOR_NAMES, ROOM_NAMES)

VACS_MAX = 6
SCHEDS_MAX = 24
# The account's devices: ID, name, simulated model, what it does at the start (the first robot: scenario "vac").
DEVICES = [
    ("mockSaros10aaaaaaaaaa1", "樓下", "a147", None),
    ("mockQ7Maxbbbbbbbbbbbb2", "Crumb", "a38", "rooms"),
    ("mockS5cccccccccccccc3", "Old Dusty", "s5", "charging"),
    ("mockSharedddddddddddd4", "Neighbour's robot", "a38", "charged"),
    ("mockAtticeeeeeeeeeeee5", "Attic", "s5", "offline"),
    ("mockUpstairsfffffffff6", "Upstairs", "a147", "dry"),
]
SHARED = {"mockSharedddddddddddd4"}
UNFIT = [
    {"id": "mockOtherProtocolaaaa7", "name": "Office", "model": "roborock.vacuum.sc05", "fit": "other_protocol"},
    {"id": "mockWetDryaaaaaaaaaaa8", "name": "Floor washer", "model": "roborock.wetdryvac.a56",
     "fit": "not_a_vacuum"},
]
HOW = {"fan_power": 103, "water_box_mode": 235, "mop_mode": 300, "repeat": 1, "source": 101}
SCENES = [
    (501, "晚餐後", [(0, "do_scenes_segments", {"data": [dict(HOW, segs=[{"sid": 17}, {"sid": 18}])],
                                              "source": 101})]),
    (502, "Vacuum everywhere", [(0, "do_scenes_app_start", [dict(HOW, water_box_mode=200)]),
                                (1, "do_scenes_app_start", [dict(HOW, water_box_mode=200)])]),
    (503, "Before guests come, the kitchen and the hallway twice",
     [(1, "do_scenes_segments", {"data": [dict(HOW, water_box_mode=203, repeat=2, segs=[{"sid": 17}, {"sid": 19}])],
                                 "source": 101})]),
]


# --names: a home whose people use one language, for pictures.
ONE_LANGUAGE = json.loads((Path(__file__).resolve().parent / "mock_names.json").read_text(encoding="utf-8"))


def one_language(lang):
    n = ONE_LANGUAGE[lang]
    name_rooms(n["floors"], n["rooms"])
    DEVICES[:3] = [(d[0], name, *d[2:]) for d, name in zip(DEVICES, n["robots"])]
    SCENES[:] = [(s[0], name, *s[2:]) for s, name in zip(SCENES, n["routines"])]


def now():
    return time.time()


def version_key(v):
    """Release order as the firmware compares (chb_version_compare): a pre-release sorts before its release."""
    core, _, pre = v.partition("-")
    nums = [int(x) if x.isdigit() else 0 for x in core.split(".")]
    return (nums, 0 if pre else 1, [int(x) if x.isdigit() else x for x in pre.split(".")] if pre else [])


def fake_qr(size, seed):
    """A QR-looking module matrix: finder patterns, timing lines and noise.

    It doesn't scan; it shows whether the page draws the matrix the right
    way round (three finders, dark module next to the bottom-left one).
    """
    rnd = random.Random(seed)
    g = [[rnd.random() < 0.45 for _ in range(size)] for _ in range(size)]

    def finder(ox, oy):
        for y in range(-1, 8):
            for x in range(-1, 8):
                X, Y = ox + x, oy + y
                if 0 <= X < size and 0 <= Y < size:
                    r = max(abs(x - 3), abs(y - 3))
                    g[Y][X] = 0 <= x < 7 and 0 <= y < 7 and (r == 3 or r <= 1)

    finder(0, 0)
    finder(size - 7, 0)
    finder(0, size - 7)
    for i in range(8, size - 8):
        g[6][i] = g[i][6] = i % 2 == 0
    g[size - 8][8] = True
    rows = bytearray()
    for y in range(size):
        for b in range(0, size, 8):
            byte = 0
            for i in range(8):
                x = b + i
                byte = (byte << 1) | (1 if x < size and g[y][x] else 0)
            rows.append(byte)
    return base64.b64encode(bytes(rows)).decode()

# ---- Robots, as the firmware sees them -----------------------------------------
#
# The rules of components/chb_rr/src/rr_model.c, for the three models here.

CAPS = ("rooms", "mop", "mop_only", "route", "custom", "smart", "slider", "sequence", "camera", "dust", "wash", "dry",
        "carpet", "child_lock", "led", "flow_led", "collision", "valley", "progress", "super_wash", "smart_wash",
        "remote")
MODES = ("vacuum", "vacuum_mop", "mop", "custom", "smart")
MODE_NEEDS = {"vacuum_mop": "mop", "mop": "mop_only", "custom": "custom", "smart": "smart"}
KINDS = {"a147": {"shake", "maxplus", "pure", "video"}, "a38": {"water"}, "s5": {"ask_rooms"}}

SHOWS = ("rooms", "scenes", "dock", "locate", "dust", "wash", "dry", "is_cleaning", "is_docked", "is_done", "is_stuck",
         "care")
SHOW_NEEDS = {"rooms", "dust", "wash", "dry"}  # only with the ability of that name

PARTS = (("main_brush", "main_brush_work_time", 300 * 3600), ("side_brush", "side_brush_work_time", 200 * 3600),
         ("filter", "filter_work_time", 150 * 3600), ("sensors", "sensor_dirty_time", 30 * 3600),
         ("strainer", "strainer_work_times", 150), ("dock_brush", "cleaning_brush_work_times", 300),
         ("roller", "moproller_work_time", 300 * 3600))

PHASES = {2: "idle", 3: "idle", 10: "paused", 6: "returning", 15: "returning", 26: "returning", 6310: "returning",
          22: "emptying", 23: "washing", 25: "washing", 202: "drying", 29: "mapping", 16: "going", 4: "driven",
          7: "driven", 39: "driven", 9: "error", 12: "error", 101: "offline"}
PHASES.update(dict.fromkeys((5, 11, 17, 18, *range(6301, 6310)), "cleaning"))
MOVES = {"cleaning", "returning", "mapping", "going", "driven"}
DOCKED = {"charging", "charged", "emptying", "washing", "drying"}

DOS = ("start", "pause", "resume", "stop", "dock", "locate", "spot", "dust", "dust_stop", "wash", "wash_stop", "dry",
       "dry_stop")
# rr_method_ok(): what the bridge never passes on.
BLOCKED = set(
    "app_delete_wifi app_factory_reset factory_reset del_map reset_map use_new_map use_old_map recover_map "
    "recover_multi_map manual_segment_map save_furnitures set_homesec_password reset_homesec_password "
    "enable_homesec_voice user_upload_log enable_log_upload matter.reset del_clean_record del_clean_record_map_v2 "
    "del_fluid_record set_fds_endpoint set_timezone miIO.config_router miIO.ota miIO.reboot miIO.restore reboot "
    "dnld_install_sound upload_photo upload_data_for_debug_mode set_mop_motor_status start_edit_map end_edit_map "
    "save_map merge_segment split_segment name_segment name_multi_map manual_bak_map set_switch_map_mode".split())
# rr_method_once(): never sent twice, so that silence isn't taken for a refusal.
ONCE = set(
    "app_rc_move app_rc_start app_rc_stop app_rc_end find_me test_sound_volume check_homesec_password "
    "start_camera_preview set_server_timer app_start app_segment_clean "
    "app_zoned_clean app_goto_target app_spot".split())
RPC_STATUS = {"blocked": 403, "timeout": 504}  # the others 409


def method_ok(method):
    return bool(re.match(r"^[A-Za-z0-9_.]{1,47}$", method)) and not method.startswith("miIO.") and \
        method not in BLOCKED


def abilities(model, init, dock):
    """(caps, fans, waters, routes) of a robot, from what it answers to app_get_init_status."""
    k = KINDS[model]
    init = init[0] if isinstance(init, list) else init
    ids, low = init.get("feature_info") or [], int(init.get("new_feature_info") or 0)
    text = init.get("new_feature_info_str") or "0"
    high = int(text, 16)
    bit = lambda n: low >> n & 1  # noqa: E731
    more = lambda n: high >> n & 1  # noqa: E731
    route = "shake" in k or bit(18)
    wash = dock > 0 and dock not in (1, 5)
    has = {"remote": True, "rooms": "ask_rooms" not in k or 116 in ids, "mop": bool(k & {"water", "shake"}),
           "route": route, "custom": "shake" in k, "smart": more(55), "slider": more(106), "sequence": more(93),
           "camera": bit(3) and "video" in k, "dust": dock > 0 and dock != 2, "wash": wash,
           "dry": wash and (dock > 3 or bit(47)), "carpet": bit(9), "child_lock": bit(8), "led": 119 in ids,
           "flow_led": bit(24), "collision": bit(27), "valley": bit(45), "progress": more(1),
           "super_wash": more(15) and not more(34), "smart_wash": more(34)}
    has["mop_only"] = has["mop"] and "pure" in k
    fans = [101, 102, 103, 104] + ([108] if "maxplus" in k else []) + [105]
    waters = []
    if has["mop"]:
        waters = [200, 221, 225, 230, 235, 240, 245, 250] if has["slider"] else [200, 201, 202, 203]
    routes = []
    if route:
        routes = ([304] if more(8) else []) + [300] + ([] if more(108) else [301]) + ([303] if bit(41) else [])
    return [c for c in CAPS if has.get(c)], fans, waters, routes


def in_state(model, what, speed, error, **more):
    """A robot that was told to do something a while ago, and is at it now."""
    start = now()
    ago = {"cleaning": 1200, "rooms": 420, "paused": 1500, "returning": 600, "stuck": 900, "idle": 500}.get(what, 0)
    r = robots.Robot(model, now=start - ago, pin=CAMERA_PIN, **more)

    def tell(method, params=(), after=0):
        r.call(method, params if isinstance(params, dict) else list(params), start - ago + after)
    if what in ("cleaning", "paused", "returning", "stuck", "idle"):
        tell("app_start")
    if what == "rooms":
        tell("app_segment_clean", [{"segments": [17, 18, 16], "repeat": 1}])
    elif what == "paused":
        tell("app_pause", after=1100)
    elif what == "returning":
        tell("app_charge", after=600)
    elif what == "idle":
        tell("app_stop", after=480)
    elif what == "stuck":
        r.tick(start - 60)
        r.set_fault("error", error)
    elif what == "charging":
        r.set_fault("battery", 43)
    elif what == "dust":
        tell("app_start_collect_dust")
    elif what == "wash":
        tell("app_start_wash")
    elif what == "dry":
        tell("app_set_dryer_status", {"status": 1})
    r.tick(start)
    r.speed = speed
    return r


class Vac:
    """A robot on the bridge: what components/chb_core keeps of one."""

    def __init__(self, bridge, dev):
        self.b, self.dev = bridge, dev
        self.id, self.robot, self.model = dev["id"], dev["robot"], dev["model"]
        self.name = dev["name"]
        self.show = set()
        self.slug = self.make_slug()
        init = self.robot.call("app_get_init_status")
        dock = self.robot.call("get_status")[0].get("dock_type", -1)
        self.caps, self.fans, self.waters, self.routes = abilities(self.model, init, dock)
        self.newer = bool((init[0] if isinstance(init, list) else init)["local_info"].get("featureset", 0) & 1)
        self.boot()

    def boot(self):
        """What the bridge forgets when it restarts."""
        self.st, self.seen, self.phase, self.local = None, None, "offline", False
        self.room, self.one_room, self.one_room_at = 0, 0, 0
        self.stopped, self.done_at = False, None
        self.poll_at = now() + 0.5
        self.rooms = []
        self.map_state, self.map_blob, self.map_seq, self.map_at = None, None, 0, 0
        self.map_until = self.map_next = 0

    def make_slug(self):
        words = re.findall(r"[a-z0-9]+", self.name.lower())
        text = "_".join(words)[:24]
        if len(re.sub("_", "", text)) < 3:
            text = "robot_" + re.sub(r"[^a-z0-9]", "_", self.id[-6:].lower())
        taken = {v.slug for v in self.b.vacs}
        return next(s for s in [text] + ["%s_%d" % (text, n) for n in range(2, 9)] if s not in taken)

    def reached(self):
        """"local", "cloud", or "" for a robot that doesn't answer."""
        if self.dev["off"]:
            return ""
        if self.b.sc["local"] == "yes":
            return "local"
        return "cloud" if self.b.cloud() else ""

    def ask(self, method, params=None):
        """(how it went, the answer), the first as chb_rpc_name() says it."""
        if not self.reached():
            return "offline", None
        ends = self.b.sc["command"]
        if not method.startswith(("get_", "app_get_")) and ends != "ok":
            if ends == "timeout":
                time.sleep(3)
                return "timeout", None
            return "refused", {"code": -10007, "message": "action locked"}
        with self.b.lock:
            if method.startswith(("app_start", "app_segment", "app_zoned", "app_stop", "app_charge", "resume_")):
                # Nobody is there to free a stuck robot, so the button does that as well.
                self.robot.set_fault("error", 0)
            try:
                said = self.robot.call(method, [] if params is None else params)
            except robots.RobotError as e:
                return "refused", {"code": e.code, "message": e.message}
        if said in ("unknown_method", ["unknown_method"]):
            return "unknown", None
        return "ok", said

    # ---- Its state ----

    def read(self):
        """get_status, as the bridge asks for it every few seconds; whether something changed."""
        way = self.reached()
        if not way:
            changed = self.phase != "offline"
            if changed:
                self.b.log("W", "core", "%s doesn't answer" % self.slug)
            self.phase, self.room = "offline", 0
            return changed
        s = self.robot.call("get_status")[0]
        dss = s.get("dss", 0)
        tanks = {} if dss <= 0 else {"clean": dss >> 2 & 3 != 1, "dirty": dss >> 4 & 3 != 1, "bag": dss >> 6 & 3 != 1}
        if dss > 0 and dss >> 10 & 3 in (1, 2):
            tanks["fluid"] = dss >> 10 & 3 == 2
        flag = s.get("map_status", 63 << 2) >> 2
        st = {"state": s["state"], "battery": s.get("battery"), "error": s.get("error_code", 0),
              "dock_error": s.get("dock_error_status", 0), "fan": s.get("fan_power"), "water": s.get("water_box_mode"),
              "route": s.get("mop_mode"), "cleaning": s.get("in_cleaning", 0), "progress": s.get("clean_percent"),
              "area_cm2": s.get("clean_area", 0) // 100, "time_s": s.get("clean_time", 0),
              "map": None if flag == 63 else flag, "dock": s.get("dock_type"),
              "mop_on": s.get("water_box_carriage_status", 0) > 0, "locked": s.get("lock_status", 0) > 0,
              "tanks": tanks, "parts": self.parts()}
        if s["state"] in (8, 100):
            phase = "drying" if s.get("dry_status") else \
                "charged" if s["state"] == 100 or st["battery"] >= 100 else "charging"
        else:
            phase = PHASES.get(s["state"]) or ("error" if st["error"] else "busy")
        was, before, room = self.st, self.phase, self.room
        done = was and was["cleaning"] and not st["cleaning"] and not self.stopped and not st["error"] and \
            (phase == "returning" or phase in DOCKED)
        if done:
            self.done_at = now()
            self.b.log("I", "core", "%s finished cleaning" % self.slug)
        if st["cleaning"] and not (was and was["cleaning"]):
            self.stopped = False
        self.room = self.one_room if st["cleaning"] == 3 else 0
        if st["cleaning"] != 3 and now() > self.one_room_at + 30:
            self.one_room = 0
        if phase in MOVES and before not in MOVES:
            self.map_next = 0
        changed = done or st != was or phase != before or room != self.room or self.local != (way == "local")
        self.st, self.phase, self.seen, self.local = st, phase, now(), way == "local"
        rooms = self.read_rooms()
        if rooms != self.rooms:
            self.rooms = rooms
            self.map_next = 0
            self.b.emit({"type": "rooms", "id": self.id})
        return changed

    def read_rooms(self):
        said = self.robot.call("get_room_mapping")
        if not isinstance(said, list):
            return []
        names = {str(r.iot_id): r.name for f in rrmap.FLOORS for r in f.rooms.values()}
        return [{"id": m[0], "name": names.get(str(m[1]), "Room %d" % m[0])} for m in said if isinstance(m, list)]

    def parts(self):
        used, out = self.robot.call("get_consumable")[0], {}
        for name, key, life in PARTS:
            if key in used:
                share = used[key] / life
                out[name] = 0 if share >= 1 else int(100 - share * 100 + 0.5)
        return out

    def mode(self, fan, water, route):
        if fan == 110 or water == 209 or route == 306:
            return "smart"
        if fan == 106 or water == 204 or route == 302:
            return "custom"
        if "mop" not in self.caps or water == 200:
            return "vacuum"
        if water is None:
            return ""
        return "mop" if fan == 105 and "mop_only" in self.caps else "vacuum_mop"

    def modes(self):
        return [m for m in MODES if m not in MODE_NEEDS or MODE_NEEDS[m] in self.caps]

    def codes(self, mode, fan, water, route):
        """The codes that select a mode, keeping what fits of the current ones."""
        if mode in ("custom", "smart"):
            fan, water, route = (106, 204, 302) if mode == "custom" else (110, 209, 306)
        else:
            slider = "slider" in self.caps
            wet = water is not None and (220 < water <= 250 if slider else water != 200 and water in self.waters)
            if mode == "mop":
                fan = 105
            elif fan == 105 or fan not in self.fans:
                fan = 102
            water = 200 if mode == "vacuum" else water if wet else 235 if slider else 202
            if mode == "vacuum" or route not in self.routes:
                route = 300
        return fan, water if "mop" in self.caps else None, route if "route" in self.caps else None

    def summary(self):
        d = {"id": self.id, "name": self.name, "model": "roborock.vacuum." + self.model,
             "product": self.robot.spec.title, "shared": self.id in SHARED, "local": self.local,
             "seen_s": None if self.seen is None else int(now() - self.seen), "phase": self.phase}
        if self.seen is None:
            return d  # nothing is known yet
        st = dict(self.st)
        tanks, parts = st.pop("tanks"), st.pop("parts")
        d.update(st, mode=self.mode(st["fan"], st["water"], st["route"]), room=self.room or None, tanks=tanks,
                 parts=parts, done_s=None if self.done_at is None else int(now() - self.done_at))
        return d

    def detail(self):
        possible = [s for s in SHOWS if s not in SHOW_NEEDS or s in self.caps]
        d = dict(self.summary(), serial=self.robot.serial, firmware=self.robot.spec.firmware,
                 ip=self.robot.ip if self.local else "", caps=self.caps, modes=self.modes(), fans=self.fans,
                 waters=self.waters, routes=self.routes, rooms=self.rooms,
                 show={s: s in self.show for s in possible}, mqtt_topic="%s/%s" % (self.b.mqtt_topic(), self.slug))
        if "camera" in self.caps:
            d["camera_pin"] = self.id in self.b.pins
        return d

    # ---- Commands ----

    def command(self, d):
        """What POST /command holds, as requests to the robot: (name, how, steps). None: it can't do that."""
        st = self.st or {}
        if "do" in d:
            what, ability = d["do"], d["do"].partition("_")[0]
            if ability in ("dust", "wash", "dry") and ability not in self.caps:
                return None
            if what in ("start", "resume"):
                self.stopped = False
                if self.phase == "paused" or (self.phase == "error" and st["cleaning"]):
                    return what, "all", [({3: "resume_segment_clean", 2: "resume_zoned_clean"}.get(
                        st["cleaning"], "app_start"), None)]
                return (what, "all", [("app_start", None)]) if what == "start" else None
            if what in ("stop", "dock"):
                self.stopped = True
            if what == "dock":
                # On its way back, or washing the mop there, it ends the clean only when told to.
                stop = st["cleaning"] != 0 if self.phase in ("returning", "washing") else self.phase in MOVES
                return what, "maybe" if stop else "all", [("app_stop", None)] * stop + [("app_charge", None)]
            method, params = {
                "pause": ("app_pause", None), "stop": ("app_stop", None), "locate": ("find_me", None),
                "spot": ("app_spot", None), "dust": ("app_start_collect_dust", None),
                "dust_stop": ("app_stop_collect_dust", None), "wash": ("app_start_wash", None),
                "wash_stop": ("app_stop_wash", None), "dry": ("app_set_dryer_status", {"status": 1}),
                "dry_stop": ("app_set_dryer_status", {"status": 0})}[what]
            return what, "all", [(method, params)]
        if "rooms" in d:
            if "rooms" not in self.caps:
                return None
            self.stopped = False
            self.one_room, self.one_room_at = d["rooms"][0] if len(d["rooms"]) == 1 else 0, now()
            entry = {"segments": d["rooms"]}
            repeat = d.get("repeat")
            if isinstance(repeat, (int, float)) and repeat > 0:
                entry["repeat"] = min(int(repeat), 3)
            under_way = bool(st.get("cleaning"))
            return "clean_rooms", "maybe" if under_way else "all", \
                [("app_stop", None)] * under_way + [("app_segment_clean", [entry])]
        fan, water, route = (d.get(k) for k in ("fan", "water", "route"))
        how, steps = "all", []
        if "mode" in d:
            if d["mode"] not in self.modes():
                return None
            fan, water, route = self.codes(d["mode"], st.get("fan"), st.get("water"), st.get("route"))
            if None not in (fan, water, route):
                how = "else"
                steps.append(("set_clean_motor_mode", [{"fan_power": fan, "water_box_mode": water,
                                                        "mop_mode": route}]))
        elif (fan is not None and fan not in self.fans) or (route is not None and route not in self.routes) or \
                (water is not None and water not in self.waters
                 and not ("slider" in self.caps and 221 <= water <= 250)):
            return None
        for method, code in (("set_custom_mode", fan), ("set_water_box_custom_mode", water), ("set_mop_mode", route)):
            if code is not None:
                steps.append((method, [code]))
        return "mode" if "mode" in d else "codes", how, steps

    def carry_out(self, name, how, steps):
        """Sends them one after the other. "maybe": the first may fail; "else": the rest only if it does."""
        refused = False
        for i, (method, params) in enumerate(steps):
            went, _ = self.ask(method, params)
            if went == "ok":
                if how == "else" and i == 0:
                    break
                continue
            if went == "timeout" and method in ONCE:
                break  # it may have heard: the state will tell
            if i == 0 and how != "all" and went in ("refused", "unknown") and len(steps) > 1:
                continue
            refused = True
            self.b.log("W", "core", "%s: %s failed (%s)" % (self.slug, method, went))
            break
        self.poll_at = min(self.poll_at, now() + 0.7)
        if refused:
            self.b.emit({"type": "refused", "id": self.id, "what": name})

    # ---- Schedules ----

    def schedules(self):
        return [self.schedule(t) for t in self.robot.timers]

    def schedule(self, timer):
        name, on, (cron, (_, how)) = timer
        m, h, day, month, days = cron.split()
        any_ = ("*", "?")
        once = {"month": int(month), "day": int(day)} if day.isdigit() and month.isdigit() else None
        fixed = not (m.isdigit() and h.isdigit() and (once or (day in any_ and month in any_)))
        numbers = set()
        for part in days.split(","):
            a, _, b = part.partition("-")
            if part in any_:
                numbers = set(range(7))
            elif a.isdigit():
                numbers |= {n % 7 for n in range(int(a), int(b or a) + 1)}
        fan, water, route = how.get("fan_power"), how.get("water_box_mode"), how.get("mop_mode")
        said = not (fan is None and water is None and route is None)
        return {"id": name, "on": on == "on", "h": int(h) if h.isdigit() else 0, "m": int(m) if m.isdigit() else 0,
                "days": [] if once else sorted(numbers), "once": once,
                "rooms": [int(r) for r in str(how.get("segments", "")).split(",") if r.isdigit() and int(r)],
                "mode": self.mode(fan, water, route) if said else "", "fan": fan, "water": water, "route": route,
                "repeat": how.get("repeat"), "fixed": fixed}

    def read_schedule(self, d):
        """The robot's form of what the page sent, or None."""
        whole = lambda v, lo, hi: isinstance(v, int) and not isinstance(v, bool) and lo <= v <= hi  # noqa: E731
        days, rooms = d.get("days"), d.get("rooms") or []
        if not whole(d.get("h"), 0, 23) or not whole(d.get("m"), 0, 59) or not isinstance(days, list) or not days or \
                not all(whole(n, 0, 6) for n in days) or not isinstance(rooms, list) or \
                not all(whole(n, 1, 255) for n in rooms):
            return None
        st = self.st or {}
        fan, water, route = st.get("fan"), st.get("water"), st.get("route")
        if d.get("mode"):
            if d["mode"] not in self.modes():
                return None
            fan, water, route = self.codes(d["mode"], fan, water, route)
        fan, water, route = (d[k] if whole(d.get(k), 0, 9999) else v
                             for k, v in (("fan", fan), ("water", water), ("route", route)))
        cron = "%d %d * * %s" % (d["m"], d["h"], ",".join(map(str, sorted(set(days)))))
        how = {"fan_power": fan, "water_box_mode": water, "mop_mode": route}
        if whole(d.get("repeat"), 1, 3):
            how["repeat"] = d["repeat"]
        how = {k: v for k, v in how.items() if v is not None}
        if self.newer:  # these want all of them
            how = {"repeat": 1, "water_box_mode": 200, "fan_power": 102, "mop_mode": 300, "clean_mop": 1,
                   "map_index": st.get("map", -1) if rooms else -1, "segments": ",".join(map(str, rooms)) or "0", **how}
        elif rooms:
            how["segments"] = ",".join(map(str, rooms))
        return cron, how

    def set_schedule(self, d, old=None):
        """(how it went, what the robot said)"""
        new = self.read_schedule(d)
        name = str(int(now() * 1000) if self.newer else int(now()))
        while any(t[0] == name for t in self.robot.timers):
            name = str(int(name) + 1)
        entry = [name, [new[0], ["start_clean", new[1]]]]
        went = self.ask(*(("set_server_timer", {"data": [entry], "need_retry": 1}) if self.newer else
                          ("set_timer", [entry])))
        if went[0] == "ok" and d.get("on") is False:
            went = self.turn_schedule(name, False)
        if went[0] == "ok" and old:
            went = self.drop_schedule(old)
        return went

    def turn_schedule(self, name, on):
        pair = [name, "on" if on else "off"]
        return self.ask("upd_server_timer", [pair]) if self.newer else self.ask("upd_timer", pair)

    def drop_schedule(self, name):
        return self.ask("del_server_timer" if self.newer else "del_timer", [name])

    # ---- The map ----

    def tick_map(self):
        """Reads the map while somebody looks: every 5 s while the robot moves, else every 30 s."""
        t, sc = now(), self.b.sc["map"]
        if t >= self.map_until or t < self.map_next or sc == "none":
            return
        was, self.map_next = self.map_state, t + (5 if self.phase in MOVES else 30)
        if sc == "busy":
            self.map_state, self.map_next = "busy", t + 10
        elif sc == "offline" or not self.b.cloud() or self.dev["off"]:
            self.map_state, self.map_next = "offline", t + 10  # maps come through the cloud only
        else:
            self.map_state, self.map_blob, self.map_at = "ok", self.robot.map(), t
            self.b.map_seq += 1
            self.map_seq = self.b.map_seq
        if self.map_state == "ok" or self.map_state != was:
            self.b.emit({"type": "map", "id": self.id})


# ---- The bridge ------------------------------------------------------------------


class Bridge:
    """The fake bridge's whole state. One lock guards it."""

    def __init__(self, scenario, port):
        self.sc = dict(scenario)
        self.port = port
        self.lock = threading.RLock()
        self.ws = []
        self.down_until = 0
        self.reset()

    # ---- state -----------------------------------------------------------

    def reset(self):
        sc = self.sc
        normal = sc["mode"] == "normal"
        self.mode = sc["mode"]
        self.admin = sc["admin"]
        self.admin_password = ADMIN_PASSWORD
        self.sessions = {}
        self.failed_logins = 0
        self.locked_until = 0
        self.lang = None
        # An image with one platform reports it as chosen from the start;
        # in setup it runs only once the pairing screen starts it.
        self.platform = "homekit" if sc["platforms"] == "homekit" else None
        if normal and sc["platform"] in ["off"] + ([] if self.platform else self.platforms()):
            self.platform = sc["platform"]
        self.platform_running = normal and self.platform in self.platforms()
        # When the fake controllers "pair": at once after setup, a few seconds
        # after a platform is chosen during setup.
        self.paired_at = 0 if normal else None
        # DELETE /api/pairing: no controller pairs again until a reset;
        # DELETE /api/pairing/<id> drops one Matter fabric.
        self.unpaired = False
        self.fabrics_gone = set()
        self.setup_screen = None
        self.started = now()
        self.boot_count = 7
        self.restart_reason = {"steady": "power_on", "brownouts": "brownout", "crash": "crash"}[sc["power"]]
        self.version, self.previous = VERSION, PREVIOUS
        self.slot = "ota_0"
        self.ota = {"phase": "idle", "pct": None, "error": None, "version": None}
        self.channel = "stable"
        self.signed_only = True
        self.looked = sc["update"] == "available"
        self.own = sc["build"] == "own"
        self.scan = {"scanning": False, "networks": []}
        self.hostname = HOSTNAME
        self.ipv4 = {"mode": "dhcp", "ip": "", "netmask": "", "gateway": "", "dns": ""}
        self.tz = {"auto": True, "name": "", "rule": "", "offset_min": 0}
        self.wifi = {"phase": "idle", "error": None, "ssid": None, "ip": None, "hostname": HOSTNAME + ".local"}
        self.joined_at = 0
        # A page on the home network means the bridge already joined it,
        # as after Wi-Fi from the web installer.
        self.net_ssid = None
        if normal or sc["via"] == "home":
            self.wifi.update(phase="joined", ssid="Home Network", ip=self.home_ip())
            self.net_ssid = "Home Network"
            self.joined_at = now() - (3600 if normal else 60)
        self.mqtt = {"enabled": normal, "host": "192.0.2.10", "port": 1883, "tls": False, "user": "mock",
                     "password_set": True, "topic": None, "telemetry_s": 60, "ha_discovery": True,
                     "state": "connected" if normal else "off", "error": None}
        self.seq = 0
        self.usage_reset()
        self.logs = []
        self.log("I", "boot", "ChiriBridge32 %s (mock), ESP32-S3, restart reason: %s" % (self.version,
                                                                                        self.restart_reason))
        self.log("I", "wifi", "got IP %s, RSSI -58 dBm" % self.home_ip() if normal else
                 "hotspot ChiriBridge32-%s up" % BRIDGE_ID)
        if normal:
            self.log("I", "hap" if self.platform == "homekit" else "boot", "platform: %s" % (self.platform or "none"))
            self.log("I", "mqtt", "connected to 192.0.2.10:1883")
        self.reset_account(sc["account"] if normal and sc["account"] in ("ok", "expired") else "none")
        self.reset_vacs(int(sc["vacs"]) if normal else 0)

    def reset_account(self, state):
        self.account = {"state": state, "email": None if state == "none" else "someone@example.com",
                        "region": "" if state == "none" else "eu"}
        self.code_sent = None

    def reset_vacs(self, n):
        """The account's robots, and the first n of them on the bridge."""
        self.map_seq = 0
        self.pins = {}
        self.camera = None  # (robot, until when)
        self.matter_vac = None
        self.devices = []
        for i, (key, name, model, what) in enumerate(DEVICES if n > 4 else DEVICES[:4]):
            what = what or self.sc["vac"]
            robot = in_state(model, what, float(self.sc["speed"]), int(self.sc["error"]), name=name)
            robot.ip = "192.0.2.%d" % (51 + i)
            self.plan(robot)
            self.devices.append({"id": key, "name": name, "model": model, "robot": robot, "off": what == "offline"})
        self.vacs = []
        for dev in self.devices[:n]:
            self.vacs.append(Vac(self, dev))
        for v in self.vacs:
            if v.dev["off"] and v is self.vacs[0]:
                # It answered until a while ago.
                v.dev["off"] = False
                v.read()
                v.dev["off"], v.seen = True, now() - 5400
        self.set_dock_error()
        for v in self.vacs:
            v.read()
        if self.platform == "matter" and self.vacs:
            self.matter_vac = self.vacs[0].id

    def first_state(self):
        """The first robot again, in the state the scenario says now."""
        if not self.vacs:
            return
        v = self.vacs[0]
        what = self.sc["vac"]
        v.dev["robot"] = v.robot = in_state(v.model, what, float(self.sc["speed"]), int(self.sc["error"]),
                                            name=v.dev["name"])
        v.robot.ip = "192.0.2.51"
        v.dev["off"] = what == "offline"
        self.plan(v.robot)
        self.set_dock_error()

    @staticmethod
    def plan(robot):
        """The schedules a robot has: some rooms on some days, everything, one time only, and one the
        bridge can't write."""
        newer = "new" in robot.can
        base = 1792000000000 if newer else 1792000000
        water = 235 if "camera" in robot.can else 202
        how = lambda **k: dict({"repeat": 1, "water_box_mode": water, "fan_power": 102, "mop_mode": 300,  # noqa: E731
                                "segments": "0", "clean_mop": 1, "map_index": -1}, **k)
        soon = time.localtime(now() + 5 * 86400)
        plans = [("30 9 * * 1,2,3,4,5", "on", how(segments="16,17", map_index=0)),
                 ("0 14 * * 0,6", "off", how(fan_power=104, water_box_mode=200)),
                 ("15 20 %d %d *" % (soon.tm_mday, soon.tm_mon), "on", how(segments="18", repeat=2, map_index=0)),
                 ("0 7 1,15 * *", "on", how())] if newer else \
            [("0 10 * * 1,3,5", "on", {"fan_power": 102}), ("0 19 * * 0", "off", {})]
        robot.timers = [[str(base + 1000 * i), on, [cron, ["start_clean", h]]]
                        for i, (cron, on, h) in enumerate(plans)]

    def set_dock_error(self):
        if self.vacs and "dust" in self.vacs[0].caps:
            code = int(self.sc["dock_error"])
            self.vacs[0].robot.set_fault("dock_error", code)
            for tank, codes in (("clean_water", (38,)), ("dirty_water", (39, 44)), ("dust_bag", (34,))):
                self.vacs[0].robot.set_fault(tank, int(code in codes))

    def vac(self, key):
        return next((v for v in self.vacs if v.id == key), None)

    def cloud(self):
        return self.account["state"] == "ok"

    def account_view(self, with_email=True):
        return {"state": self.account["state"], "email": self.account["email"] if with_email else None,
                "region": self.account["region"], "cloud": self.cloud()}

    def set_account(self, state, email=None):
        """Signed in, out, or thrown out."""
        if state != "expired" or self.account["state"] == "none":
            self.reset_account(state)
            if email:
                self.account["email"] = email
        else:
            self.account["state"] = state
        self.log("I" if state != "expired" else "W", "account", {
            "ok": "signed in", "none": "signed out", "expired": "the cloud no longer takes the sign-in"}[state])
        self.emit({"type": "account", "account": self.account_view()})
        self.emit({"type": "scenes"})

    def scenes(self):
        if self.account["state"] == "none":
            return []
        out = []
        for number, name, steps in SCENES:
            of = {DEVICES[i][0] for i, _, _ in steps}
            out.append({"id": number, "name": name, "vacs": [v.id for v in self.vacs if v.id in of]})
        return out

    def home_ip(self):
        return "127.0.0.1:%d" % self.port

    def mqtt_topic(self):
        # The device topic: the one set on the MQTT tab, or chiri_<bridge ID>.
        return self.mqtt["topic"] or "chiri_" + BRIDGE_ID

    def current(self):
        """The addresses the bridge uses now (made up, apart from a static setting)."""
        if self.ipv4["mode"] == "static":
            return {k: self.ipv4[k] or self.ipv4["gateway"] for k in ("ip", "netmask", "gateway", "dns")}
        return {"ip": "192.0.2.42", "netmask": "255.255.255.0", "gateway": "192.0.2.1", "dns": "192.0.2.1"}

    def platforms(self):
        return ["homekit", "matter"] if self.sc["platforms"] == "both" else ["homekit"]

    def info(self, via, logged_in):
        # After setup the bridge stays on its saved network while it tries
        # another one, and when that fails.
        joined = self.wifi["phase"] == "joined" or (self.mode == "normal" and self.net_ssid)
        usage = self.usage_info() if logged_in and via == "home" else None
        return {
            "name": "ChiriBridge32", "bridge_id": BRIDGE_ID, "hostname": self.hostname + ".local",
            "ip": self.home_ip() if joined else None,
            "hotspot": "ChiriBridge32-%s" % BRIDGE_ID if self.mode == "setup" or via == "hotspot" else None,
            "via": via, "version": self.version, "chip": "ESP32-S3", "mode": self.mode,
            "setup_screen": self.setup_screen if self.mode == "setup" else None,
            "wifi_ssid": self.net_ssid if joined else None, "lang": self.lang, "platform": self.platform,
            "matter_vac": self.matter_vac if logged_in else None, "platforms": self.platforms(),
            "psram": self.sc["psram"] == "yes", "admin": self.admin, "admin_set": self.admin == "set",
            "logged_in": logged_in, "account": self.account_view(logged_in), "vacs": len(self.vacs),
            **({"update": self.update()} if logged_in else {}),
            **({"usage": usage} if usage else {}),
        }

    # Usage statistics (docs/usage-statistics.md): nothing leaves this mock.
    def usage_reset(self):
        pick = self.sc["usage"]
        self.usage = {"share": {"on": True, "off": False}.get(pick), "seen": pick in ("unanswered", "on", "off")}
        if pick == "again":
            self.usage["again"] = True
        self.usage_id = "1804289383.846930886" if pick in ("on", "again") else None
        self.usage_sent = int(now()) - 7200 if pick in ("on", "again") else None
        self.usage_ready_at = now() + (15 if pick == "checking" else 0)

    def usage_info(self):
        if self.sc["usage"] == "none":
            return None
        return dict(self.usage) if now() >= self.usage_ready_at else {"ready": False}

    def usage_view(self):
        on, models = self.usage["share"], {}
        for v in self.vacs:
            m = models.setdefault("roborock.vacuum." + v.model, [0, 0])
            m[0] += 1
            m[1] += self.sc["local"] == "cloud"
        report = {
            "schema": 1, "report": "daily", "id": self.usage_id, "firmware": self.version,
            "official": self.sc["build"] == "official", "build": "esp32s3", "channel": self.channel,
            "psram": self.sc["psram"] == "yes", "platform": self.platform or "none", "paired": self.controllers() > 0,
            "mqtt": self.mqtt["state"] != "off", "uptime_h": int(now() - self.started) // 3600,
            "restarts": {"power": 0, "planned": 1 if on else 0, "rollback": 0, "low_voltage": 0, "crash": 1 if on else 0,
                         "watchdog": 0, "other": 0},
            "crash_after_h": 30 if on else None,
            "crash_at": "4201848e 42018a10 4201b0c4" if on and self.sc["build"] == "official" else None,
            "robots": len(self.vacs),
            "models": [{"model": m, "robots": n, "cloud_robots": c} for m, (n, c) in sorted(models.items())],
        }
        return dict(self.usage, host="chiribridge32.ctsite.cc", last_sent=self.usage_sent, report=report)

    def release(self):
        """The channel's latest version and its notes."""
        ch = self.channel if self.sc["channels"] == "both" else "stable"
        if self.sc["update"] != "available" and ch == "stable":
            return self.version, RELEASES[ch][1]
        return RELEASES[ch]

    def update(self):
        """The version the last look found, when it can be installed as an update."""
        latest = self.release()[0]
        found = self.looked and version_key(latest) > version_key(self.version)
        return latest if found else None

    def finish(self, why):
        self.mode = "normal"
        self.log("I", "http", "setup finished (%s)" % why)
        self.log("I", "wifi", "setup hotspot turns off in 300 s")

    # The firmware ends setup by itself once a controller pairs.
    def auto_finish(self):
        if self.mode == "setup" and self.admin != "unset" and self.controllers() > 0:
            self.finish("a controller paired")

    def paired_yet(self):
        return not (self.unpaired or not self.platform_running or self.paired_at is None or now() < self.paired_at)

    def fabrics(self):
        if self.platform != "matter" or not self.paired_yet():
            return []
        return [f for f in FABRICS[:3 if self.mode == "normal" else 2] if f["id"] not in self.fabrics_gone]

    # HomeKit controllers, or Matter ecosystems: Apple's two fabrics count
    # as one while both are there.
    def controllers(self):
        if self.platform == "matter":
            fs = self.fabrics()
            apple = any(f["vendor_id"] == 0x1349 for f in fs)
            return len([f for f in fs if not (apple and f["vendor_id"] == 0x1384)])
        if not self.paired_yet():
            return 0
        return 2 if self.mode == "normal" else 1

    def bridge_summary(self):
        return {
            "version": self.version, "uptime_s": int(now() - self.started), "rssi": -58 - random.randint(0, 2),
            "rssi_level": "good", "heap_free": 184320 - random.randint(0, 4096), "heap_min": 144384,
            "heap_total": 307200,
            "platform": self.platform, "controllers": self.controllers(),
            "mqtt": self.mqtt["state"] if self.mqtt["enabled"] else "off", "hotspot": self.mode == "setup",
        }

    def log(self, lv, tag, msg):
        with self.lock:
            self.seq += 1
            t = time.localtime()
            line = {"seq": self.seq, "t": time.strftime("%H:%M:%S", t), "lv": lv, "tag": tag, "msg": msg}
            self.logs.insert(0, line)
            del self.logs[400:]
        self.emit(dict(line, type="log"))

    # ---- WebSocket fan-out ------------------------------------------------

    def emit(self, event):
        frame = ws_frame(json.dumps(event, ensure_ascii=False).encode("utf-8"))
        for c in list(self.ws):
            # A page on the hotspot that isn't signed in hears of Wi-Fi only.
            if not c[2] and event["type"] != "wifi":
                continue
            try:
                with c[1]:
                    c[0].sendall(frame)
            except OSError:
                self.drop_ws(c)

    def end_sessions(self):
        """A new password, or none any more: every page has to connect again."""
        self.sessions.clear()
        for c in list(self.ws):
            self.drop_ws(c)

    def drop_ws(self, c):
        try:
            self.ws.remove(c)
        except ValueError:
            pass
        # close() alone leaves the connection open while the handler's rfile
        # and wfile still hold the socket, so the page would keep a silent
        # WebSocket across a restart. shutdown() ends it for all of them and
        # wakes the handler's blocked read.
        try:
            c[0].shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        try:
            c[0].close()
        except OSError:
            pass
    # ---- simulated restarts -------------------------------------------------

    def restart(self, reason, then=None, down_s=4):
        """Goes away for a few seconds like a real restart, then comes back."""
        def run():
            time.sleep(0.5)
            with self.lock:
                self.down_until = now() + down_s
                for c in list(self.ws):
                    self.drop_ws(c)
            time.sleep(down_s)
            with self.lock:
                if self.sc["sessions"] == "drop":
                    self.sessions = {}
                self.started = now()
                self.boot_count += 1
                self.restart_reason = reason
                self.seq, self.logs, self.map_seq, self.camera = 0, [], 0, None
                for v in self.vacs:
                    v.boot()
                if then:
                    then()
                # A chosen platform starts at boot, before anything else.
                self.platform_running = self.platform in self.platforms()
            self.log("I", "boot", "ChiriBridge32 %s (mock), ESP32-S3, restart reason: %s" % (self.version, reason))
        threading.Thread(target=run, daemon=True).start()

    def is_down(self):
        return now() < self.down_until

    # ---- background activity ---------------------------------------------------

    def ticker(self):
        n = 0
        while True:
            time.sleep(0.5)
            n += 1
            if self.is_down():
                continue
            with self.lock:
                for v in list(self.vacs):
                    if now() >= v.poll_at:
                        v.poll_at = now() + (2 if v.phase in MOVES or float(self.sc["speed"]) > 5 else 5)
                        if v.read():
                            self.emit({"type": "vac", "vac": v.summary()})
                    v.tick_map()
                if self.camera and now() > self.camera[1]:
                    self.log("I", "http", "Nobody watches the live video any more; the camera goes off")
                    self.camera_off(self.camera[0])
            if n % 20 == 0:
                b = self.bridge_summary()
                self.emit({"type": "bridge", "heap_free": b["heap_free"], "heap_min": b["heap_min"],
                           "rssi": b["rssi"], "uptime_s": b["uptime_s"]})

    def camera_off(self, v):
        self.camera = None
        if v.reached():
            v.robot.call("stop_camera_preview", {"client_id": CLIENT_ID})


CLIENT_ID = "020000007f3a"  # the camera's name for this bridge: its MAC address


def ws_frame(data, opcode=0x1):
    n = len(data)
    if n < 126:
        head = struct.pack("!BB", 0x80 | opcode, n)
    elif n < 65536:
        head = struct.pack("!BBH", 0x80 | opcode, 126, n)
    else:
        head = struct.pack("!BBQ", 0x80 | opcode, 127, n)
    return head + data

HOST_RE = re.compile(r"^[A-Za-z0-9]([A-Za-z0-9-]{0,30}[A-Za-z0-9])?$")
RULE_RE = re.compile(r"^[A-Za-z0-9<>+\-,.:/]{1,63}$")


def valid_rule(rule):
    return isinstance(rule, str) and bool(RULE_RE.match(rule))


def rule_offset(rule):
    """The standard offset of a POSIX TZ rule, in minutes east."""
    m = re.match(r"^(?:<[^>]*>|[A-Za-z]+)([+-]?)(\d+)(?::(\d+))?", rule)
    if not m:
        return 0
    v = int(m.group(2)) * 60 + int(m.group(3) or 0)
    return v if m.group(1) == "-" else -v


def ip4(s):
    parts = s.split(".") if isinstance(s, str) else []
    if len(parts) != 4 or not all(p.isdigit() and len(p) <= 3 and int(p) <= 255 for p in parts):
        return None
    return int.from_bytes(bytes(int(p) for p in parts), "big")


def bad_ipv4(v):
    """The bridge's checks of a static address (docs/http-api.md#network)."""
    a, m, g = ip4(v.get("ip")), ip4(v.get("netmask")), ip4(v.get("gateway"))
    dns = v.get("dns") or ""
    if a is None or m is None or g is None or (dns and ip4(dns) is None):
        return True
    inv = ~m & 0xFFFFFFFF
    if m == 0 or (inv + 1) & inv:
        return True
    host = a & inv
    if host in (0, inv) or (g & m) != (a & m):
        return True
    return (a ^ HOTSPOT_NET[0]) & m & HOTSPOT_NET[1] == 0


def later(s, fn):
    t = threading.Timer(s, fn)
    t.daemon = True
    t.start()

# ---- HTTP ------------------------------------------------------------------------

# As the firmware's table (chb_web_api.c). Who may:
#   open            anyone
#   wifi            in setup hotspot clients; after it a session, on either side
#   setup_only      in setup only: a hotspot client, or a session
#   setup_open      open in setup (language, clock); a session after it
#   session         a session
ROUTES = {
    "info": {"GET": "open"}, "reach": {"GET": "open"}, "ws": {"GET": "open"},
    "lang": {"GET": "open", "PUT": "setup_open"}, "time": {"PUT": "setup_open"},
    "wifi/scan": {"POST": "wifi", "GET": "wifi"}, "wifi/connect": {"POST": "wifi"}, "wifi/status": {"GET": "wifi"},
    "account/code": {"POST": "session"}, "account": {"POST": "session", "DELETE": "session"},
    "vacs/found": {"GET": "session"}, "vacs": {"PUT": "session"}, "scenes": {"GET": "session"},
    "platform": {"PUT": "session"}, "platform/start": {"POST": "session"},
    "pairing": {"GET": "session", "DELETE": "session"},
    "setup/screen": {"PUT": "setup_only"}, "setup/finish": {"POST": "setup_only"},
    "admin/password": {"POST": "open", "DELETE": "session"}, "admin/decline": {"POST": "open"},
    "login": {"POST": "open"}, "logout": {"POST": "open"},
    "status": {"GET": "session"}, "bridge": {"GET": "session"}, "bridge/debug": {"GET": "session"},
    "restart": {"POST": "session"}, "logs": {"GET": "session"}, "mqtt": {"GET": "session", "PUT": "session"},
    "firmware": {"GET": "session", "PUT": "session"}, "firmware/channel": {"PUT": "session"},
    "firmware/check": {"POST": "session"}, "firmware/install": {"POST": "session"},
    "firmware/upload": {"POST": "session"}, "backup": {"POST": "session"}, "restore/check": {"POST": "session"},
    "restore": {"POST": "session"}, "factory-reset": {"POST": "session"},
    "network": {"GET": "session", "PUT": "session"}, "timezone": {"GET": "session", "PUT": "session"},
    "usage": {"GET": "session", "PUT": "session"},
}
# How signing in ends in each scenario.
SIGN_ERRORS = {"rejected": (403, "account_rejected"), "code_wrong": (410, "code_wrong"),
               "too_many": (429, "too_many_codes"), "terms": (409, "account_terms"),
               "unreachable": (504, "unreachable"), "failed": (502, "account_failed"), "no_memory": (503, "no_memory")}


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "ChiriBridge32-mock"
    sys_version = ""

    def log_message(self, fmt, *args):
        if self.server.verbose:
            sys.stderr.write("%s %s\n" % (self.address_string(), fmt % args))

    @property
    def b(self):
        return self.server.bridge

    # ---- plumbing ----------------------------------------------------------

    def via(self):
        v = self.b.sc["via"]
        if v != "auto":
            return v
        return "hotspot" if self.host() == "localhost" else "home"

    def host(self):
        return (self.headers.get("Host") or "").split(":")[0].lower()

    def cookie(self):
        for part in (self.headers.get("Cookie") or "").split(";"):
            k, _, v = part.strip().partition("=")
            if k == "chb_session" and v in self.b.sessions:
                self.b.sessions[v] = now()
                return v
        return None

    def session(self):
        """Whether the request counts as signed in: a session cookie, or,
        without a password, any request from the home network."""
        if self.b.admin == "declined":
            return self.via() == "home"
        return self.cookie() is not None

    def json(self):
        """The body as an object; {} when it is missing or something else."""
        try:
            d = json.loads(self._body)
        except ValueError:
            return {}
        return d if isinstance(d, dict) else {}

    def send(self, code, data=None, ctype="application/json", headers=None):
        if isinstance(data, (dict, list)):
            raw = json.dumps(data, ensure_ascii=False).encode("utf-8")
        elif isinstance(data, str):
            raw = data.encode("utf-8")
        else:
            raw = data or b""
        self.send_response(code)
        if code != 204:
            text = ctype.startswith(("application/json", "text/"))
            self.send_header("Content-Type", ctype + ("; charset=utf-8" if text else ""))
        self.send_header("Content-Length", str(len(raw)))
        self.send_header("Cache-Control", "no-store")
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(raw)

    def ok(self, code=200, **headers):
        self.send(code, {}, headers={k.replace("_", "-"): v for k, v in headers.items()})

    def err(self, code, error, **extra):
        self.send(code, dict(error=error, **extra))

    def bad(self):
        self.err(400, "bad_request")

    def hang_up(self):
        self.close_connection = True
        try:
            self.connection.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass

    # ---- dispatch ----------------------------------------------------------

    def do_GET(self):
        self.route("GET")

    do_HEAD = do_GET

    def do_POST(self):
        self.route("POST")

    def do_PUT(self):
        self.route("PUT")

    def do_PATCH(self):
        self.route("PATCH")

    def do_DELETE(self):
        self.route("DELETE")

    def do_OPTIONS(self):
        self.send(204, headers={"Access-Control-Allow-Origin": "*"})

    def route(self, method):
        url = urlsplit(self.path)
        path = url.path
        self._query = {k: v[-1] for k, v in parse_qs(url.query).items()}
        # Read at once, so an early error answer never leaves the body in
        # the connection for the next request to trip over.
        n = int(self.headers.get("Content-Length") or 0)
        self._body = self.rfile.read(n) if n > 0 else b""
        if self.b.is_down() and not path.startswith("/api/mock"):
            return self.hang_up()  # like a bridge that is restarting: no answer at all
        if path in ("/", "/index.html"):
            self.server.rebuild_if_changed()
            return self.send(200, (DIST / "index.html.gz").read_bytes(), "text/html", {"Content-Encoding": "gzip"})
        if path == "/favicon.ico":
            return self.send(204)
        if not path.startswith("/api/"):
            return self.send(404, "Not found", "text/plain")
        if path in ("/api/mock", "/api/mock/reset"):
            return self.mock(method, path)
        b = self.b
        b.auto_finish()
        if b.admin == "declined" and not self.host_ok():
            return self.err(403, "host")
        if method != "GET" and self.headers.get("X-ChiriBridge") != "1":
            return self.err(403, "csrf")
        path = path[len("/api/"):]
        if path in ROUTES:
            access = ROUTES[path].get(method)
            if not access:
                return self.err(405, "bad_method")
            if self.allowed(access):
                getattr(self, "%s_%s" % (method.lower(), re.sub("[/-]", "_", path)))()
            return
        area, _, rest = path.partition("/")
        if area not in ("vacs", "scenes", "pairing") or not rest:
            return self.err(404, "not_found")
        if self.allowed("session"):
            getattr(self, area + "_path")(method, [unquote(p) for p in rest.split("/")])

    def host_ok(self):
        """Without a password only the bridge's own names count, so that no other site's name can lead here."""
        host = self.host()
        return ip4(host) is not None or host == "localhost" or host.split(".")[0] == self.b.hostname.lower()

    def allowed(self, access):
        b, setup, via = self.b, self.b.mode == "setup", self.via()
        if access == "open" or (access == "setup_open" and setup):
            return True
        if access == "wifi" and setup:
            if via != "hotspot":
                self.err(403, "hotspot_only")
            return via == "hotspot"
        if access == "setup_only":
            if b.mode != "setup":
                self.err(403, "setup_finished")
                return False
            if via == "hotspot":
                return True
        if not self.session():
            self.err(401, "login_required")
            return False
        return True

    # ---- mock control --------------------------------------------------------

    def mock(self, method, path):
        b = self.b
        if path == "/api/mock/reset":
            with b.lock:
                b.reset()
                b.end_sessions()
            return self.send(200, {"scenario": b.sc, "reset": True})
        changes = {k: str(v) for k, v in (self._query if method == "GET" else self.json()).items()}
        bad = {k: v for k, v in changes.items() if not valid_choice(k, v)}
        choices = {k: v[0] for k, v in SCENARIOS.items()}
        if bad:
            return self.send(400, {"error": "bad_scenario", "bad": bad, "choices": choices})
        with b.lock:
            b.sc.update(changes)
            keys = set(changes)
            if keys & {"mode", "admin", "platforms", "platform", "power"}:
                b.reset()
            else:
                if "usage" in keys:
                    b.usage_reset()
                if changes.get("account") in ("ok", "none", "expired") and b.account["state"] != changes["account"]:
                    b.set_account(changes["account"])
                if "vacs" in keys:
                    b.reset_vacs(int(b.sc["vacs"]))
                    b.emit({"type": "vacs"})
                elif keys & {"vac", "error"}:
                    b.first_state()
                if "dock_error" in keys:
                    b.set_dock_error()
                if "speed" in keys:
                    for dev in b.devices:
                        r = dev["robot"]
                        r.tick()
                        r.now, r.speed = now(), float(b.sc["speed"])
                for v in b.vacs:
                    v.poll_at = v.map_next = 0
            if keys & {"update", "channels"}:
                b.looked = b.sc["update"] == "available"
                b.emit(dict(b.ota, type="ota", update=b.update()))
        print("mock: scenario %s" % fmt_scenario(b.sc))
        return self.send(200, {"scenario": b.sc, "choices": choices})

    # ---- common ---------------------------------------------------------------

    def get_info(self):
        self.send(200, self.b.info(self.via(), self.session()))

    def get_reach(self):
        b, via = self.b, self.via()
        # Pretend the phone needs a few seconds to switch networks.
        if via == "home" and b.mode == "setup" and now() - b.joined_at < 6:
            via = "hotspot"
        self.send(200, {"via": via, "product": "ChiriBridge32", "name": b.hostname, "version": b.version},
                  headers={"Access-Control-Allow-Origin": "*"})

    def get_lang(self):
        self.send(200, {"lang": self.b.lang})

    def put_lang(self):
        # Any well-formed code, like the firmware (chb_settings_lang_valid).
        lang = self.json().get("lang", 0)
        if lang is not None and not (isinstance(lang, str) and i18n.CODE_RE.match(lang)
                                     and len(lang) <= i18n.CODE_MAX):
            return self.bad()
        self.b.lang = lang
        self.send(200, {"lang": lang})

    def put_time(self):
        d, tz = self.json(), self.b.tz
        if not d:
            return self.bad()
        off = d.get("tz_offset_min")
        # The zone is taken only while the time zone is automatic.
        if tz["auto"] and isinstance(off, int) and -840 <= off <= 840:
            tz["offset_min"] = off
            if valid_rule(d.get("tz_rule")) and isinstance(d.get("tz_name"), str):
                tz.update(name=d["tz_name"][:63], rule=d["tz_rule"])
        self.ok()

    # ---- WebSocket ---------------------------------------------------------

    def get_ws(self):
        b, signed = self.b, self.session()
        origin = urlsplit(self.headers.get("Origin") or "").netloc
        if not (signed or (b.mode == "setup" and self.via() == "hotspot")) or b.sc["ws"] == "off" or \
                (origin and origin != self.headers.get("Host")):
            return self.hang_up()  # refused without an answer
        key = self.headers.get("Sec-WebSocket-Key")
        if not key or "websocket" not in (self.headers.get("Upgrade") or "").lower():
            return self.bad()
        digest = hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()
        accept = base64.b64encode(digest).decode()
        self.send_response(101, "Switching Protocols")
        self.send_header("Upgrade", "websocket")
        self.send_header("Connection", "Upgrade")
        self.send_header("Sec-WebSocket-Accept", accept)
        self.end_headers()
        self.wfile.flush()
        sock = self.connection
        client = (sock, threading.Lock(), signed)
        hello = {"type": "hello", "seq": b.seq, **({"update": b.update()} if signed else {})}
        with client[1]:
            sock.sendall(ws_frame(json.dumps(hello).encode()))
        b.ws.append(client)
        try:
            while True:
                head = self.rfile.read(2)
                if len(head) < 2:
                    break
                op, ln = head[0] & 0x0F, head[1] & 0x7F
                if ln == 126:
                    ln = struct.unpack("!H", self.rfile.read(2))[0]
                elif ln == 127:
                    ln = struct.unpack("!Q", self.rfile.read(8))[0]
                if head[1] & 0x80:
                    self.rfile.read(4)
                self.rfile.read(ln)
                if op == 0x8:
                    with client[1]:
                        sock.sendall(ws_frame(b"", 0x8))
                    break
                if op == 0x9:
                    with client[1]:
                        sock.sendall(ws_frame(b"", 0xA))
        except (OSError, ValueError, struct.error):
            pass
        b.drop_ws(client)
        self.close_connection = True

    # ---- Wi-Fi -------------------------------------------------------------------

    def post_wifi_scan(self):
        b = self.b
        b.scan["scanning"] = True

        def done():
            nets = [dict(n, rssi=n["rssi"] - random.randint(0, 3)) for n in NETWORKS]
            b.scan = {"scanning": False, "networks": nets}
        later(1.6, done)
        self.ok(202)

    def get_wifi_scan(self):
        self.send(200, self.b.scan)

    def post_wifi_connect(self):
        d = self.json()
        if not d.get("ssid") or not isinstance(d["ssid"], str) or not isinstance(d.get("password", ""), str):
            return self.bad()
        b, outcome = self.b, self.b.sc["wifi"]
        change = b.mode == "normal"
        if change:
            # Change Network: the bridge leaves the saved network for a few
            # seconds; "wrongpass" fails, anything else joins.
            outcome = "wrong_password" if d.get("password") == "wrongpass" else outcome
            b.down_until = now() + 3
        b.wifi = {"phase": "joining", "error": None, "ssid": d["ssid"], "ip": None, "hostname": b.hostname + ".local"}
        b.log("I", "wifi", "joining %s" % d["ssid"])

        def ev():
            w = b.wifi
            b.emit({"type": "wifi", "phase": w["phase"], "error": w["error"], "ssid": w["ssid"], "ip": w["ip"]})

        def failed(why):
            b.wifi.update(phase="failed", error=why)
            b.log("W", "wifi", "join failed: %s" % why)
            if change:
                b.log("I", "wifi", "back on %s" % b.net_ssid)

        def step1():
            if outcome in ("wrong_password", "not_found"):
                failed(outcome)
            else:
                b.wifi.update(phase="dhcp")
                later(1.4, step2)
            ev()

        def step2():
            if outcome == "no_ip":
                failed("no_ip")
            else:
                b.wifi.update(phase="joined", ip=b.home_ip())
                b.joined_at = now()
                if change and b.net_ssid != b.wifi["ssid"]:
                    # A static address belongs to the network it was saved on.
                    b.ipv4 = {"mode": "dhcp", "ip": "", "netmask": "", "gateway": "", "dns": ""}
                b.net_ssid = b.wifi["ssid"]
                b.log("I", "wifi", "got IP %s, RSSI -58 dBm" % b.home_ip())
            ev()
        later(1.8, step1)
        self.ok(202)

    def get_wifi_status(self):
        self.send(200, self.b.wifi)

    # ---- the account --------------------------------------------------------------

    def sign_error(self, *only):
        """Answers with the scenario's error, if it is one of these; else False."""
        s = self.b.sc["account"]
        if s not in only:
            return False
        code, error = SIGN_ERRORS[s]
        self.err(code, error, **({"detail": "mock: the cloud answers 9999"} if s == "failed" else {}))
        return True

    def account_body(self):
        d = self.json()
        good = "@" in str(d.get("email") or "") and d.get("region", "") in ("", "us", "eu", "cn", "ru")
        return d if good else self.bad()

    def post_account_code(self):
        d = self.account_body()
        if d is None:
            return
        time.sleep(0.8)
        if not self.sign_error("rejected", "too_many", "unreachable", "failed", "no_memory"):
            self.b.code_sent = d["email"]
            self.b.log("I", "account", "a sign-in code was sent (mock: it is 123456)")
            self.send(202, {"step": "code_sent"})

    def post_account(self):
        d = self.account_body()
        if d is None:
            return
        if not d.get("code") and not d.get("password"):
            return self.bad()
        time.sleep(1.2)
        if self.sign_error("rejected", "terms", "unreachable", "failed", "no_memory"):
            return
        if d.get("code"):
            if self.sign_error("code_wrong"):
                return
            if d["code"] != "123456" or self.b.code_sent != d["email"]:
                return self.err(410, "code_wrong")
        elif d["password"] == "wrong":
            return self.err(403, "account_rejected")
        with self.b.lock:
            self.b.set_account("ok", d["email"])
        self.send(200, {"step": "ok"})

    def delete_account(self):
        b = self.b
        with b.lock:
            b.set_account("none")
            if self.json().get("forget") is True:
                b.pins.clear()
                b.vacs.clear()
                b.matter_vac = None
                b.emit({"type": "vacs"})
        self.ok()

    def get_vacs_found(self):
        b, sc = self.b, self.b.sc["found"]
        if b.account["state"] != "ok":
            return self.err(409, "no_account" if b.account["state"] == "none" else "account_expired")
        if "refresh" in self._query:
            time.sleep(0.9)
        if sc == "unreachable":
            return self.err(504, "unreachable")
        found = [{"id": d["id"], "name": d["name"], "model": "roborock.vacuum." + d["model"],
                  "product": d["robot"].spec.title, "shared": d["id"] in SHARED, "online": not d["off"],
                  "added": b.vac(d["id"]) is not None, "fit": "ok"} for d in b.devices if sc == "ok"]
        if sc != "empty":
            found += [dict(d, product="", shared=False, online=True, added=False) for d in UNFIT]
        self.send(200, {"found": found, "max": VACS_MAX})

    def put_vacs(self):
        ids = self.json().get("ids")
        if not isinstance(ids, list):
            return self.bad()
        b, added, why = self.b, 0, None
        time.sleep(0.5)
        with b.lock:
            for key in ids:
                dev = next((d for d in b.devices if d["id"] == key and b.account["state"] == "ok"), None)
                if b.vac(key):
                    continue
                if not dev:
                    why = "unsupported" if any(u["id"] == key for u in UNFIT) else "not_found"
                elif len(b.vacs) == VACS_MAX:
                    why = "vac_limit"
                else:
                    b.vacs.append(Vac(b, dev))
                    added += 1
                    b.log("I", "core", "%s was added" % b.vacs[-1].slug)
            if added:
                b.set_dock_error()
                b.emit({"type": "vacs"})
        if why and not added:
            return self.err(409, why)
        self.send(200, {"added": added, **({"error": why} if why else {})})

    # ---- one robot ------------------------------------------------------------------

    def vacs_path(self, method, parts):
        v, what = self.b.vac(parts[0]), "/".join(parts[1:])
        fn = {("GET", ""): self.vac_get, ("PATCH", ""): self.vac_patch, ("DELETE", ""): self.vac_delete,
              ("POST", "command"): self.vac_command, ("GET", "map"): self.vac_map, ("POST", "rpc"): self.vac_rpc,
              ("POST", "camera/start"): self.camera_start, ("POST", "camera/alive"): self.camera_alive,
              ("POST", "camera/stop"): self.camera_stop,
              ("DELETE", "camera/pin"): self.camera_forget}.get((method, what))
        begin = re.match(r"^records/(\d+)/map$", what)
        if v and begin and method == "GET":
            return self.record_map(v, int(begin[1]))
        if v and parts[1:2] == ["schedules"]:
            if len(parts) == 2 and method in ("GET", "POST") or \
                    len(parts) == 3 and parts[2] and method in ("PUT", "DELETE"):
                return self.schedules(v, method, parts[2] if len(parts) == 3 else None)
        if v and fn:
            return fn(v)
        known = v and re.match(r"^(|command|map|rpc|records/\d+/map|schedules(/[^/]+)?|camera/(start|alive|stop|pin))$",
                               what)
        self.err(*((405, "bad_method") if known else (404, "not_found")))

    def vac_get(self, v):
        with self.b.lock:
            self.send(200, v.detail())

    def vac_patch(self, v):
        d = self.json()
        name, show = d.get("name"), d.get("show")
        possible = v.detail()["show"]
        if (name is None and show is None) or not isinstance(name, (str, type(None))) or \
                not isinstance(show, (dict, type(None))) or \
                not all(k in possible and isinstance(on, bool) for k, on in (show or {}).items()):
            return self.bad()
        if name is not None:
            # An empty name takes the app's again.
            v.name = name.encode()[:63].decode(errors="ignore") or v.dev["name"]
        for k, on in (show or {}).items():
            (v.show.add if on else v.show.discard)(k)
        self.b.emit({"type": "vac", "vac": v.summary()} if name is None else {"type": "vacs"})
        self.ok()

    def vac_delete(self, v):
        b = self.b
        with b.lock:
            b.vacs.remove(v)
            b.pins.pop(v.id, None)
            if b.matter_vac == v.id:
                b.matter_vac = b.vacs[0].id if b.vacs else None
        b.log("I", "core", "%s was removed" % v.slug)
        b.emit({"type": "vacs"})
        self.ok()

    def vac_command(self, v):
        d = self.json()
        rooms = d.get("rooms")
        if "do" in d:
            good = d["do"] in DOS
        elif "rooms" in d:
            good = isinstance(rooms, list) and 0 < len(rooms) <= 32 and \
                all(isinstance(r, int) and 0 < r < 256 for r in rooms)
        elif "mode" in d:
            good = d["mode"] in MODES
        else:
            good = any(isinstance(d.get(k), int) for k in ("fan", "water", "route"))
        if not good:
            return self.bad()
        if v.phase == "offline":
            return self.err(409, "offline")
        with self.b.lock:
            todo = v.command(d)
        if not todo:
            return self.err(409, "unsupported")
        later(0.2, lambda: v.carry_out(*todo))
        self.ok(202)

    def vac_map(self, v):
        t, after = now(), self._query.get("after", "0")
        with self.b.lock:
            if t >= v.map_until and v.map_next > t + 1:
                v.map_next = t  # nobody looked for a while
            v.map_until = t + 30
            blob, seq = v.map_blob, v.map_seq
            state = "none" if self.b.sc["map"] == "none" else v.map_state or "reading"
        headers = {"X-Map-Seq": str(seq), "X-Map-Age": str(int(t - v.map_at)) if blob else "0", "X-Map-State": state}
        if blob and str(seq) != after:
            return self.send(200, blob, "application/octet-stream", dict(headers, **{"Content-Encoding": "gzip"}))
        self.send(204, headers=headers)

    def rpc_result(self, went, said):
        if went == "ok":
            return self.send(200, {"result": said})
        self.err(RPC_STATUS.get(went, 409), went, detail=said)

    def record_map(self, v, begin):
        b, went, said = self.b, "refused", None
        if b.sc["map"] == "offline" or not b.cloud() or v.dev["off"]:
            return self.rpc_result("offline", None)
        with b.lock:
            for params in ({"start_time": begin}, [begin]):  # firmware differs in how it wants the time
                if went == "refused":
                    went, said = v.ask("get_clean_record_map", params)
            blob = v.robot.take_blob()
        if went != "ok" or not blob:
            return self.rpc_result("refused" if went == "ok" else went, None)
        self.send(200, blob, "application/octet-stream", {"Content-Encoding": "gzip"})

    def vac_rpc(self, v):
        d = self.json()
        method, params = d.get("method"), d.get("params")
        if not isinstance(method, str) or not method or not isinstance(params, (list, dict, type(None))):
            return self.bad()
        if not method_ok(method):
            return self.rpc_result("blocked", None)
        went, said = v.ask(method, params)
        if not method.startswith(("get_", "app_get_")):
            v.poll_at = min(v.poll_at, now() + 0.7)
        self.rpc_result(went, said)

    def schedules(self, v, method, name):
        b, d = self.b, self.json()
        # Newer robots have the times in the cloud.
        if v.newer and b.account["state"] != "ok":
            return self.err(409, "account_expired")
        if not v.reached():
            return self.rpc_result("offline", None)
        there = {s["id"]: s for s in v.schedules()}
        if method == "GET":
            return self.send(200, {"schedules": list(there.values())})
        turn = method == "PUT" and set(d) == {"on"} and isinstance(d["on"], bool)
        if method != "DELETE" and not turn and not v.read_schedule(d):
            return self.bad()
        if name and name not in there:
            return self.err(404, "not_found")
        time.sleep(0.4)
        if method == "DELETE":
            went = v.drop_schedule(name)
        elif turn:
            went = v.turn_schedule(name, d["on"])
        elif name and there[name]["fixed"]:
            return self.err(409, "fixed")
        elif not name and len(there) >= SCHEDS_MAX:
            return self.err(409, "limit")
        else:
            went = v.set_schedule(d, name)
        if went[0] == "ok":
            return self.ok()
        self.rpc_result(*went)

    # ---- live video -----------------------------------------------------------------

    def camera_start(self, v):
        b, d = self.b, self.json()
        pin = d.get("pin")
        digest = hashlib.md5(str(pin).encode()).hexdigest() if pin else b.pins.get(v.id)
        if not digest:
            return self.err(403, "pin_needed")
        went, said = v.ask("check_homesec_password", {"password": digest})
        if went == "refused" and b.sc["command"] == "ok":
            if not pin:
                b.pins.pop(v.id, None)  # changed in the app since
            return self.err(403, "pin_wrong")
        if went != "ok":
            return self.rpc_result(went, said)
        if pin and d.get("remember") is True:
            b.pins[v.id] = digest
        if b.sc["camera"] == "in_use":
            return self.err(409, "camera_in_use")
        v.ask("stop_camera_preview", {"client_id": CLIENT_ID})  # this bridge's own, left over
        went, said = v.ask("start_camera_preview", {"client_id": CLIENT_ID, "password": digest,
                                                    "quality": "SD" if d.get("quality") == "SD" else "HD"})
        if went != "ok":
            return self.rpc_result(went, said)
        b.camera = (v, now() + 60)
        b.log("I", "http", "Live video started")
        turn = v.ask("get_turn_server")[1] if b.sc["camera"] != "no_turn" else None
        while isinstance(turn, dict) and turn.get("url") == "retry":
            turn = v.ask("get_turn_server")[1]
        self.send(200, {"client_id": CLIENT_ID, "turn": turn})

    def camera_alive(self, v):
        if self.b.camera and self.b.camera[0] is v:
            self.b.camera = (v, now() + 60)
        self.ok()

    def camera_stop(self, v):
        with self.b.lock:
            self.b.camera_off(v)
        self.ok()

    def camera_forget(self, v):
        self.b.pins.pop(v.id, None)
        self.ok()

    # ---- routines --------------------------------------------------------------------

    def get_scenes(self):
        self.send(200, {"scenes": self.b.scenes()})

    def scenes_path(self, method, parts):
        if len(parts) != 2 or not parts[0].isdigit() or parts[1] != "run":
            return self.err(404, "not_found")
        if method != "POST":
            return self.err(405, "bad_method")
        b = self.b
        if b.account["state"] != "ok":
            return self.err(409, "account_expired")
        scene = next((s for s in SCENES if s[0] == int(parts[0])), None)
        if not scene:
            return self.err(404, "not_found")
        for i, step, params in scene[2]:
            v = b.vac(DEVICES[i][0])
            if v:
                later(0.5, lambda v=v, step=step, params=params: v.carry_out("scene", "all", [(step, params)]))
        self.ok(202)

    # ---- platform and pairing ---------------------------------------------------------

    def put_platform(self):
        b, d = self.b, self.json()
        p, vac = d.get("platform"), d.get("vac")
        if p not in b.platforms() + ["off"] or (vac is not None and not b.vac(vac)):
            return self.bad()
        other = vac is not None and vac != b.matter_vac
        if other:
            b.matter_vac = vac
        if p == b.platform and not (other and p == "matter" and b.platform_running):
            return self.ok()
        if not b.platform_running and (b.mode == "setup" or p == "off"):
            # Only stored: the pairing screen starts it.
            b.platform = p
            b.log("I", "http", "Platform: %s" % p)
            return self.ok()
        same = p == b.platform

        def switch():
            b.platform = p
            if not same:
                b.paired_at = now() + 20
                b.unpaired = False
                b.fabrics_gone = set()
            if p == "matter" and not b.matter_vac and b.vacs:
                b.matter_vac = b.vacs[0].id
        b.log("I", "http", "Matter shows another robot" if same else "Platform changes to %s" % p)
        b.restart("platform_switch", switch)
        self.ok(202)

    def post_platform_start(self):
        b = self.b
        if b.platform_running:
            return self.ok()
        if b.platform not in b.platforms():
            return self.err(409, "no_platform")
        time.sleep(1.5)
        tag = "hap" if b.platform == "homekit" else "matter"
        if b.sc["start"] == "failed":
            b.log("E", tag, "start failed: ESP_ERR_NO_MEM")
            return self.err(500, "platform_failed")
        if b.platform == "matter" and not b.matter_vac and b.vacs:
            b.matter_vac = b.vacs[0].id
        b.platform_running = True
        b.paired_at = now() + 12
        b.log("I", tag, "%s started" % b.platform)
        self.ok()

    def pairing_ready(self):
        b = self.b
        if b.platform not in b.platforms():
            self.err(409, "no_platform")
        elif not b.platform_running:
            self.err(503, "not_ready")
        else:
            return True
        return False

    def get_pairing(self):
        b = self.b
        if not self.pairing_ready():
            return
        hk = b.platform == "homekit"
        self.send(200, {
            "platform": b.platform,
            "code": "111-22-333" if hk else "1111-222-3333",
            "setup_uri": "X-HM://0000MOCK%s" % BRIDGE_ID if hk else "MT:MOCK0000000000000%s" % BRIDGE_ID,
            "qr": {"size": 25, "modules": fake_qr(25, 7 if hk else 11)},
            "factory": False,
            "paired": b.controllers() > 0,
            "controllers": b.controllers(),
            **({"pairings": b.fabrics()} if not hk else {}),
        })

    def delete_pairing(self):
        b = self.b
        if not self.pairing_ready():
            return
        restart = b.platform == "homekit"
        removed = b.controllers() if restart else len(b.fabrics())
        b.unpaired = True
        b.log("W", "hap" if restart else "matter", "removed %d pairings from the settings page" % removed)
        self.send(200, {"removed": removed, "restart": restart})
        if restart:
            b.restart("restart")

    def pairing_path(self, method, parts):
        b = self.b
        if len(parts) != 1 or not parts[0].isdigit() or int(parts[0]) > 254:
            return self.err(404, "not_found")
        if method != "DELETE":
            return self.err(405, "bad_method")
        if not self.pairing_ready():
            return
        if b.platform != "matter":
            return self.err(409, "unsupported")
        f = [f for f in b.fabrics() if f["id"] == int(parts[0])]
        if not f:
            return self.err(404, "not_found")
        b.fabrics_gone.add(f[0]["id"])
        b.log("W", "matter", "removed a fabric from the settings page; %d left" % len(b.fabrics()))
        self.send(200, {"removed": 1, "restart": False})

    def put_setup_screen(self):
        screen = self.json().get("screen")
        if not isinstance(screen, str) or len(screen) >= 16:
            return self.bad()
        self.b.setup_screen = screen
        self.ok()

    def post_setup_finish(self):
        if self.b.admin == "unset":
            return self.err(409, "no_password")
        self.b.finish("by the page")
        self.ok()

    # ---- admin -----------------------------------------------------------------

    def new_session(self):
        sid = base64.urlsafe_b64encode(os.urandom(18)).decode()
        b = self.b
        b.sessions[sid] = now()
        while len(b.sessions) > 4:
            del b.sessions[min(b.sessions, key=b.sessions.get)]
        return {"Set-Cookie": "chb_session=%s; HttpOnly; SameSite=Strict; Path=/; Max-Age=604800" % sid}

    def post_admin_password(self):
        b, pw = self.b, self.json().get("password")
        if b.admin == "set":
            return self.err(409, "password_set")
        if b.mode == "setup" and self.via() == "hotspot":
            return self.err(403, "home_network_only")
        if not isinstance(pw, str) or len(pw) < 8 or len(pw.encode()) > 128:
            return self.bad()
        b.end_sessions()
        b.admin, b.admin_password = "set", pw
        b.log("I", "http", "Admin password set")
        self.send(200, {}, headers=self.new_session())

    def post_admin_decline(self):
        b = self.b
        if b.admin == "set":
            return self.err(409, "password_set")
        if self.via() != "home":
            return self.err(403, "home_network_only")
        b.admin = "declined"
        b.log("W", "http", "Going without an admin password")
        self.ok()

    def delete_admin_password(self):
        """Remove the password from Name & Network: the bridge then goes
        without one, as if it had been declined."""
        b = self.b
        if b.admin != "set":
            return self.err(409, "no_password")
        if self.via() != "home":
            return self.err(403, "home_network_only")
        if not self.check_password():
            return
        b.admin, b.admin_password = "declined", None
        b.end_sessions()
        b.log("W", "http", "Admin password removed")
        self.ok()

    def check_password(self):
        """The admin password again, counted toward the sign-in limit."""
        b = self.b
        if now() < b.locked_until:
            self.err(429, "too_many_attempts", retry_s=int(b.locked_until - now()) + 1)
            return False
        if b.admin != "set" or self.json().get("password") != b.admin_password:
            b.failed_logins += 1
            b.log("W", "http", "Wrong admin password")
            if b.failed_logins >= 5:
                b.failed_logins, b.locked_until = 0, now() + 30
                self.err(429, "too_many_attempts", retry_s=30)
            else:
                self.err(403, "wrong_password")
            return False
        b.failed_logins = 0
        return True

    def post_login(self):
        if self.check_password():
            self.send(200, {}, headers=self.new_session())

    def post_logout(self):
        self.b.sessions.pop(self.cookie(), None)
        for c in list(self.b.ws):
            self.b.drop_ws(c)  # each page connects again if it still may
        self.send(200, {}, headers={"Set-Cookie": "chb_session=; Max-Age=0; Path=/"})

    # ---- usage statistics --------------------------------------------------------

    def need_usage(self):
        if self.via() != "home":
            return self.err(403, "home_network_only")
        u = self.b.usage_info()
        return True if u and "ready" not in u else self.err(404, "not_found")

    def get_usage(self):
        if self.need_usage():
            self.send(200, self.b.usage_view())

    def put_usage(self):
        b, d = self.b, self.json()
        if not self.need_usage():
            return
        share = d.get("share")
        if not (isinstance(share, bool) if "share" in d else d.get("seen") is True):
            return self.bad()
        if b.sc["usage_save"] == "fail" and "share" in d:
            return self.err(500, "storage")
        b.usage["seen"] = True
        if "share" in d and share is not b.usage["share"]:
            b.usage["share"] = share
            if not (share and b.usage.pop("again", False) and b.usage_id):  # a second yes goes on with the number
                b.usage_id = "%d.%d" % (random.randint(1, 2**31 - 1), random.randint(1, 2**31 - 1)) if share else None
                b.usage_sent = None
            b.usage.pop("again", None)
            b.log("I", "usage", "Usage statistics turned %s" % ("on" if share else "off"))
        self.send(200, b.usage_view())

    # ---- network and time zone ---------------------------------------------------

    def network_view(self):
        b = self.b
        return {"hostname": b.hostname, "default_hostname": HOSTNAME, "ipv4": dict(b.ipv4),
                "current": b.current() if b.net_ssid else None}

    def get_network(self):
        self.send(200, self.network_view())

    def put_network(self):
        b, d = self.b, self.json()
        if not {"hostname", "ipv4"} & set(d):
            return self.bad()
        host = d.get("hostname", b.hostname)
        if host is None:
            host = HOSTNAME
        if not isinstance(host, str) or not HOST_RE.match(host):
            return self.err(400, "bad_hostname")
        v = d.get("ipv4", b.ipv4)
        if not isinstance(v, dict) or v.get("mode") not in ("dhcp", "static"):
            return self.bad()
        if v["mode"] == "static" and bad_ipv4(v):
            return self.err(400, "bad_address")
        if host != b.hostname:
            b.hostname = host
            b.wifi["hostname"] = b.hostname + ".local"
            b.log("I", "wifi", "hostname %s.local" % b.hostname)
        if "ipv4" in d:
            b.ipv4 = {k: (v.get(k) or "") if v["mode"] == "static" else ""
                      for k in ("ip", "netmask", "gateway", "dns")}
            b.ipv4["mode"] = v["mode"]
            b.log("I", "wifi", "IPv4 %s" % (b.ipv4["ip"] if v["mode"] == "static" else "from DHCP"))
        self.send(200, self.network_view())

    def get_timezone(self):
        self.send(200, self.b.tz)

    def put_timezone(self):
        d, tz = self.json(), self.b.tz
        if not isinstance(d.get("auto"), bool):
            return self.bad()
        if d["auto"]:
            tz["auto"] = True
        elif not valid_rule(d.get("rule")) or not isinstance(d.get("name"), str):
            return self.bad()
        else:
            tz.update(auto=False, name=d["name"][:63], rule=d["rule"], offset_min=rule_offset(d["rule"]))
        self.b.log("I", "boot", "time zone %s" % ("automatic" if tz["auto"] else tz["rule"]))
        self.send(200, tz)

    # ---- the bridge -----------------------------------------------------------------

    def get_status(self):
        b = self.b
        with b.lock:
            self.send(200, {"bridge": b.bridge_summary(), "account": b.account_view(),
                            "vacs": [v.summary() for v in b.vacs]})

    def bridge_view(self):
        b = self.b
        s, power, ram = b.bridge_summary(), b.sc["power"], b.sc["psram"] == "yes"
        on = b.mqtt["enabled"] and bool(b.mqtt["host"])
        low = power == "brownouts" and b.restart_reason == "brownout"
        running = {"uptime_s": s["uptime_s"], "started_at": int(b.started), "restart_reason": b.restart_reason,
                   "boot_count": b.boot_count, "clock_synced": True, "brownouts": 3 if low else 0,
                   "brownout_at": int(b.started) if low else None}
        if b.restart_reason == "crash":
            running["crash"] = {"task": "httpd", "why": "LoadProhibited", "pc": 1107558400,
                                "trace": "0x42012345 0x42023456", "uptime_s": 4560}
        return {
            "firmware": {"version": b.version, "slot": b.slot, "built": "2026-12-15 10:00:00", "idf": "v6.0-mock",
                         "matter": "mock" if b.sc["platforms"] == "both" else None, "homekit": "mock",
                         "image_size": 1500000, "slot_size": 3932160},
            "running": running,
            "hardware": {"chip": "ESP32-S3", "revision": "0.2", "cores": 2, "mhz": 240, "flash": 8388608,
                         "psram": 8388608 if ram else 0, "mac": "02:00:00:00:7f:3a", "bridge_id": BRIDGE_ID},
            "memory": {"heap_free": s["heap_free"], "heap_min": s["heap_min"], "heap_total": s["heap_total"],
                       "heap_largest": 110592, "psram_free": 7340032 if ram else None},
            "network": dict(b.current(), ssid=b.net_ssid, rssi=s["rssi"], rssi_level="good", channel=6,
                            bssid="02:00:00:00:00:01", hostname=b.hostname + ".local", hotspot=b.mode == "setup"),
            "services": {"platform": b.platform, "controllers": s["controllers"],
                         "mqtt": {"state": s["mqtt"],
                                  "broker": "%s:%d" % (b.mqtt["host"], b.mqtt["port"]) if on else None,
                                  "tls": on and b.mqtt["tls"], "client_id": b.mqtt_topic() if on else None},
                         "account": b.account_view()},
        }

    def get_bridge(self):
        self.send(200, self.bridge_view())

    def get_bridge_debug(self):
        b, i = self.b, self.bridge_view()
        fw, run, hw, mem, svc = (i[k] for k in ("firmware", "running", "hardware", "memory", "services"))
        lines = [
            "ChiriBridge32 %s" % fw["version"],
            "Bridge ID: %s" % BRIDGE_ID,
            "Slot: %s, built %s" % (fw["slot"], fw["built"]),
            "ESP-IDF %s, Matter %s, HomeKit %s" % (fw["idf"], fw["matter"] or "-", fw["homekit"]),
            "Chip: %s rev %s, %d cores, %d MHz, flash %d bytes, PSRAM %d bytes" % (
                hw["chip"], hw["revision"], hw["cores"], hw["mhz"], hw["flash"], hw["psram"]),
            "Uptime: %d s, restart reason %s, boot %d" % (run["uptime_s"], run["restart_reason"], run["boot_count"]),
            "Heap: free %d of %d, min %d, largest %d" % (mem["heap_free"], mem["heap_total"], mem["heap_min"],
                                                         mem["heap_largest"]),
            "Wi-Fi: signal %d dBm, channel 6, hotspot %s" % (i["network"]["rssi"],
                                                            "on" if i["network"]["hotspot"] else "off"),
            "Platform: %s, controllers %d" % (svc["platform"] or "none", svc["controllers"]),
            "MQTT: %s, TLS %s" % (svc["mqtt"]["state"], "on" if svc["mqtt"]["tls"] else "off"),
            "Account: %s, region %s, cloud %s" % (svc["account"]["state"], svc["account"]["region"],
                                                  "connected" if svc["account"]["cloud"] else "not connected"),
        ]
        for n, v in enumerate(b.vacs, 1):
            st = v.st or {}
            lines.append("Robot %d: roborock.vacuum.%s %s, dock %s, %s, state %s, error %s, dock error %s, via %s" % (
                n, v.model, v.robot.spec.firmware, st.get("dock"), v.phase, st.get("state"), st.get("error"),
                st.get("dock_error"), "the home network" if v.local else "the cloud"))
        self.send(200, "\n".join(lines) + "\n", "text/plain")

    def post_restart(self):
        self.b.log("I", "boot", "restart requested from the settings page")
        self.b.restart("restart")
        self.ok(202)

    # ---- logs and MQTT ------------------------------------------------------------

    def get_logs(self):
        b, after = self.b, self._query.get("after", "0")
        after = int(after) if after.isdigit() and int(after) <= b.seq else 0
        self.send(200, {"lines": [ln for ln in b.logs if ln["seq"] > after], "seq": b.seq})

    def mqtt_view(self):
        m = self.b.mqtt
        return {"enabled": m["enabled"], "host": m["host"], "port": m["port"], "tls": m["tls"], "user": m["user"],
                "password": {"set": m["password_set"]}, "topic": self.b.mqtt_topic(),
                "topic_default": "chiri_" + BRIDGE_ID, "telemetry_s": m["telemetry_s"],
                "ha_discovery": m["ha_discovery"], "state": m["state"] if m["enabled"] else "off", "error": m["error"]}

    def get_mqtt(self):
        self.send(200, self.mqtt_view())

    def put_mqtt(self):
        b, d = self.b, self.json()
        m = b.mqtt
        if not d:
            return self.bad()
        # The bridge's checks, in its order.
        host = d.get("host", m["host"])
        if not isinstance(host, str) or len(host.encode()) >= 64 or "/" in host:
            return self.err(400, "bad_host")
        port = d.get("port", m["port"])
        if not isinstance(port, int) or not 1 <= port <= 65535:
            return self.err(400, "bad_port")
        for k in ("user", "password"):
            if d.get(k) is not None and (not isinstance(d[k], str) or len(d[k].encode()) >= 64):
                return self.bad()
        # Null, empty or the default: follow the default.
        topic = d.get("topic", m["topic"])
        if topic in ("", "chiri_" + BRIDGE_ID):
            topic = None
        if topic is not None and (not isinstance(topic, str) or not re.match(r"^[A-Za-z0-9_-]{1,32}$", topic)):
            return self.err(400, "bad_topic")
        tele = d.get("telemetry_s", m["telemetry_s"])
        if not isinstance(tele, int) or not 10 <= tele <= 3600:
            return self.bad()
        if d.get("enabled", m["enabled"]) and not host:
            return self.err(400, "bad_host")
        for k in ("enabled", "host", "port", "tls", "user", "telemetry_s", "ha_discovery"):
            if k in d:
                m[k] = d[k]
        m["topic"] = topic
        if "password" in d:
            m["password_set"] = d["password"] is not None
        if not m["enabled"]:
            m.update(state="off", error=None)
            b.emit({"type": "mqtt", "state": "off", "error": None})
            return self.ok(202)
        m.update(state="connecting", error=None)
        b.emit({"type": "mqtt", "state": "connecting", "error": None})

        def done():
            if b.sc["mqtt"] == "error" or m["host"] == "fail":
                m.update(state="error", error="refused")
                b.log("E", "mqtt", "connect to %s:%s failed: connection refused" % (m["host"], m["port"]))
            else:
                m.update(state="connected", error=None)
                b.log("I", "mqtt", "connected to %s:%s" % (m["host"], m["port"]))
            b.emit({"type": "mqtt", "state": m["state"], "error": m["error"]})
        later(1.6, done)
        self.ok(202)

    # ---- firmware ------------------------------------------------------------------

    def firmware_view(self):
        b = self.b
        chs = self.channels()
        channel = b.channel if b.channel in chs else "stable"
        return {"version": b.version, "slot": b.slot, "previous": b.previous,
                "source": "example.com/chiribridge32/firmware",
                "channel": channel, "channels": chs, "chip": "ESP32-S3", "build": "esp32s3",
                "signed_only": b.signed_only, "ota": b.ota}

    def channels(self):
        return ["stable", "beta"] if self.b.sc["channels"] == "both" else ["stable"]

    def get_firmware(self):
        self.send(200, self.firmware_view())

    def put_firmware(self):
        b, on = self.b, self.json().get("signed_only")
        if not isinstance(on, bool):
            return self.bad()
        if b.ota["phase"] in OTA_BUSY:
            return self.err(409, "busy")
        b.signed_only = on
        b.log("W", "ota", "Official Versions Only is %s" % (
            "on" if on else "off: firmware the project didn't sign can be installed"))
        if b.ota["phase"] == "rejected":
            b.ota.update(phase="idle", error=None)
        self.send(200, self.firmware_view())

    def put_firmware_channel(self):
        ch = self.json().get("channel")
        if ch not in self.channels():
            return self.err(400, "bad_channel")
        if self.b.ota["phase"] in OTA_BUSY:
            return self.err(409, "busy")
        # Kept even when a later scenario offers fewer channels, as the bridge does.
        self.b.channel, self.b.looked = ch, False
        self.ota_event()
        self.send(200, self.firmware_view())

    def post_firmware_check(self):
        b = self.b
        time.sleep(0.9)
        if b.sc["update"] == "check_failed":
            return self.err(502, "check_failed")
        latest, notes = b.release()
        b.looked = True
        self.ota_event()
        newer = version_key(latest) > version_key(b.version)
        back = b.own and not newer
        self.send(200, {"latest": latest, "available": newer or back, "newer": newer, "back": back, "notes": notes})

    def ota_event(self):
        self.b.emit(dict(self.b.ota, type="ota", update=self.b.update()))

    def install(self, version, own=False):
        """Download progress, signature check, restart, self-test."""
        b = self.b

        def run():
            for pct in range(0, 101, 10):
                b.ota.update(phase="download", pct=None if b.sc["size"] == "unknown" else pct, version=version,
                             error=None)
                self.ota_event()
                time.sleep(0.4)
            b.ota.update(phase="verify", pct=None)
            self.ota_event()
            time.sleep(1.0)
            b.log("I", "ota", "image %s verified, restarting" % version)
            self.swap(version, own)
        threading.Thread(target=run, daemon=True).start()

    def swap(self, version, own):
        """The restart into the other slot."""
        b = self.b
        b.ota.update(phase="restart", version=version, pct=None, error=None)
        self.ota_event()

        def swapped():
            b.previous, b.version, b.own, b.looked = b.version, version, own, False
            b.slot = "ota_1" if b.slot == "ota_0" else "ota_0"
            b.ota.update(phase="confirm")

            def confirmed():
                b.ota.update(phase="done")
                b.log("I", "ota", "running %s, marked valid" % version)
                self.ota_event()
            later(3, confirmed)
        b.restart("update", swapped)

    def post_firmware_install(self):
        b = self.b
        if b.ota["phase"] in OTA_BUSY:
            return self.err(409, "busy")
        latest, _ = b.release()
        # The page names the version whose notes it showed.
        want = self.json().get("version")
        if b.sc["update"] == "check_failed":
            return self.err(502, "check_failed")
        if want is not None and want != latest:
            return self.err(409, "changed")
        if version_key(latest) <= version_key(b.version) and not b.own:
            return self.err(502, "check_failed")
        b.log("I", "ota", "downloading %s" % latest)
        b.ota.update(phase="download", pct=0, version=latest, error=None)
        self.install(latest)
        self.ok(202)

    def post_firmware_upload(self):
        b, data = self.b, self._body
        if b.ota["phase"] in OTA_BUSY:
            return self.err(409, "busy")
        outcome = b.sc["upload"]
        own = outcome == "auto" and (b"UNSIGNED" in data or b"BADSIG" in data)
        if outcome == "auto":
            if not data or data[0] != 0xE9:
                outcome = "not_firmware"
            elif b"DAMAGED" in data:
                outcome = "damaged"
            elif b"UNSIGNED" in data and b.signed_only:
                outcome = "unsigned"
            elif b"BADSIG" in data and b.signed_only:
                outcome = "bad_signature"
            elif b"CHIP-C6" in data:
                outcome = "wrong_chip"
            elif b"FLASH-4MB" in data:
                outcome = "wrong_build"
            else:
                outcome = "ok"
        time.sleep(1.0)
        if outcome != "ok":
            b.log("W", "ota", "rejected upload (%d bytes): %s, boot slot unchanged" % (len(data), outcome))
            extra = {"wrong_chip": {"image_chip": "ESP32-C6", "chip": "ESP32-S3"},
                     "wrong_build": {"image_flash": "4MB", "flash": "8MB"}}.get(outcome, {})
            return self.err(400, outcome, **extra)
        b.log("I", "ota", "upload of %d bytes verified" % len(data))
        self.ok()
        self.swap("0.1.1-upload", own)

    # ---- settings backup -------------------------------------------------------------

    def post_backup(self):
        b = self.b
        # A bridge without a password sends it at once.
        if b.admin == "set" and not self.check_password():
            return
        docs = {"net": {"ssid": b.net_ssid or "Home Network", "pass": "mock-password"},
                "mqtt": {"host": b.mqtt["host"], "port": b.mqtt["port"]}}
        for i, v in enumerate(b.vacs):
            docs["u%02d" % i] = {"id": v.id, "name": v.name, "model": "roborock.vacuum." + v.model, "slug": v.slug,
                                 "show": sorted(v.show)}
        doc = {"chiribridge32_backup": 1, "bridge_id": BRIDGE_ID, "firmware": b.version, "created_at": int(now()),
               "docs": docs}
        name = "chiribridge32-%s-%s.json" % (BRIDGE_ID.lower(), time.strftime("%Y-%m-%d"))
        self.send(200, json.dumps(doc, ensure_ascii=False, indent=1), "application/json",
                  {"Content-Disposition": 'attachment; filename="%s"' % name})

    def parse_backup(self):
        d = self.json()
        if d.get("chiribridge32_backup") != 1 or not isinstance(d.get("docs"), dict):
            self.err(400, "not_a_backup")
            return None
        return d

    def post_restore_check(self):
        d = self.parse_backup()
        if not d:
            return
        docs, fw = d["docs"], str(d.get("firmware") or "")
        self.send(200, {"bridge_id": d.get("bridge_id"), "firmware": fw, "created_at": d.get("created_at"),
                        "network": (docs.get("net") or {}).get("ssid"),
                        "vacs": sum(1 for k in docs if re.match(r"^u\d\d$", k)),
                        "same_bridge": d.get("bridge_id") == BRIDGE_ID,
                        "newer": version_key(fw) > version_key(self.b.version)})

    def post_restore(self):
        d = self.parse_backup()
        if not d:
            return
        b = self.b

        def restored():
            # The robots of the file, as far as the account has them.
            old = {v.id: v for v in b.vacs}
            b.vacs = []
            for key in sorted(k for k in d["docs"] if re.match(r"^u\d\d$", k)):
                u = d["docs"][key]
                dev = next((x for x in b.devices if x["id"] == u.get("id")), None)
                if dev and len(b.vacs) < VACS_MAX:
                    v = old.get(dev["id"]) or Vac(b, dev)
                    v.name, v.show = u.get("name") or dev["name"], set(u.get("show") or ()) & set(SHOWS)
                    b.vacs.append(v)
        b.log("I", "boot", "settings restored, restarting")
        b.restart("restore", restored)
        self.ok(202)

    def post_factory_reset(self):
        b, d = self.b, self.json()
        if str(d.get("bridge_id") or "").upper() != BRIDGE_ID:
            return self.err(400, "bad_confirm")
        if b.admin == "set" and not self.check_password():
            return
        b.log("W", "boot", "erasing every setting, restarting")

        def erased():
            # As right after installing: setup mode, nothing saved.
            b.sc.update(mode="setup", admin="unset")
            b.reset()
        b.restart("power_on", erased)
        self.ok(202)


class Server(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True

    def __init__(self, addr, bridge, verbose):
        super().__init__(addr, Handler)
        self.bridge = bridge
        self.verbose = verbose
        self.built_at = 0
        self.build_lock = threading.Lock()

    def sources_mtime(self):
        files = (list((ROOT / "web" / "src").glob("*")) + list(I18N_SRC.rglob("*.json"))
                 + [ROOT / "tools" / "i18n.py", ROOT / "tools" / "build_web.py"])
        return max((f.stat().st_mtime for f in files), default=0)

    def rebuild_if_changed(self):
        with self.build_lock:
            m = self.sources_mtime()
            if m <= self.built_at and (DIST / "index.html.gz").exists():
                return
            build()
            self.built_at = m


def build():
    r = subprocess.run([sys.executable, "-B", str(ROOT / "tools" / "build_web.py"), "--i18n", str(I18N_SRC),
                        "--warn-size", "--quick"])
    if r.returncode:
        print("mock: build_web.py failed; serving the last good build", file=sys.stderr)


def fmt_scenario(sc):
    return ",".join("%s=%s" % (k, v) for k, v in sc.items() if v != DEFAULTS[k]) or "(defaults)"


def valid_choice(k, v):
    return k in SCENARIOS and (v in SCENARIOS[k][0] or (k in NUMBERS and bool(re.match(r"^\d{1,4}(\.\d+)?$", v))
                                                        and (k == "speed" or v.isdigit())))


def parse_scenario(text):
    sc = dict(DEFAULTS)
    for item in filter(None, (text or "").split(",")):
        k, _, v = item.partition("=")
        k, v = k.strip(), v.strip()
        if not valid_choice(k, v):
            raise SystemExit("unknown scenario %r; choices:\n%s" % (item, scenario_help()))
        sc[k] = v
    return sc


def scenario_help():
    return "\n".join("  %-10s %s\n             %s" % (k, "|".join(v[0]), v[1]) for k, v in SCENARIOS.items())


def main():
    global I18N_SRC
    ap = argparse.ArgumentParser(description="Fake ChiriBridge32 for web UI work.",
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog="scenarios (first value is the default):\n" + scenario_help())
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--bind", default="127.0.0.1", help="address to listen on (default 127.0.0.1)")
    ap.add_argument("--scenario", default="", help="comma-separated key=value pairs, see below")
    ap.add_argument("--names", choices=("mixed", *ONE_LANGUAGE), default="mixed",
                    help="robots, rooms and routines named in one language (default mixed)")
    ap.add_argument("-v", "--verbose", action="store_true", help="log every request")
    ap.add_argument("--i18n", default=str(i18n.I18N_DIR),
                    help="language data to build the page from (default: i18n); for example a copy "
                         "made by 'tools/i18n.py pseudo', to spot text that bypasses the string tables")
    args = ap.parse_args()
    if args.names != "mixed":
        one_language(args.names)
    I18N_SRC = Path(args.i18n).resolve()

    sc = parse_scenario(args.scenario)
    bridge = Bridge(sc, args.port)
    server = Server((args.bind, args.port), bridge, args.verbose)
    server.rebuild_if_changed()
    threading.Thread(target=bridge.ticker, daemon=True).start()
    sys.stdout.reconfigure(line_buffering=True)
    print("mock: serving on http://localhost:%d (as the setup hotspot) and http://127.0.0.1:%d (as the home network)"
          % (args.port, args.port))
    print("mock: scenario %s; admin password when set: %s" % (fmt_scenario(sc), ADMIN_PASSWORD))
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
