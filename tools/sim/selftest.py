#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests of the simulated robots and cloud.

    python tools/sim/selftest.py [-v] [PART ...]

with a Python that has the package "cryptography", as ESP-IDF's has. Every
port is one the system picks, so it can run beside anything else.

A server and a client written from the same notes agree even where both are
wrong. So the client here has its own frames and ciphers instead of
cloud.py's, and both are first checked against frames, keys and signatures
that another implementation of the protocol made (VECTORS, the ones of
test/host/test_rr_proto.c).
"""

import argparse
import asyncio
import base64
import gzip
import hashlib
import hmac
import json
import math
import random
import re
import signal
import socket
import struct
import subprocess
import sys
import time
import urllib.parse
import zlib
from pathlib import Path

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import cloud  # noqa: E402
import robot as robots  # noqa: E402
import rrmap  # noqa: E402
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes  # noqa: E402

failed, passed = [], 0
verbose = False


def check(got, want=True, what=""):
    global passed
    if got == want:
        passed += 1
        return True
    line = sys._getframe(1).f_lineno
    failed.append("line %d: %s got %.300r, wanted %.300r" % (line, what, got, want))
    print("  FAILED " + failed[-1])
    return False


def refused(call, code=None, what=""):
    """Whether the robot refuses this call."""
    try:
        got = call()
    except robots.RobotError as e:
        return check(e.code, code or e.code, what)
    return check(got, "a refusal", what)


# ---- The client's own ciphers and frames ------------------------------------------------------------------

def aes(mode, key, data, encrypt=True):
    c = Cipher(algorithms.AES(key), mode)
    c = c.encryptor() if encrypt else c.decryptor()
    return c.update(data) + c.finalize()


def padded(b):
    return b + bytes([16 - len(b) % 16]) * (16 - len(b) % 16)


def stripped(b):
    assert b and 1 <= b[-1] <= 16 and b.endswith(b[-1:] * b[-1]), "padding"
    return b[:-b[-1]]


def scrambled(ts, key):
    h = "%08x" % ts
    return (h[5] + h[6] + h[3] + h[7] + h[1] + h[2] + h[0] + h[4] + key + "TXdfu$jyZ#TZHsg4").encode()


def be32(*numbers):
    return b"".join(n.to_bytes(4, "big") for n in numbers)


class Wire:
    """Makes and opens frames; for L01 with the two nonces of its connection."""

    def __init__(self, key, version="1.0", nonces=(0, 0)):
        self.key, self.version, self.nonces = key, version, nonces

    def _gcm(self, seq, rnd, ts):
        key = hashlib.sha256(scrambled(ts, self.key)).digest()
        nonce = hashlib.sha256(be32(seq, rnd, ts)).digest()[:12]
        return key, nonce, be32(seq, self.nonces[0], self.nonces[1], rnd, ts)

    def make(self, protocol, plain, seq, rnd, ts):
        head = self.version.encode() + be32(seq, rnd, ts) + protocol.to_bytes(2, "big")
        if plain is not None:
            if self.version == "L01":
                key, nonce, aad = self._gcm(seq, rnd, ts)
                c = Cipher(algorithms.AES(key), modes.GCM(nonce)).encryptor()
                c.authenticate_additional_data(aad)
                sealed = c.update(plain) + c.finalize()
                sealed += c.tag
            else:
                sealed = aes(modes.ECB(), hashlib.md5(scrambled(ts, self.key)).digest(), padded(plain))
            head += len(sealed).to_bytes(2, "big") + sealed
        return head + be32(zlib.crc32(head))

    def open(self, raw):
        """(protocol, seq, random, ts, plain); an AssertionError or InvalidTag when something is wrong."""
        if len(raw) == 21 and raw[16] == 1:
            assert raw[-4:] == bytes(4), "zeros in the answer to a hello"
        else:
            assert zlib.crc32(raw[:-4]) == int.from_bytes(raw[-4:], "big"), "checksum"
        assert raw[:3] == self.version.encode(), "version"
        seq, rnd, ts = (int.from_bytes(raw[i:i + 4], "big") for i in (3, 7, 11))
        protocol = int.from_bytes(raw[15:17], "big")
        if len(raw) == 21:
            return protocol, seq, rnd, ts, None
        assert int.from_bytes(raw[17:19], "big") == len(raw) - 23, "length"
        sealed = raw[19:-4]
        if self.version == "L01":
            key, nonce, aad = self._gcm(seq, rnd, ts)
            c = Cipher(algorithms.AES(key), modes.GCM(nonce, sealed[-16:])).decryptor()
            c.authenticate_additional_data(aad)
            return protocol, seq, rnd, ts, c.update(sealed[:-16]) + c.finalize()
        return protocol, seq, rnd, ts, stripped(aes(modes.ECB(), hashlib.md5(scrambled(ts, self.key)).digest(), sealed,
                                                    False))


# ---- Known answers ---------------------------------------------------------------------------------------------

TS = 1767000000
PLAIN = b'{"dps":{"101":"{\\"id\\":7,\\"method\\":\\"get_status\\",\\"params\\":[]}"},"t":1767000000}'
VECTORS = {
    "1.0": "312e300000000100001267695247c000650060104288cc362eb374a9d7e78c4c60740384b1c179a125dfd72a80fb500b7589ccd8fef11ff"
           "96fd14d7f2a5472d9850ac940b8219ca294967b8a7c8e17ab3acd0fe24a4bf593763d0493a00319aa9acb57465e6d0b3dc7d1bb9984b307"
           "52878dedcf88d4b1",
    "L01": "4c30310000000200001268695247c000040063f284f57b86277d75aff4e1c2ad4e5d3173f873d14b309a58f0b6f67ac0292d272c2540a39"
           "6261a48ae010ffd3c6c077b36a91471d5334cdeba48e4a373ac8c3479eae379559929d26ab986381be229a572aa17bdeabe74d0dd06c289"
           "29a90d3e3a6ce7f67509be",
    "hello": "4c30310000000100003039695247c0000006099b03",
    "announcement": "312e300000000900010030773ca9f1cdfe55acae004b63eee88e20a89c88ac873d619d284520c4319115743602d3c5b5aa0c67d"
                    "49083811c49eb0cbda6b319",
    "map": "676969357159796800000000000000002a00000000000000a1217a8d343ff95519a5f2499bd44abf5c64d2f5d37106acf7bf521a54a52bf"
           "ead20db0d780c5dafd3511736afada489",
    "gzip": "1f8b08000000000000132b2a52c84d2c5048cecf2b49cd2b01003de63ad70e000000",
}


def test_vectors():
    key, nonces = "0123456789abcdef", (12345, 23456)
    for version, protocol, seq, rnd in (("1.0", 101, 1, 4711), ("L01", 4, 2, 4712)):
        want = bytes.fromhex(VECTORS[version])
        check(Wire(key, version, nonces).make(protocol, PLAIN, seq, rnd, TS), want, "client " + version)
        check(Wire(key, version, nonces).open(want), (protocol, seq, rnd, TS, PLAIN))
        f = cloud.Frame(version, seq, rnd, TS, protocol)
        check(cloud.seal(f, key, PLAIN, nonces), want, "cloud " + version)
        check(cloud.unseal(cloud.frame_read(want), key, nonces), PLAIN)
    hello = bytes.fromhex(VECTORS["hello"])
    check(Wire(key, "L01").make(0, None, 1, 12345, TS), hello)
    check(cloud.frame_write(cloud.Frame("L01", 1, 12345, TS, 0)), hello)
    check(cloud.announcement(b'{"duid":"abc123","ip":"192.0.2.7"}', "1.0", 9).hex(), VECTORS["announcement"])
    check(cloud.map_message("gii5qYyh", 42, bytes.fromhex("00112233445566778899aabbccddeeff"),
                            bytes.fromhex(VECTORS["gzip"])).hex(), VECTORS["map"])
    a = App(None)
    a.rriot = {"u": "user", "s": "secret", "k": "key", "h": "hmackey"}
    check(a.names(), ("c6d6afb9", "938f62d6603bde9c", "gii5qYyh"))
    check(a.hawk("/v2/user/homes/12", nonce="abcdef", ts=TS),
          'Hawk id="user", s="secret", ts="1767000000", nonce="abcdef", '
          'mac="8Fl9k5amWQ+MNYp4MhfHRIErNXsifzuleSN8OQYBEPg="')
    check(a.password("pa55 word", "0123456789abcdef"), "ZVWtQiftHc+RkvhHyLGsZQ==")
    check(a.client_id("someone@example.com", "device"), "kmYti2PUNWQsTgFa5axOfg==")


# ---- Maps ---------------------------------------------------------------------------------------------------------

def read_map(blob):
    """A map file taken apart, not with rrmap's reader."""
    raw = gzip.decompress(blob)
    check(raw[:2], b"rr")
    head, size, major, minor, flag, counter = struct.unpack_from("<HIHHII", raw, 2)
    check((head, major, size + 20), (20, 1, len(raw)))
    m, at = {"flag": flag, "counter": counter, "order": []}, head
    while at < len(raw):
        kind, hl, dl = struct.unpack_from("<HHI", raw, at)
        extra, data = raw[at + 8:at + hl], raw[at + hl:at + hl + dl]
        m["order"].append(kind)
        if kind == 2:
            m["rooms"] = struct.unpack("<I", extra[:-16])[0] if len(extra) == 20 else None
            m["top"], m["left"], m["height"], m["width"] = struct.unpack("<4i", extra[-16:])
            m["cells"] = data
            check(len(data), m["height"] * m["width"])
        elif kind in (1, 8):
            m["charger" if kind == 1 else "robot"] = struct.unpack("<3i", data)
        elif kind in (3, 5):
            n, width, _ = struct.unpack("<3I", extra)
            check((width, len(data)), (4, 4 * n))
            m["path" if kind == 3 else "goto"] = [struct.unpack_from("<2H", data, 4 * i) for i in range(n)]
        elif kind in (6, 9, 10, 12):
            n, each = struct.unpack("<I", extra)[0], {6: 4, 10: 4, 9: 8, 12: 8}[kind]
            check(len(data), 2 * each * n)
            m[kind] = [struct.unpack_from("<%dH" % each, data, 2 * each * i) for i in range(n)]
        elif kind == 7:
            m["target"] = struct.unpack("<2H", data)
        elif kind == 11:
            check(struct.unpack("<I", extra)[0], len(data))
            m["active"] = list(data)
        elif kind in (17, 18):
            m["carpet" if kind == 17 else "mop"] = data
        elif kind == 1024:
            check(data, hashlib.sha1(raw[:at + hl]).digest(), "digest")
            check(at + hl + dl, len(raw))
        at += hl + dl
    check(m["order"][-1], 1024)
    return m


def cell_of(m, x, y):
    return m["cells"][(int(y) // 50 - m["top"]) * m["width"] + int(x) // 50 - m["left"]]


def test_maps():
    for flag, floor in enumerate(rrmap.FLOORS):
        r = robots.Robot("a147", now=0)
        r.flag = flag
        r.x, r.y = floor.charger
        m = read_map(r.map(0))
        check(m["rooms"], len(floor.rooms))
        check(m["flag"], flag)
        check({c >> 3 for c in m["cells"] if c & 7 == 7}, set(floor.rooms))
        check(m["charger"][:2], floor.charger)
        check(m["robot"][:2], floor.charger)
        for n in floor.rooms:
            lanes = floor.lanes(n)
            check(len(lanes) > 10)
            check(all(cell_of(m, *p) & 7 == 7 for p in lanes), True, "lanes are on the floor")
            area = sum(math.dist(a, b) for a, b in zip(lanes, lanes[1:])) * rrmap.LANE * rrmap.CELL
            check(0.6 < area / floor.rooms[n].area < 1.4, True, "lanes cover room %d: %.2f" % (
                n, area / floor.rooms[n].area))
    check(len(rrmap.FLOORS[0].rooms) >= 6)
    # Every room can be reached from every other, around the walls.
    floor = rrmap.FLOORS[0]
    for a in floor.rooms:
        for b in floor.rooms:
            at = floor.lanes(a)[0]
            for p in floor.way(at, floor.lanes(b)[0]):
                between = [(at[0] + (p[0] - at[0]) * i / 40, at[1] + (p[1] - at[1]) * i / 40) for i in range(41)]
                if not all(floor.room_at(*q) for q in between):
                    check(between, "no wall on the way", "%d to %d" % (a, b))
                at = p
    now = time.time()
    for _ in range(10):
        r.map(0)
    check((time.time() - now) / 10 < 0.2, True, "a map takes too long")
    # An old robot's has no rooms, no carpet, no mop.
    m = read_map(robots.Robot("s5", now=0).map(0))
    check((m["rooms"], m["order"]), (None, [2, 1, 8, 3, 9, 10, 1024]))
    check(set(m["cells"]), {0, 1, 255})


# ---- A robot's life -------------------------------------------------------------------------------------------------

class Life:
    """A robot and its clock, which goes only when asked."""

    def __init__(self, model="a147", **more):
        self.now = 1_800_000_000.0
        self.r = robots.Robot(model, now=self.now, **more)

    def call(self, method, params=None):
        return self.r.call(method, params, self.now)

    @property
    def s(self):
        return self.call("get_status")[0]

    def wait(self, seconds):
        self.now += seconds
        self.r.tick(self.now)

    def until(self, state, limit=6 * 3600, step=5):
        """The states on the way there."""
        seen = [self.s["state"]]
        while seen[-1] != state and limit > 0:
            self.wait(step)
            limit -= step
            if self.s["state"] != seen[-1]:
                seen.append(self.s["state"])
        check(seen[-1], state, "after %r" % seen)
        return seen


def test_clean():
    a = Life()
    check(a.s["state"], 100)
    records = a.call("get_clean_summary")["records"]
    check(a.call("app_start"), ["ok"])
    check(a.until(5), [23, 5])  # the mop is wetted first
    check(a.s["in_cleaning"], 1)
    seen, areas, percents = a.until(6), [], []
    check(seen, [5, 26, 23, 5, 6], "washes in between")
    s = a.s
    check((s["clean_percent"], s["in_cleaning"], s["in_returning"]), (100, 0, 1))
    check(s["clean_area"], rrmap.FLOORS[0].area)
    check(30 * 60 < s["clean_time"] < 60 * 60, True, "clean_time %d" % s["clean_time"])
    check(a.until(100, step=1), [6, 15, 22, 23, 8, 100])
    check((a.s["dry_status"], a.r.battery), (1, 100.0), "the mop dries for longer than the battery charges")
    a.wait(3 * 3600)
    check((a.s["dry_status"], a.s["state"]), (0, 100))
    summary = a.call("get_clean_summary")
    check(summary["records"][1:], records[:len(summary["records"]) - 1])
    r = a.call("get_clean_record", [summary["records"][0]])[0]
    check((r["complete"], r["finish_reason"], r["clean_type"], r["start_type"], r["map_flag"]), (1, 56, 1, 2, 0))
    check(r["area"], rrmap.FLOORS[0].area)
    check(r["wash_count"] >= 1)
    check(a.call("get_clean_record_map", [r["begin"]]), ["ok"])
    m = read_map(a.r.take_blob())
    check(len(m["path"]) > 2000)
    check(a.call("get_clean_record_map", {"start_time": records[2]}), ["ok"])
    read_map(a.r.take_blob())
    refused(lambda: a.call("get_clean_record", [5]), -10005)

    # Rooms: progress, the map, a pause.
    check(a.call("app_segment_clean", [{"segments": [17, 18], "repeat": 1}]), ["ok"])
    a.until(18)
    for _ in range(12):
        a.wait(30)
        areas.append(a.s["clean_area"])
        percents.append(a.s["clean_percent"])
    check(areas, sorted(areas))
    check(percents, sorted(percents))
    check(0 < percents[0] < percents[-1])
    check(a.s["in_cleaning"], 3)
    m = read_map(a.r.map(a.now))
    check(m["active"], [17, 18])
    check(len(m["mop"]), len(m["path"]))
    check(1 in m["mop"])
    check(cell_of(m, *m["robot"][:2]) & 7, 7)
    check(math.dist(m["path"][-1], m["robot"][:2]) < 200)
    check(a.call("app_pause"), ["ok"])
    x = a.r.x
    a.wait(600)
    check((a.s["state"], a.s["in_cleaning"], a.r.x), (10, 3, x))
    refused(lambda: a.call("resume_zoned_clean"), -10007)
    check(a.call("resume_segment_clean"), ["ok"])
    check(a.s["state"], 18)
    a.call("app_pause")
    # app_start on a paused clean of rooms starts one of everything.
    a.call("app_start")
    check((a.s["state"], a.s["in_cleaning"]), (5, 1))
    check(a.call("get_clean_record", [a.call("get_clean_summary")["records"][0]])[0]["complete"], 0)
    a.wait(60)
    check(a.call("app_stop"), ["ok"])
    check((a.s["state"], a.s["in_cleaning"]), (3, 0))
    check(a.call("app_charge"), ["ok"])
    check(a.until(100)[0], 6)

    # Zones, twice; a place; a spot.
    x, y = rrmap.FLOORS[0].lanes(20)[0]
    a.call("app_zoned_clean", [[x, y, x + 2000, y + 1500, 2]])
    a.until(17)
    a.wait(60)
    check(read_map(a.r.map(a.now))[6], [(x, y, x + 2000, y + 1500)])
    check(a.s["in_cleaning"], 2)
    a.until(6)
    check(0.65 < a.s["clean_area"] / 3e6 < 1.35, True, "two rounds, one area: %d" % a.s["clean_area"])
    a.until(100)
    a.call("app_goto_target", [x, y])
    check(a.s["state"], 16)
    m = read_map(a.r.map(a.now))
    check((m["target"], len(m["goto"]) > 2), ((x, y), True))
    a.until(3)
    check(math.dist((a.r.x, a.r.y), (x, y)) < 60)
    a.call("app_spot")
    check(a.s["state"], 11)
    a.until(6)
    for wrong in ([], [[1, 2, 3, 4]], "x"):
        refused(lambda: a.call("app_zoned_clean", wrong), -10005)
    for wrong in ([], [{"segments": []}], [{"segments": [99]}], [{"segments": [17], "repeat": 9}], [["17"]]):
        refused(lambda: a.call("app_segment_clean", wrong), -10005)


def test_trouble():
    a = Life("a38")
    # Not enough battery for all of it: to the dock and on.
    a.call("app_start")
    a.wait(600)
    a.r.set_fault("battery", 21)
    seen = a.until(8)
    check(seen, [5, 6, 15, 8] if 15 in seen else [5, 6, 8])
    check(a.s["in_cleaning"], 1)
    check(a.until(5), [8, 5])
    check(a.s["battery"] >= 75)
    a.r.set_fault("error", 5)
    check((a.s["state"], a.s["error_code"]), (12, 5))
    a.wait(100)
    a.r.set_fault("error", 0)
    check(a.s["state"], 10)
    check(a.call("app_start"), ["ok"])
    check(a.s["state"], 5)
    a.r.set_fault("locked", 1)
    refused(lambda: a.call("app_charge"), -10007)
    check(a.call("app_charge"), ["ok"])
    a.until(100)

    # What the dock does by itself, and what it shows.
    a = Life()
    a.call("app_start_collect_dust")
    check(a.until(100, step=1), [22, 100])
    a.call("app_start_wash")
    refused(lambda: a.call("app_start_collect_dust"), -10007)
    refused(lambda: a.call("app_start"), -10007)
    check(a.until(100), [23, 100])
    check((a.s["dry_status"], a.s["rdt"] > 0), (1, True))
    a.call("app_set_dryer_status", {"status": 0})
    check(a.until(100, step=1), [202, 100])
    check(a.s["dss"], 2216)
    a.r.set_fault("clean_water", 1)
    check(a.s["dss"] >> 2 & 3, 1)
    # A floor with a dock of its own.
    check(a.call("load_multi_map", [1]), ["ok"])
    check(a.call("get_map_v1"), ["retry"])
    a.wait(5)
    check(a.s["map_status"], 7)
    check(len(a.call("get_room_mapping")), 5)
    refused(lambda: a.call("load_multi_map", [3]), -10005)
    a.call("app_start")
    refused(lambda: a.call("load_multi_map", [0]), -10007)
    lists = a.call("get_multi_maps_list")[0]
    check(([m["mapFlag"] for m in lists["map_info"]], lists["map_info"][1]["rooms"][0]["iot_name"]),
          ([0, 1], "Main bedroom"))
    # By hand.
    a = Life("s5")
    a.call("app_rc_start")
    check(a.s["state"], 7)
    x, y = a.r.x, a.r.y
    a.call("app_rc_move", [{"omega": 0, "velocity": 0.2, "seqnum": 1, "duration": 1500}])
    a.wait(2)
    check(abs(math.dist((x, y), (a.r.x, a.r.y)) - 300) < 5)
    a.call("app_rc_move", [{"omega": 0, "velocity": 0.2, "seqnum": 1, "duration": 1500}])  # an old one
    x, angle = a.r.x, a.r.angle
    a.call("app_rc_move", [{"omega": 1.0, "velocity": 0, "seqnum": 2, "duration": 1000}])
    a.wait(2)
    check((a.r.x, abs(a.r.angle - angle - 57.3) < 0.1), (x, True))
    for n in range(3, 40):  # against the wall, and no further
        a.call("app_rc_move", [{"omega": 0, "velocity": 0.3, "seqnum": n, "duration": 1000}])
        a.wait(1)
    check(a.r.floor.can_be(a.r.x, a.r.y))
    a.call("app_rc_end")
    check(a.s["state"], 3)
    refused(lambda: a.call("app_rc_move", [{"omega": 0, "velocity": 0, "seqnum": 1, "duration": 1}]), -10007)


def test_settings():
    a = Life()
    for name, need, value in robots.SETTINGS:
        check(a.call("get_" + name), value)
        new = {k: 2 if v == 1 else 1 for k, v in value.items()}
        check(a.call("set_" + name, new), ["ok"])
        check(a.call("get_" + name), new)
        refused(lambda: a.call("set_" + name, {"wrong": 1}), -10005)
        check(Life("s5").call("get_" + name), "unknown_method")
    a.call("change_sound_volume", [35])
    check(a.call("get_sound_volume"), [35])
    a.call("set_dnd_timer", [23, 30, 7, 15])
    d = a.call("get_dnd_timer")
    check((d["start_hour"], d["start_minute"], d["end_hour"], d["end_minute"], d["enabled"]), (23, 30, 7, 15, 1))
    a.call("close_dnd_timer")
    check((a.call("get_dnd_timer")["enabled"], a.s["dnd_enabled"]), (0, 0))
    refused(lambda: a.call("set_dnd_timer", [25, 0, 1, 0]), -10005)
    a.call("set_valley_electricity_timer", [1, 0, 5, 0])
    check(a.call("get_valley_electricity_timer")["enabled"], 1)
    a.call("app_set_dryer_setting", {"status": 1, "on": {"dry_time": 14400}})
    check(a.call("app_get_dryer_setting")["on"]["dry_time"], 14400)
    check(a.call("get_consumable")[0]["main_brush_work_time"] > 0)
    a.call("reset_consumable", ["main_brush_work_time"])
    check(a.call("get_consumable")[0]["main_brush_work_time"], 0)
    a.call("find_me")
    check(a.s["is_locating"], 1)
    a.wait(11)
    check(a.s["is_locating"], 0)

    a.call("set_clean_motor_mode", [{"fan_power": 105, "water_box_mode": 240, "mop_mode": 303}])
    check((a.s["fan_power"], a.s["water_box_mode"], a.s["mop_mode"]), (105, 240, 303))
    a.call("app_start")
    a.until(6301)  # the mop alone
    a.call("app_stop")
    refused(lambda: a.call("set_custom_mode", [99]), -10005)
    check(Life("a38").call("set_mop_mode", [300]), "unknown_method")
    check(Life("s5").call("set_water_box_custom_mode", [202]), "unknown_method")
    old = Life("s5", fan_codes="old")
    old.call("set_custom_mode", [75])
    check(old.s["fan_power"], 75)
    check("water_box_mode" in old.s, False)

    # Each room its own way: the whole table is replaced, and mop_mode must be there.
    refused(lambda: a.call("set_customize_clean_mode", [{"segment": 17, "fan_power": 104}]), -10005)
    row = {"segment": 17, "fan_power": 104, "water_box_mode": 230, "mop_mode": 300, "repeat": 2, "seq_type": 1}
    a.call("set_customize_clean_mode", [row])
    table = {t["segment"]: t for t in a.call("get_customize_clean_mode")}
    check((table[17], table[16]["repeat"], len(table)), (row, 1, 7))
    a.call("app_charge")
    a.until(100)
    a.call("set_clean_motor_mode", [{"fan_power": 106, "water_box_mode": 204, "mop_mode": 302}])
    a.call("app_segment_clean", [17])
    seen = a.until(6)
    check([n for n in seen if n > 6000], [6305, 6306], "vacuums, then mops")

    init = a.call("app_get_init_status")[0]
    check((init["local_info"]["featureset"], init["new_feature_info"] >> 33 & 1), (1, 1))
    old = Life("s5")
    check(old.call("app_get_init_status")[0]["local_info"]["featureset"], 0)
    check(old.call("get_room_mapping"), "unknown_method")
    check(old.call("app_segment_clean", [16]), "unknown_method")
    summary = old.call("get_clean_summary")
    check((len(summary), len(old.call("get_clean_record", [summary[3][0]])[0])), (4, 6))


def test_schedules():
    everything = {"fan_power": 103, "water_box_mode": 235, "mop_mode": 300, "repeat": 1, "segments": "17,18",
                  "clean_mop": 1, "map_index": 0}
    a = Life()
    cron = time.strftime("%M %H * * ", time.localtime(a.now + 120)) + "0,1,2,3,4,5,6"
    entry = lambda how: {"data": [["1792000000001", [cron, ["start_clean", how]]]], "need_retry": 1}  # noqa: E731
    for name in everything:
        refused(lambda: a.call("set_server_timer", entry({k: v for k, v in everything.items() if k != name})), -10005)
    check(a.call("set_server_timer", entry(everything)), ["ok"])
    check(a.call("get_server_timer"), [["1792000000001", "on", 0]])
    check(a.call("upd_server_timer", [["1792000000001", "off"]]), ["ok"])
    check(a.call("get_server_timer"), [["1792000000001", "off", 0]])
    a.wait(300)
    check(a.s["in_cleaning"], 0)
    a.call("upd_server_timer", [["1792000000001", "on"]])
    for method in ("get_timer", "set_timer", "upd_timer", "del_timer"):
        try:
            a.call(method, [["1", [cron, ["start_clean", {}]]]])
            check(method, "refused")
        except robots.RobotError as e:
            check((e.code, e.message), (-10005, "timer type error"))
    for _ in range(24 * 60):
        a.wait(60)
        if a.s["in_cleaning"]:
            break
    check((a.s["in_cleaning"], a.r.job.rooms, a.s["fan_power"]), (3, [17, 18], 103), "the schedule starts it")
    check(a.call("del_server_timer", ["1792000000001"]), ["ok"])
    refused(lambda: a.call("del_server_timer", ["1792000000001"]), -10005)
    check(a.call("get_server_timer"), [])

    a = Life("s5")
    once = time.strftime("%M %H %d %m *", time.localtime(a.now + 120))
    check(a.call("set_timer", [["1792000001", [once, ["start_clean", {"fan_power": 104}]]]]), ["ok"])
    check(a.call("get_timer"), [["1792000001", "on", [once, ["start_clean", {"fan_power": 104}]]]])
    a.wait(180)
    check((a.s["in_cleaning"], a.s["fan_power"], a.call("get_timer")[0][1]), (1, 104, "off"))
    check(a.call("upd_timer", ["1792000001", "on"]), ["ok"])
    check(a.call("del_timer", ["1792000001"]), ["ok"])
    refused(lambda: a.call("get_server_timer"), -10005)


def b64(value):
    return base64.b64encode(json.dumps(value).encode()).decode()


def test_camera():
    a = Life(pin="4711")
    right, wrong = hashlib.md5(b"4711").hexdigest(), hashlib.md5(b"1234").hexdigest()
    check(a.call("check_homesec_password", {"password": right}), ["ok"])
    refused(lambda: a.call("check_homesec_password", {"password": wrong}))
    refused(lambda: a.call("get_device_sdp"))
    check(a.call("get_turn_server"), {"url": "retry"})
    check(a.call("get_homesec_connect_status")["client_id"], "none")
    check(a.call("start_camera_preview", {"client_id": "one", "quality": "HD", "password": right}), ["ok"])
    refused(lambda: a.call("start_camera_preview", {"client_id": "two", "quality": "HD", "password": right}))
    check(a.call("get_homesec_connect_status")["client_id"], "one")
    check([a.call("get_turn_server") for _ in range(robots.TURN_RETRIES)], [{"url": "retry"}] * robots.TURN_RETRIES)
    turn = a.call("get_turn_server")
    check((turn["url"][:5], bool(turn["user"]), bool(turn["pwd"])), ("turn:", True, True))
    offer = ("v=0\r\no=- 1 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\nm=audio 9 UDP/TLS/RTP/SAVPF 111\r\na=mid:0\r\n"
             "m=video 9 UDP/TLS/RTP/SAVPF 96\r\na=mid:1\r\n")
    refused(lambda: a.call("send_sdp_to_robot", {"app_sdp": "not base64"}))
    check(a.call("send_sdp_to_robot", {"app_sdp": b64({"sdp": offer, "type": "offer"})}), ["ok"])
    check([a.call("get_device_sdp")["dev_sdp"] for _ in range(robots.SDP_RETRIES)], ["retry"] * robots.SDP_RETRIES)
    answer = json.loads(base64.b64decode(a.call("get_device_sdp")["dev_sdp"]))
    check((answer["type"], re.findall(r"m=(\w+)", answer["sdp"]), re.findall(r"a=mid:(\w+)", answer["sdp"])),
          ("answer", ["audio", "video"], ["0", "1"]))
    check(a.call("send_ice_to_robot", {"app_ice": b64({"candidate": "candidate:1", "sdpMid": "0",
                                                       "sdpMLineIndex": 0})}), ["ok"])
    check(a.call("get_device_ice")["dev_ice"], "retry")
    for text in a.call("get_device_ice")["dev_ice"]:
        check(json.loads(base64.b64decode(text))["candidate"].startswith("candidate:"))
    a.call("stop_camera_preview", {"client_id": "one"})
    check(a.call("get_homesec_connect_status")["client_id"], "none")
    check(Life("a38").call("get_turn_server"), "unknown_method")


# ---- The client: the web API, the broker, the home network ----------------------------------------------------------------

class App:
    """A client of the simulated cloud, as an app would be one."""

    def __init__(self, sim):
        self.sim = sim
        self.rriot = self.token = self.writer = None
        self.device = "0011223344"
        self.got = asyncio.Queue() if sim else None
        self.number = 10000
        self.seq = random.randrange(1000, 90000)

    # -- What the account's secrets make --

    def names(self):
        r = self.rriot
        md5 = lambda t: hashlib.md5(t.encode())  # noqa: E731
        return (md5(r["u"] + ":" + r["k"]).hexdigest()[2:10], md5(r["s"] + ":" + r["k"]).hexdigest()[16:],
                base64.b64encode(md5(r["k"]).digest()[8:14]).decode())

    def hawk(self, path, body=b"", nonce=None, ts=None):
        r = self.rriot
        nonce = nonce or "".join(random.choice("abcdefghijkmnpqrstuvwxyz") for _ in range(6))
        ts = str(ts or int(time.time()))
        text = [r["u"], r["s"], nonce, ts, hashlib.md5(path.encode()).hexdigest(), "",
                hashlib.md5(body).hexdigest() if body else ""]
        mac = base64.b64encode(hmac.digest(r["h"].encode(), ":".join(text).encode(), "sha256")).decode()
        return 'Hawk id="%s", s="%s", ts="%s", nonce="%s", mac="%s"' % (r["u"], r["s"], ts, nonce, mac)

    @staticmethod
    def password(text, k):
        return base64.b64encode(aes(modes.ECB(), (k[4:] + k[:4]).encode(), padded(text.encode()))).decode()

    @staticmethod
    def client_id(address, device):
        return base64.b64encode(hashlib.md5((address + device).encode()).digest()).decode()

    # -- HTTP --

    async def http(self, method, path, headers=None, body=b"", port=None):
        reader, writer = await asyncio.open_connection("127.0.0.1", port or self.sim.http)
        head = {"Host": "x", "Content-Length": str(len(body)), "Connection": "close", **(headers or {})}
        writer.write(("%s %s HTTP/1.1\r\n%s\r\n" % (method, path, "".join("%s: %s\r\n" % h for h in head.items())))
                     .encode() + body)
        raw = await asyncio.wait_for(reader.read(), 5)
        writer.close()
        if not raw:
            return None, None
        head, _, body = raw.partition(b"\r\n\r\n")
        try:
            return int(head.split()[1]), json.loads(body)
        except ValueError:
            return int(head.split()[1]), body

    async def account(self, method, path, form=None, **headers):
        """An unsigned request: (code, data)."""
        h = {"header_clientid": self.client_id("someone@example.com", self.device)}
        h.update((k.replace("_", "-"), v) for k, v in headers.items())
        body = urllib.parse.urlencode(form).encode() if form else b""
        if form:
            h["Content-Type"] = "application/x-www-form-urlencoded"
        _, o = await self.http(method, path, h, body)
        return o["code"], o["data"]

    async def signed(self, path, method="GET", body=None, auth=None):
        raw = json.dumps(body, separators=(",", ":")).encode() if body is not None else b""
        h = {"Authorization": auth or self.hawk(path, raw)}
        if raw:
            h["Content-Type"] = "application/json"
        status, o = await self.http(method, path, h, raw)
        return status, o

    async def sign_in(self, code=None, password=None, terms=(14, 0), k=None):
        s = "".join(random.choice("ABCDEFabcdef0123456789") for _ in range(16))
        key = (await self.account("POST", "/api/v3/key/sign?s=" + s))[1]["k"]
        form = {"email": "someone@example.com", "majorVersion": terms[0], "minorVersion": terms[1]}
        if code:
            form.update(country="DE", countryCode="49", code=code)
        else:
            form["password"] = self.password(password, key)
        c, data = await self.account("POST", "/api/v4/auth/email/login/" + ("code" if code else "pwd"), form,
                                     x_mercy_ks=s, x_mercy_k=k or key)
        if c == 200:
            self.token, self.rriot = data["token"], data["rriot"]
        return c

    # -- MQTT --

    async def packet(self, reader):
        head = (await reader.readexactly(1))[0]
        size = shift = 0
        while True:
            b = (await reader.readexactly(1))[0]
            size += (b & 127) << shift
            shift += 7
            if b < 128:
                return head, await reader.readexactly(size)

    def send(self, head, body):
        size, n = b"", len(body)
        while n > 127:
            size += bytes([n & 127 | 128])
            n >>= 7
        self.writer.write(bytes([head]) + size + bytes([n]) + body)

    @staticmethod
    def field(text):
        return len(text.encode()).to_bytes(2, "big") + text.encode()

    async def connect(self, user=None, password=None, topic=None, qos=1, name="selftest", version=4):
        """The CONNACK's code; then subscribed (self.suback) and listening."""
        reader, self.writer = await asyncio.open_connection("127.0.0.1", self.sim.mqtt)
        mine = self.names()
        self.send(0x10, self.field("MQTT") + bytes([version, 0xC2, 0, 30]) + self.field(name) +
                  self.field(user or mine[0]) + self.field(password or mine[1]))
        head, body = await self.packet(reader)
        check(head, 0x20)
        if body[1]:
            return body[1]
        base = "rr/m/o/%s/%s/" % (self.rriot["u"], mine[0])
        self.send(0x82, b"\0\7" + self.field(topic or base + "#") + bytes([qos]))
        head, body = await self.packet(reader)
        check((head, body[:2]), (0x90, b"\0\7"))
        self.suback = body[2]
        self.listening = asyncio.ensure_future(self._listen(reader))
        return 0

    async def _listen(self, reader):
        try:
            while True:
                head, body = await self.packet(reader)
                if head >> 4 == 3:
                    n = int.from_bytes(body[:2], "big")
                    topic, rest = body[2:2 + n].decode(), body[2 + n:]
                    if head >> 1 & 3:
                        self.send(0x40, rest[:2])
                        rest = rest[2:]
                    self.got.put_nowait((topic, rest))
                else:
                    self.got.put_nowait((head, body))
        except (asyncio.IncompleteReadError, ConnectionError):
            self.got.put_nowait((None, b""))

    def publish(self, unit, raw, qos=0, topic=None):
        topic = topic or "rr/m/i/%s/%s/%s" % (self.rriot["u"], self.names()[0], unit.duid)
        self.send(0x30 | qos << 1, self.field(topic) + (b"\0\x09" if qos else b"") + raw)

    # -- Requests --

    def body(self, method, params, ts, security=None):
        self.number += 1
        q = {"id": self.number, "method": method, "params": params}
        if security:
            q["security"] = {"endpoint": self.names()[2], "nonce": security.hex()}
        return json.dumps({"dps": {"101": json.dumps(q)}, "t": ts}).encode()

    def next_seq(self):
        self.seq += 1
        return self.seq

    async def hear(self, unit, wait=2.0):
        """The next frame from this robot: (protocol, seq, random, plain); None when nothing comes."""
        try:
            while True:
                topic, raw = await asyncio.wait_for(self.got.get(), wait)
                if isinstance(topic, str) and topic.endswith("/" + unit.duid):
                    protocol, seq, rnd, _, plain = Wire(unit.local_key).open(raw)
                    return protocol, seq, rnd, plain
        except asyncio.TimeoutError:
            return None

    async def answer(self, unit, number, wait=2.0):
        while True:
            heard = await self.hear(unit, wait)
            if not heard:
                return None
            if heard[0] == 102:
                dps = json.loads(heard[3])["dps"]
                if "102" in dps and json.loads(dps["102"])["id"] == number:
                    return json.loads(dps["102"])

    async def call(self, unit, method, params=(), qos=0, wait=2.0, security=None):
        ts = int(time.time())
        plain = self.body(method, list(params) if isinstance(params, tuple) else params, ts, security)
        self.publish(unit, Wire(unit.local_key).make(101, plain, self.next_seq(), random.randrange(99999), ts), qos)
        a = await self.answer(unit, self.number, wait)
        return a and a.get("result", a.get("error"))

    async def map(self, unit, method="get_map_v1", params=()):
        """(answer, map, protocols of the messages it came in)"""
        nonce = random.randbytes(16)
        said = await self.call(unit, method, params, security=nonce)
        if said != ["ok"]:
            return said, None, []
        parts, order, found = {}, [], None
        while found is None:
            heard = await self.hear(unit, 0.5)
            if not heard:
                return said, None, order
            protocol, seq, rnd, plain = heard
            if protocol not in (300, 301):
                continue
            order.append(protocol)
            mine = parts.setdefault(rnd, {})
            mine[seq] = plain
            if protocol == 301:
                mine["last"] = seq
            if "last" in mine:
                numbers = sorted(n for n in mine if n != "last")
                whole = b"".join(mine[n] for n in numbers)
                complete = numbers == list(range(numbers[0], mine["last"] + 1))
                if complete and whole[:8] == self.names()[2].encode() and \
                        int.from_bytes(whole[16:18], "little") == self.number:
                    found = whole
        return said, stripped(aes(modes.CBC(bytes(16)), nonce, found[24:], False)), order


class Home:
    """A connection to a robot on the home network."""

    def __init__(self, key, version="L01"):
        self.wire = Wire(key, version)
        self.seq = 100

    async def open(self, port, hello=True):
        self.reader, self.writer = await asyncio.open_connection("127.0.0.1", port)
        if hello:
            mine = random.randrange(10000, 32768)
            self.write(self.wire.make(0, None, 1, mine, int(time.time())))
            heard = await self.read()
            if not heard or heard[0] != 1:
                return heard
            check(heard[1], 1)
            self.wire.nonces = (mine, heard[2])
        return True

    def write(self, raw):
        self.writer.write(len(raw).to_bytes(4, "big") + raw)

    async def read(self, wait=1.0):
        """The next frame; None when nothing comes, False when the robot hangs up."""
        try:
            size = int.from_bytes(await asyncio.wait_for(self.reader.readexactly(4), wait), "big")
            return self.wire.open(await self.reader.readexactly(size))
        except asyncio.TimeoutError:
            return None
        except (asyncio.IncompleteReadError, ConnectionError):
            return False

    async def call(self, method, params=(), number=20000, more=None, wait=1.0, ts=None):
        self.seq += 1
        ts = ts or int(time.time())
        q = dict({"id": number, "method": method, "params": list(params)}, **(more or {}))
        self.write(self.wire.make(4, json.dumps({"dps": {"101": json.dumps(q)}, "t": ts}).encode(), self.seq,
                                  random.randrange(99999), ts))
        while True:
            heard = await self.read(wait)
            if not heard:
                return heard
            if heard[0] == 4:
                dps = json.loads(heard[4])["dps"]
                if "102" in dps and json.loads(dps["102"])["id"] == number:
                    a = json.loads(dps["102"])
                    return a.get("result", a.get("error"))


def options(*more):
    ports = ["--http-port", "0", "--mqtt-port", "0", "--control-port", "0", "--local-port", "0", "--host", "127.0.0.1"]
    return cloud.options(ports + list(more))


class Running:
    """A simulation, and an app that is signed in and connected."""

    def __init__(self, *more, connect=True):
        self.options, self.connect = options(*more), connect

    async def __aenter__(self):
        self.sim = cloud.Simulation(self.options)
        await self.sim.start()
        self.app = App(self.sim)
        if self.connect:
            check(await self.app.sign_in(password="simulated"), 200)
            check(await self.app.connect(), 0)
            check(self.app.suback, 1)
        return self.sim, self.app

    async def __aexit__(self, *_):
        await self.sim.stop()


def complaint(sim, words):
    """Whether the last thing it turned down was for this reason; then it is forgotten."""
    last = sim.rejected[-1]["why"] if sim.rejected else "nothing"
    sim.rejected.clear()
    if not check(words in last, True, "%r in %r" % (words, last)):
        failed.append("line %d" % sys._getframe(1).f_lineno)


async def test_web():
    async with Running(connect=False) as (sim, a):
        path = "/api/v1/getUrlByEmail?email=%s&needtwostepauth=false"
        code, data = await a.account("POST", path % "someone%40example.com")
        check((code, data["country"], data["countrycode"]), (200, "DE", "49"))
        check(data["url"], "http://127.0.0.1:%d" % sim.http)
        check((await a.account("POST", path % "nobody%40example.com"))[1]["country"], None)
        check((await a.account("POST", path % "nobody"))[0], 2003)
        check((await a.account("GET", path % "x%40example.com"))[0], 1001)
        complaint(sim, "GET instead of POST")

        send = {"type": "login", "email": "someone@example.com", "platform": ""}
        check(await a.sign_in(code="123456"), 2018, "no code was sent yet")
        check((await a.account("POST", "/api/v4/email/code/send", send))[0], 200)
        check(await a.sign_in(code="000000"), 2018)
        check(await a.sign_in(code="123456", terms=(13, 0)), 3006)
        check(await a.sign_in(code="123456", k="0123456789abcdef"), 1001)
        complaint(sim, "no pair")
        a.device = "another"
        check(await a.sign_in(code="123456"), 2018)
        complaint(sim, "another header_clientid")
        a.device = "0011223344"
        check(await a.sign_in(code="123456"), 200)
        check(await a.sign_in(code="123456"), 2018, "a code is good for once")
        check((await a.account("POST", "/api/v4/email/code/send", dict(send, email="no@example.com")))[0], 2008)
        del send["platform"]
        check((await a.account("POST", "/api/v4/email/code/send", send))[0], 1001)
        complaint(sim, "platform")
        check(await a.sign_in(password="wrong"), 2012)
        check(await a.sign_in(password="simulated"), 200)
        for name in "ushk":
            check(5 < len(a.rriot[name]) < 48)
        check((len(a.token) < 200, len(a.rriot["r"]["a"]) < 96, a.rriot["r"]["m"][:6]), (True, True, "ssl://"))

        code, data = await a.account("GET", "/api/v1/getHomeDetail", Authorization=a.token)
        home = data["rrHomeId"]
        check((await a.account("GET", "/api/v1/getHomeDetail", Authorization="wrong"))[0], 2010)
        complaint(sim, "token")
        for version in ("", "/v2", "/v3"):
            status, o = await a.signed("%s/user/homes/%d" % (version, home))
            check((status, o["success"]), (200, True))
        h = o["result"]
        check((len(h["devices"]), len(h["receivedDevices"])), (4, 1))
        products = {p["id"]: p for p in h["products"]}
        for d in h["devices"] + h["receivedDevices"]:
            check((len(d["duid"]) < 40, len(d["localKey"])), (True, 16))
            check(d["productId"] in products)
        check([d["pv"] for d in h["devices"]], ["1.0", "1.0", "1.0", "A01"])
        check(int(h["devices"][0]["newFeatureSet"], 16) >> 106 & 1, 1)
        check(int(h["devices"][0]["featureSet"]) >> 3 & 1, 1)
        names = {str(r["id"]): r["name"] for r in h["rooms"]}
        check([names[i] for _, i, _ in Life("a38").call("get_room_mapping")][:2], ["Living room", "Kitchen"])
        shared = h["receivedDevices"][0]["duid"]
        check((await a.signed("/user/deviceshare/query/%s/rooms" % shared))[1]["result"][0]["name"], "Living room")
        check(len((await a.signed("/user/homes/%d/rooms" % home))[1]["result"]), len(names))

        # Signatures: one mistake each.
        path = "/v2/user/homes/%d" % home
        now = int(time.time())
        a.rriot["h"], right = "wrong", a.rriot["h"]
        bad = a.hawk(path)
        a.rriot["h"] = right
        twice = a.hawk(path, nonce="twice1")
        check((await a.signed(path, auth=twice))[0], 200)
        for auth, why in ((bad, "signature is wrong"), (a.hawk(path + "x"), "signature is wrong"),
                          (a.hawk(path, b"x"), "signature is wrong"), (a.hawk(path, ts=now - 4000), "time"),
                          (a.hawk(path, ts=now + 4000), "time"), (twice, "used before"),
                          (a.hawk(path, nonce="abc"), "too short"), ("Bearer x", "no Hawk"),
                          (a.hawk(path).replace(a.rriot["u"], "x" * 22), "expired"),
                          (a.hawk(path).split(", mac")[0], "the signature has")):
            status, o = await a.signed(path, auth=auth)
            check((status, o["success"]), (401, False), why)
            complaint(sim, why)
        check((await a.signed("/user/homes/1"))[1]["success"], False)
        check((await a.signed("/user/nothing"))[1]["success"], False)
        complaint(sim, "no such request")

        # Troubles.
        for fault, want in (("too_many", 9002), ("other_region", 3030), ("no_account", 2008)):
            sim.set_fault(fault, "1")
            send["platform"] = ""
            check((await a.account("POST", "/api/v4/email/code/send", send))[0], want)
        check((await a.account("POST", "/api/v4/email/code/send", send))[0], 200, "each struck once")
        sim.set_fault("terms", "on")
        check([await a.sign_in(code="123456") for _ in range(2)], [3006, 3006])
        sim.set_fault("terms", "off")
        sim.set_fault("code_wrong", "1")
        check([await a.sign_in(code="123456") for _ in range(2)], [2018, 200])
        sim.set_fault("rest_down", "1")
        check((await a.signed(path))[0], 503)
        sim.expire()
        check((await a.signed(path))[0], 401)
        check((await a.account("GET", "/api/v1/getHomeDetail", Authorization=a.token))[0], 2010)
        check(await a.sign_in(password="simulated"), 200)
        check((await a.signed(path))[0], 200)


async def test_jobs():
    async with Running(connect=False) as (sim, a):
        await a.sign_in(password="simulated")
        top, old = sim.unit("top"), sim.unit("old")
        path = "/user/devices/%s/jobs" % top.duid
        jobs = (await a.signed(path))[1]["result"]
        check(len(jobs), 2)
        check([j["param"]["params"][0]["name"] for j in jobs], [t[0] for t in top.robot.timers])
        check([j["enabled"] for j in jobs], [t[1] == "on" for t in top.robot.timers])
        check((await a.signed("/user/devices/%s/jobs" % old.duid))[1]["result"], [])
        check(len(old.robot.call("get_timer")), 2)
        body = {"id": "", "cron": "0 9 ? * 1", "repeated": True, "enabled": True,
                "param": {"id": 1, "method": "server_scheduled_start", "params": [{"name": "1792000009999"}]}}
        status, o = await a.signed(path, "POST", body)
        number = o["result"]
        check((o["success"], isinstance(number, str), number.isdigit()), (True, True, True))
        del body["id"]
        body["enabled"] = False
        check((await a.signed(path + "/" + number, "PUT", body))[1]["result"], "done")
        jobs = (await a.signed(path))[1]["result"]
        check((len(jobs), jobs[-1]["enabled"], str(jobs[-1]["id"])), (3, False, number))
        # The signature covers the body, to the byte.
        raw = json.dumps(body).encode()
        status, _ = await a.http("PUT", path + "/" + number, {
            "Authorization": a.hawk(path + "/" + number, raw + b" "), "Content-Type": "application/json"}, raw)
        check(status, 401)
        complaint(sim, "signature is wrong")
        check((await a.signed(path, "POST", {"cron": "0 9 ? * 1"}))[1]["success"], False)
        complaint(sim, "lacks something")
        for fault, method, at in (("job_create", "POST", path), ("job_update", "PUT", path + "/" + number),
                                  ("job_delete", "DELETE", path + "/" + number), ("job_list", "GET", path)):
            sim.set_fault(fault, "1")
            o = (await a.signed(at, method, body if method in ("POST", "PUT") else None))[1]
            check((o["success"], o["code"]), (False, 500), fault)
            check(len(sim.jobs[top.duid]), 3)
        sim.set_fault("job_lost", "1")
        check(await a.signed(path, "POST", body), (None, None), "written, but no answer")
        check(len(sim.jobs[top.duid]), 4)
        check((await a.signed(path + "/" + number, "DELETE"))[1]["result"], "done")
        check((await a.signed(path + "/" + number, "DELETE"))[1]["success"], False, "it is gone")

        # Routines.
        scenes = (await a.signed("/user/scene/home/%d" % sim.home_id))[1]["result"]
        check(len(scenes), 4)
        items = json.loads(scenes[0]["param"])["action"]["items"]
        check((items[0]["entityId"], items[0]["type"]), (top.duid, "CMD"))
        check([s["id"] for s in (await a.signed("/user/scene/device/" + sim.unit("middle").duid))[1]["result"]],
              [503, 504])
        check((await a.signed("/user/scene/501/execute", "POST"))[1]["success"])
        await asyncio.sleep(0.05)
        check((top.robot.job.rooms, top.robot.fan), ([17, 18], 103))
        check((await a.signed("/user/scene/9/execute", "POST"))[1]["success"], False)


async def test_cloud():
    async with Running() as (sim, a):
        top, middle = sim.unit("top"), sim.unit("middle")
        for unit in (top, middle, sim.unit("old"), sim.unit("shared")):
            s = (await a.call(unit, "get_status"))[0]
            check(s["state"] in (8, 100))
        check(await a.call(top, "get_status", qos=1) is not None)
        check((await a.call(top, "set_child_lock_status", {"lock_status": 1})), ["ok"])
        check((await a.call(middle, "app_start_wash")), "unknown_method")
        check((await a.call(middle, "resume_segment_clean"))["code"], -10007)
        # It says by itself what changes.
        ts = int(time.time())
        a.publish(top, Wire(top.local_key).make(101, a.body("app_start", [], ts), 5, 5, ts))
        dps = {}
        while "121" not in dps:
            heard = await a.hear(top)
            if not check(heard is not None):
                break
            dps = json.loads(heard[3])["dps"]
        check(dps.get("121"), 23)

        # Requests with one mistake each: no answer, and the reason in the list.
        w = Wire(top.local_key)
        good = w.make(101, a.body("get_status", [], ts), 6, 6, ts)
        a.publish(top, good)
        check(await a.answer(top, a.number) is not None)
        late, early = ts - 4000, ts + 4000
        for raw, why in (
                (good, "came before"), (good[:-1] + bytes([good[-1] ^ 1]), "checksum"),
                (w.make(101, a.body("get_status", [], late), 7, 7, late), "time"),
                (w.make(101, a.body("get_status", [], early), 7, 7, early), "time"),
                (w.make(101, a.body("get_status", [], ts - 9), 7, 7, ts), "t is"),
                (Wire(middle.local_key).make(101, a.body("get_status", [], ts), 8, 8, ts), "padding"),
                (w.make(4, a.body("get_status", [], ts), 9, 9, ts), "protocol 4"),
                (Wire(top.local_key, "L01").make(101, a.body("get_status", [], ts), 9, 9, ts), "version L01"),
                (w.make(101, b'{"dps":{"101":{}},"t":%d}' % ts, 10, 10, ts), "can't be read"),
                (w.make(101, a.body("get_map_v1", [], ts), 11, 11, ts), "endpoint and nonce"),
                (b"1.0", "3 bytes")):
            a.publish(top, raw)
            check(await a.answer(top, a.number, 0.05), None, why)
            complaint(sim, why)
        a.publish(top, good, topic="rr/m/i/someone/else/" + top.duid)
        a.send(0xC0, b"")
        while (await a.got.get())[0] != 0xD0:
            pass
        complaint(sim, "not under")
        washer = sim.unit("washer")
        a.publish(washer, Wire(washer.local_key).make(101, a.body("get_status", [], ts), 12, 12, ts))
        check(await a.hear(washer, 0.05), None)
        complaint(sim, "another protocol")

        # Who may connect, and listen to what.
        b = App(sim)
        b.rriot = a.rriot
        check(await b.connect(user="wrong"), 4)
        complaint(sim, "user or the password")
        check(await b.connect(password="wrong"), 4)
        check(await b.connect(version=5), 1)
        sim.rejected.clear()
        for topic in ("#", "rr/m/o/#", "rr/m/o/other/x/#"):
            check((await b.connect(topic=topic, name="b"), b.suback), (0, 0x80), topic)
            complaint(sim, "subscribes")
        mine = "rr/m/o/%s/%s/" % (a.rriot["u"], a.names()[0])
        check((await b.connect(topic=mine + "+", name="b", qos=0), b.suback), (0, 0))
        check((await b.call(top, "get_sound_volume")), [60])
        # The same name again ends the first connection.
        check(await a.connect(), 0)
        while (await asyncio.wait_for(a.got.get(), 2))[0] is not None:
            pass
        check(await a.call(top, "get_sound_volume"), [60])


async def test_cloud_maps():
    async with Running("--map-part", "500") as (sim, a):
        top = sim.unit("top")
        said, blob, order = await a.map(top)
        check((said, len(order) > 2, order[-1], set(order[:-1])), (["ok"], True, 301, {300}))
        check(read_map(blob)["rooms"], 7)
        for fault in ("map_shuffled", "map_foreign"):
            sim.set_fault(fault, "1", "top")
            said, blob, order = await a.map(top)
            check(blob is not None and read_map(blob)["rooms"], 7, fault)
        sim.set_fault("map_retry", "2", "top")
        check([(await a.map(top))[0] for _ in range(3)], [["retry"], ["retry"], ["ok"]])
        while await a.hear(top, 0.05):
            pass
        sim.set_fault("map_lost", "1", "top")
        check((await a.map(top))[1], None)
        records = (await a.call(top, "get_clean_summary"))["records"]
        check(read_map((await a.map(top, "get_clean_record_map", {"start_time": records[0]}))[1])["rooms"], 7)
        middle = sim.unit("middle")
        old = (await a.call(middle, "get_clean_summary"))["records"][0]
        check((await a.map(middle, "get_clean_record_map", {"start_time": old}))[0]["code"], -10005)
        check((await a.map(middle, "get_clean_record_map", [old]))[0], ["ok"])
    async with Running() as (sim, a):
        said, blob, order = await a.map(sim.unit("old"))
        check((order, read_map(blob)["rooms"]), ([301], None))
        # Troubles of a robot.
        top = sim.unit("top")
        sim.set_fault("cloud_silent", "on", "top")
        check(await a.call(top, "get_status", wait=0.1), None)
        sim.set_fault("cloud_silent", "off", "top")
        for value, online in (("on", False), ("off", True)):
            sim.set_fault("offline", value, "top")
            protocol, _, _, plain = await a.hear(top)
            check((protocol, json.loads(plain)), (500, {"online": online}))
            check(await a.call(top, "get_status", wait=0.1) is not None, online)
        sim.set_fault("garbled", "1", "top")
        try:
            await a.call(top, "get_status")
            check("a garbled answer", "not to be taken")
        except AssertionError as e:
            check(str(e), "checksum")
        sim.set_fault("slow", "0.3", "top")
        check(await a.call(top, "get_status", wait=0.1), None)
        check(await a.answer(top, a.number) is not None)
        sim.set_fault("slow", "0", "top")
        sim.set_fault("locked", "1", "top")
        check((await a.call(top, "app_start"))["message"], "action locked")
        sim.set_fault("error", "8", "top")
        check((await a.call(top, "get_status"))[0]["state"], 12)
        sim.expire()
        while (await asyncio.wait_for(a.got.get(), 2))[0] is not None:
            pass
        check(await a.connect(), 5)
        sim.set_fault("mqtt_deaf", "1")
        check(await a.sign_in(password="simulated"), 200)
        check((await a.connect(), a.suback), (0, 0x80))
        sim.set_fault("mqtt_refuse", "1")
        check(await a.connect(), 5)
        check(await a.connect(), 0)


async def test_home():
    async with Running("--local", "top", "--map-part", "5000") as (sim, a):
        top = sim.unit("top")
        check((await a.call(top, "get_network_info"))["ip"], "127.0.0.1")
        check((await a.call(sim.unit("old"), "get_network_info"))["ip"].startswith("192.0.2."))
        h = Home(top.local_key)
        check(await h.open(top.local))
        check((await h.call("get_status"))[0]["state"], 100)
        h.write(h.wire.make(2, None, 7, 9, int(time.time())))
        check((await h.read())[:3], (3, 7, 9))
        # A change is told here as well.
        await a.call(top, "app_start")
        heard = await h.read()
        check((heard[0], json.loads(heard[4])["dps"].get("121")), (4, 23))
        # A map comes this way too when it is asked for.
        nonce = bytes(range(16))
        check(await h.call("get_map_v1", number=20001, more={"security": {"endpoint": "abcdefgh",
                                                                          "nonce": nonce.hex()}}), ["ok"])
        whole = b""
        while (heard := await h.read()) and heard[0] in (300, 301):
            whole += heard[4]
            if heard[0] == 301:
                break
        check((whole[:8], whole[16:18]), (b"abcdefgh", (20001).to_bytes(2, "little")))
        read_map(stripped(aes(modes.CBC(bytes(16)), nonce, whole[24:], False)))
        # One mistake each: it hangs up.
        now = int(time.time())
        text = a.body("get_status", [], now)
        for wrong, why in (("nonce", "authentication tag"), ("key", "authentication tag"), ("early", "before the hello"),
                           ("version", "protocol version 1.0"), ("sum", "checksum"), ("seq", "sequence number 1")):
            h = Home(top.local_key)
            check(await h.open(top.local, hello=wrong not in ("early", "seq")))
            if wrong == "nonce":
                h.wire.nonces = (h.wire.nonces[0], h.wire.nonces[1] ^ 1)
            wire = h.wire
            if wrong == "key":
                wire = Wire("x" * 16, "L01", h.wire.nonces)
            if wrong == "version":
                wire = Wire(top.local_key)
            raw = wire.make(4, text, 5, 5, now)
            if wrong == "sum":
                raw = raw[:-1] + bytes([raw[-1] ^ 1])
            if wrong == "seq":
                raw = wire.make(0, None, 2, 12345, now)
            h.write(raw)
            check(await h.read(), False, wrong)
            complaint(sim, why)
        old = Home(top.local_key, "1.0")
        check(await old.open(top.local), None, "a hello of the other version is ignored")
        sim.set_fault("local_silent", "on", "top")
        check(await Home(top.local_key).open(top.local), None)
        sim.set_fault("local_silent", "off", "top")
        sim.set_fault("local_closed", "1", "top")
        check(await Home(top.local_key).open(top.local), False)
        check(await Home(top.local_key).open(top.local))
        sim.set_fault("offline", "on", "top")
        check(await Home(top.local_key).open(top.local), False)

    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
        udp.bind(("127.0.0.1", 0))
        udp.setblocking(False)
        more = ("--protocol", "top=1.0", "--local", "old", "--local", "middle", "--local", "top",
                "--announce", "127.0.0.1:%d" % udp.getsockname()[1])
        async with Running(*more) as (sim, a):
            # Three on one port: the key tells which one is meant. This version needs no hello.
            check(len(sim.ports), 1)
            for key, model in (("old", "s5"), ("middle", "a38"), ("top", "a147")):
                u = sim.unit(key)
                for hello in (True, False):
                    h = Home(u.local_key, "1.0")
                    check(await h.open(u.local, hello))
                    check((await h.call("get_serial_number"))[0]["serial_number"], u.sn)
            # One time in 256 another robot's key opens a request to something
            # that ends as it should. Here at such a time, which soon comes.
            sim.o.clock = 0
            for ts in range(int(time.time()), int(time.time()) + 9999):
                h = Home(u.local_key, "1.0")
                h.write = lambda raw: made.append(raw)
                h.read = lambda wait: asyncio.sleep(0)
                made = []
                await h.call("get_serial_number", ts=ts)
                try:
                    cloud.unseal(cloud.frame_read(made[0]), sim.unit("old").local_key)
                    break
                except cloud.Refused:
                    pass
            h = Home(u.local_key, "1.0")
            check(await h.open(u.local, False))
            check((await h.call("get_serial_number", ts=ts) or [{}])[0].get("serial_number"), u.sn, "the wrong key fits by chance")
            L01 = Home(u.local_key)
            check(await L01.open(u.local), None, "ignores the newer hello, as the old ones do")
            L01.wire = Wire(u.local_key)
            check((await L01.call("get_serial_number"))[0]["serial_number"], u.sn, "on the same connection")
            await asyncio.sleep(0.05)
            raw = udp.recv(2000)
            check((raw[:3], zlib.crc32(raw[:-4])), (b"1.0", int.from_bytes(raw[-4:], "big")))
            said = json.loads(stripped(aes(modes.ECB(), b"qWKYcdQWrbm9hPqe", raw[11:-4], False)))
            check((said["duid"] in [sim.unit(k).duid for k in ("top", "middle", "old")], said["ip"]), (True, "127.0.0.1"))
    async with Running("--protocol", "middle=L01", "--local", "top", "--local", "middle", connect=False) as (sim, _):
        for key in ("top", "middle"):
            h = Home(sim.unit(key).local_key)
            check(await h.open(sim.unit(key).local))
            check((await h.call("get_serial_number"))[0]["serial_number"], sim.unit(key).sn)
        sim.set_fault("offline", "on", "middle")
        check(await h.read(), False, "the connection ends")
        h = Home(sim.unit("middle").local_key)
        await h.open(sim.unit("middle").local)
        check(await h.call("get_status"), False)
        check(len(sim.rejected), 0, "that is no mistake of the client")
    try:
        cloud.Simulation(options("--local", "top", "--local", "old"))
        check("two versions on one port", "refused")
    except ValueError:
        pass


async def test_control():
    async with Running("--fault", "map_retry=1:top", connect=False) as (sim, a):
        async def get(path):
            return (await a.http("GET", path, port=sim.control))[1]
        s = await get("/state")
        check(s["robots"]["top"]["faults"], {"map_retry": 1})
        check(s["robots"]["washer"]["protocol"], "A01")
        await get("/fault?offline=on&robot=middle")
        check(sim.unit("middle").faults, {"offline": -1})
        await get("/fault?offline=off")
        check(sim.unit("middle").faults, {})
        check((await get("/fault?nonsense=1"))["error"], "no fault 'nonsense'")
        check((await get("/call?robot=top&method=app_segment_clean&params=%5B17%5D")), {"result": ["ok"]})
        check((await get("/call?robot=top&method=app_start_wash"))["error"]["code"], -10007)
        check((await get("/state"))["robots"]["top"]["in_cleaning"], 3)
        await get("/speed?speed=3600")
        await asyncio.sleep(0.6)
        check((await get("/state"))["robots"]["top"]["clean_area"] > 5e6, True, "an hour a second")
        status, blob = await a.http("GET", "/map?robot=top", port=sim.control)
        check(read_map(blob)["rooms"], 7)
        await a.http("GET", "/user/homes/1")
        check([r["why"] for r in await get("/rejected?clear=1")], ["no Hawk signature"])
        check(await get("/rejected"), [])
        check(set(await get("/faults")), {"cloud", "robot"})
        # The usage statistics: a report is kept, one that tells too much isn't.
        check((await a.http("POST", "/usage/v1", body=b'{"schema": 1, "report": "first"}'))[0], 204)
        check((await a.http("POST", "/usage/v1", body=json.dumps({"schema": 1, "models": [sim.unit("top").duid]}).encode()))[0], 400)
        check(await get("/reports"), [{"schema": 1, "report": "first"}])
        check([r["where"] for r in await get("/rejected?clear=1")], ["usage statistics"])


def test_programs():
    # The web page's mock server has only the standard library.
    code = ("import sys; sys.modules['cryptography'] = None; sys.dont_write_bytecode = True; sys.path.insert(0, %r); "
            "import robot, rrmap; r = robot.Robot(); r.call('app_start'); print(len(r.map()) > 1000)" % str(HERE))
    out = subprocess.run([sys.executable, "-c", code], capture_output=True, text=True, timeout=20)
    check((out.stdout.strip(), out.stderr), ("True", ""))
    ports = ["--http-port", "0", "--mqtt-port", "0", "--control-port", "0", "--local-port", "0"]
    p = subprocess.Popen([sys.executable, str(HERE / "cloud.py"), *ports], stderr=subprocess.PIPE, text=True)
    try:
        first = p.stderr.readline()
        check("Web API" in first, True, first)
        p.send_signal(signal.SIGTERM)
        check(p.wait(5), 0)
    finally:
        p.kill()
        p.wait()
    check(list(HERE.glob("**/__pycache__")), [])


TESTS = [test_vectors, test_maps, test_clean, test_trouble, test_settings, test_schedules, test_camera, test_web,
         test_jobs, test_cloud, test_cloud_maps, test_home, test_control, test_programs]


def main():
    global verbose
    ap = argparse.ArgumentParser(description="Tests of the simulated robots and cloud.")
    ap.add_argument("-v", "--verbose", action="store_true", help="show the simulation's log")
    ap.add_argument("part", nargs="*", help="only these: " + ", ".join(t.__name__[5:] for t in TESTS))
    args = ap.parse_args()
    if not args.verbose:
        cloud.log = lambda *_: None
    begin = time.time()
    for test in TESTS:
        if args.part and test.__name__[5:] not in args.part:
            continue
        start, before = time.time(), len(failed)
        result = test()
        if asyncio.iscoroutine(result):
            asyncio.run(asyncio.wait_for(result, 30))
        print("%-4s %-12s %.1f s" % ("ok" if len(failed) == before else "BAD", test.__name__[5:], time.time() - start))
    print("%d checks, %d failed, %.1f s" % (passed + len(failed), len(failed), time.time() - begin))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
