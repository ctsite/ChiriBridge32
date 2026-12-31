#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The maker's cloud and a few robots, simulated, to test the bridge against (docs/testing.md).

    tools/sim/cloud.py [--speed 20] [--local top] [--fault map_retry=2:top] ...

Runs the web API, the MQTT broker, the cloud side of every robot and, for
those named with --local, their port on the home network. The account, its
robots and all keys are made up and the same at every start.

It is as strict as the real ones are said to be, because it is there to
find mistakes: signatures, tokens, nonces, times, checksums, topics. What
it turns down it logs with the reason, and lists on the control port:

    curl 'http://127.0.0.1:18081/rejected'
    curl 'http://127.0.0.1:18081/fault?offline=on&robot=top'

Needs the package "cryptography", which ESP-IDF's Python has.
"""

import argparse
import asyncio
import base64
import collections
import email.utils
import hashlib
import hmac
import json
import random
import signal
import socket
import struct
import sys
import time
import urllib.parse
import zlib
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import robot as robots  # noqa: E402
import rrmap  # noqa: E402

try:
    from cryptography.exceptions import InvalidTag
    from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
    from cryptography.hazmat.primitives.ciphers.aead import AESGCM
except ImportError:
    sys.exit('The Python package "cryptography" is missing; ESP-IDF\'s Python has it (tools/env.sh).')

# Assumed: how far a clock may be off is not published. --clock changes it, 0 checks no times.
CLOCK = 300
SILENCE = 60                     # s after which an L01 robot hangs up
CODE_LIFE = 300                  # s a sign-in code is good for. Assumed.
TERMS = (14, 0)                  # the version of the terms to agree to
FRAME_MAX = 65535                # bytes of an encrypted payload: its length has 16 bits
ANNOUNCE_PORT, ANNOUNCE_EVERY = 58866, 5

HELLO, HELLO_REPLY, PING, PING_REPLY, LOCAL = 0, 1, 2, 3, 4
REQUEST, REPLY, MAP_PART, MAP, ONLINE = 101, 102, 300, 301, 500

SALT = b"TXdfu$jyZ#TZHsg4"
ANNOUNCE_KEY = b"qWKYcdQWrbm9hPqe"


def log(text, *args):
    print(time.strftime("%H:%M:%S ") + (text % args if args else text), file=sys.stderr, flush=True)


# ---- Ciphers and frames -----------------------------------------------------------------------------

def md5(data):
    return hashlib.md5(data).digest()


def md5hex(text):
    return hashlib.md5(text.encode() if isinstance(text, str) else text).hexdigest()


def pad(data):
    n = 16 - len(data) % 16
    return data + bytes([n]) * n


def unpad(data):
    n = data[-1] if data else 0
    if not 1 <= n <= 16 or len(data) % 16 or data[-n:] != bytes([n]) * n:
        raise Refused("the padding is wrong: another key?")
    return data[:-n]


def _aes(mode, key, data, encrypt):
    c = Cipher(algorithms.AES(key), mode)
    c = c.encryptor() if encrypt else c.decryptor()
    return c.update(data) + c.finalize()


def ecb(key, data):
    return _aes(modes.ECB(), key, pad(data), True)


def ecb_open(key, data):
    if not data or len(data) % 16:
        raise Refused("the payload is no whole number of blocks")
    return unpad(_aes(modes.ECB(), key, data, False))


def cbc(key, data):
    return _aes(modes.CBC(bytes(16)), key, pad(data), True)


class Refused(Exception):
    """Something a real server or robot would not take, and why."""


def key_text(ts, local_key):
    digits = "%08x" % ts
    return "".join(digits[i] for i in (5, 6, 3, 7, 1, 2, 0, 4)).encode() + local_key.encode() + SALT


class Frame:
    def __init__(self, version, seq, rnd, ts, protocol, payload=None):
        self.version, self.seq, self.random, self.ts, self.protocol = version, seq, rnd, ts, protocol
        self.payload = payload   # as it was sent: encrypted. None for a header alone


def frame_read(raw):
    if len(raw) < 21:
        raise Refused("a frame of %d bytes" % len(raw))
    if zlib.crc32(raw[:-4]) != struct.unpack(">I", raw[-4:])[0]:
        raise Refused("the checksum is wrong")
    seq, rnd, ts, protocol = struct.unpack(">IIIH", raw[3:17])
    f = Frame(raw[:3].decode("latin-1"), seq, rnd, ts, protocol)
    if len(raw) > 21:
        if struct.unpack(">H", raw[17:19])[0] != len(raw) - 23:
            raise Refused("the length in the frame isn't its payload's")
        f.payload = raw[19:-4]
    return f


def frame_write(f, sealed=None):
    raw = f.version.encode() + struct.pack(">IIIH", f.seq, f.random, f.ts, f.protocol)
    if sealed is not None:
        if len(sealed) > FRAME_MAX:
            raise ValueError("%d bytes don't fit in a frame; use --map-part" % len(sealed))
        raw += struct.pack(">H", len(sealed)) + sealed
    elif f.protocol == HELLO_REPLY:
        return raw + bytes(4)  # as the real ones do
    return raw + struct.pack(">I", zlib.crc32(raw))


def _gcm(f, local_key, nonces):
    key = hashlib.sha256(key_text(f.ts, local_key)).digest()
    iv = hashlib.sha256(struct.pack(">III", f.seq, f.random, f.ts)).digest()[:12]
    return AESGCM(key), iv, struct.pack(">IIIII", f.seq, *nonces, f.random, f.ts)


def seal(f, local_key, plain, nonces=None):
    """The whole frame around `plain`. nonces are those of the hello and its reply, for L01."""
    if f.version == "L01":
        gcm, iv, aad = _gcm(f, local_key, nonces)
        return frame_write(f, gcm.encrypt(iv, plain, aad))
    return frame_write(f, ecb(md5(key_text(f.ts, local_key)), plain))


def unseal(f, local_key, nonces=None):
    if f.version == "L01":
        gcm, iv, aad = _gcm(f, local_key, nonces)
        try:
            return gcm.decrypt(iv, f.payload, aad)
        except InvalidTag:
            raise Refused("the authentication tag is wrong: another key, or not this connection's nonces") from None
    return ecb_open(md5(key_text(f.ts, local_key)), f.payload)


# ---- What is in the account --------------------------------------------------------------------------

def made_up(what, n, abc="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789"):
    """Text that is the same at every start and nobody's."""
    r = random.Random("simulated " + what)
    return "".join(r.choice(abc) for _ in range(n))


class Unit:
    """A device of the account."""

    def __init__(self, key, name, model, product, pv="1.0", version="1.0", shared=False):
        self.key, self.name, self.model, self.product = key, name, model, product
        self.pv, self.version, self.shared = pv, version, shared
        self.duid = made_up("duid " + key, 22)
        self.local_key = made_up("key " + key, 16)
        self.sn = "SIM" + made_up("sn " + key, 12, "0123456789")
        self.robot = None
        self.local = None        # the port it has on the home network
        self.sessions = set()
        self.seen = collections.OrderedDict()  # (seq, random, ts) of requests it got
        self.said = None         # what it last reported by itself
        self.faults = {}
        self.seq = random.randrange(100000, 900000)
        self.busy = set()        # answers under way

    def next_seq(self, n=1):
        self.seq += n
        return self.seq - n + 1


CATEGORY = "robot.vacuum.cleaner"
SCHEMA = [(120, "error_code", "ro"), (121, "state", "ro"), (122, "battery", "ro"), (123, "fan_power", "rw"),
          (124, "water_box_mode", "rw"), (125, "main_brush_life", "rw"), (126, "side_brush_life", "rw"),
          (127, "filter_life", "rw"), (130, "task_complete", "ro"), (133, "charge_status", "ro"),
          (134, "drying_status", "ro")]

# What can be switched while it runs. Those of the first two kinds are on, off or a number of times.
CLOUD_FAULTS = {
    "code_wrong": "every sign-in code is refused (2018)",
    "too_many": "no code is sent: too many requests (9002)",
    "no_account": "the account isn't known (2008)",
    "terms": "the terms have to be agreed to again (3006)",
    "other_region": "no code is sent: the account lives elsewhere (3030)",
    "rest_down": "the web API answers HTTP 503",
    "rest_silent": "the web API takes requests and says nothing",
    "home_fails": "the list of robots fails",
    "routine_fails": "a routine isn't run",
    "job_list": "the schedules' records can't be read",
    "job_create": "a new record isn't saved",
    "job_update": "a record isn't changed",
    "job_delete": "a record isn't removed",
    "job_lost": "a record is written, and the connection ends without an answer",
    "mqtt_refuse": "the broker refuses to sign in",
    "mqtt_deaf": "the broker refuses subscriptions",
}
ROBOT_FAULTS = {
    "offline": "it is off: no answer on any way",
    "local_silent": "it takes connections on the home network and says nothing",
    "local_closed": "it hangs up on the home network",
    "cloud_silent": "it gives no answer through the cloud",
    "map_retry": 'a map request is answered with "retry"',
    "map_lost": "one part of a map is missing (the whole map when it is in one)",
    "map_shuffled": "the parts of a map come in another order",
    "map_foreign": "another client's map comes in between",
    "garbled": "an answer has a wrong checksum",
    "locked": '"action locked" to a command that sets it in motion',
}
ROBOT_VALUES = {
    "slow": "it takes this many seconds for an answer",
    "error": "error_code, 0 to clear it",
    "dock_error": "dock_error_status",
    "battery": "%",
    "clean_water": "1: the tank is empty", "dirty_water": "1: full", "dust_bag": "1: full", "fluid": "1: empty",
}


class Simulation:
    def __init__(self, options):
        o = self.o = options
        self.reports = []  # of the usage statistics
        self.rejected = collections.deque(maxlen=200)
        self.faults = {}
        self.generation = 0
        self.keys = {}           # s of a sign-in: (k, when)
        self.code_for = None     # (client id, when) the code went to
        self.nonces = collections.OrderedDict()
        self.clients = {}        # MQTT: client id: Client
        self.servers, self.tasks = [], []
        self.units = collections.OrderedDict()
        self._add(Unit("top", "Dusty", "a147", "product-top", version="L01"), "a147")
        self._add(Unit("middle", "Crumb", "a38", "product-middle"), "a38")
        self._add(Unit("old", "Grandpa", "s5", "product-old"), "s5")
        self._add(Unit("shared", "Neighbour's helper", "a38", "product-middle", shared=True), "a38")
        self._add(Unit("washer", "Floor washer", "a56", "product-washer", pv="A01"), None)
        for text in o.protocol:
            key, _, version = text.partition("=")
            if version not in ("1.0", "L01"):
                raise ValueError("--protocol wants NAME=1.0 or NAME=L01")
            self.unit(key).version = version
        self._places()
        self._schedules()
        self.home_id = 1234567
        self.scenes = self._scenes()
        self._secrets()
        for text in o.fault:
            what, _, key = text.partition(":")
            name, _, value = what.partition("=")
            self.set_fault(name, value or "on", key or None)

    def _add(self, unit, model):
        if model:
            codes = "old" if model == "s5" and self.o.old_suction else "new"
            unit.robot = robots.Robot(model, unit.name, self.o.speed, seed="simulated " + unit.key, fan_codes=codes,
                                      pin=self.o.pin)
            unit.robot.serial = unit.sn
        self.units[unit.key] = unit

    def unit(self, key):
        if key not in self.units:
            raise ValueError("no robot %r; there are %s" % (key, ", ".join(self.units)))
        return self.units[key]

    def _places(self):
        """Which robots are on the home network, on which port, and what address they say they have."""
        self.ports = {}
        for i, unit in enumerate(self.units.values()):
            if unit.robot:
                # An address nobody has: a client that tries it has to go through the cloud.
                unit.robot.ip = "192.0.2.%d" % (10 + i)
        for text in self.o.local:
            if text == "none":
                continue
            key, port, address = (text.split(":") + ["", ""])[:3]
            unit = self.unit(key)
            if not unit.robot:
                raise ValueError("%s has nothing on the home network" % key)
            port = int(port) if port else self.o.local_port
            unit.robot.ip = address or self.o.robot_address or self.o.host
            here = self.ports.setdefault(port, [])
            if here and here[0].version != unit.version:
                raise ValueError("robots on one port must speak the same protocol: a hello doesn't say whom it is for")
            here.append(unit)

    def _secrets(self):
        """New ones make every earlier sign-in invalid."""
        g = " %d" % self.generation if self.generation else ""
        self.token = "rr" + made_up("token" + g, 14, "0123456789abcdef") + ":" + made_up("token2" + g, 70) + "=="
        self.u, self.s = made_up("u", 22), made_up("s" + g, 6)
        self.h, self.k = made_up("h" + g, 10), made_up("k" + g, 8)
        self.mqtt_user = md5hex(self.u + ":" + self.k)[2:10]
        self.mqtt_password = md5hex(self.s + ":" + self.k)[16:]

    def expire(self):
        """The account signed out everywhere, as after a changed password."""
        self.generation += 1
        self._secrets()
        self.drop("the account's sign-in ended")

    def drop(self, why):
        for c in list(self.clients.values()):
            log("mqtt: %s: %s", c.id, why)
            c.close()

    # ---- Faults and complaints ----

    def reject(self, where, why):
        self.rejected.append({"time": round(time.time(), 1), "where": where, "why": str(why)})
        log("REJECTED %s: %s", where, why)

    def set_fault(self, name, value, key=None):
        units = [self.unit(key)] if key else [u for u in self.units.values() if u.robot]
        if name in ROBOT_VALUES:
            for u in units:
                if not u.robot:
                    raise ValueError("%s is no robot" % u.key)
                if name == "slow":
                    u.faults["slow"] = float(value)
                else:
                    u.robot.set_fault(name, {"on": 1, "off": 0}.get(value) if value in ("on", "off") else int(value))
            return
        if name not in CLOUD_FAULTS and name not in ROBOT_FAULTS:
            raise ValueError("no fault %r" % name)
        n = {"on": -1, "off": 0}.get(value)
        n = int(value) if n is None else n
        for where in [self.faults] if name in CLOUD_FAULTS else [u.faults for u in units]:
            where[name] = n
            if not n:
                del where[name]
        if name == "offline":
            for u in units:
                for s in list(u.sessions):
                    s.close()
                self.publish(u, ONLINE, json.dumps({"online": not n}).encode())

    def hit(self, name, unit=None):
        """Whether this trouble strikes now; one that was set for a number of times is used up."""
        faults = unit.faults if unit else self.faults
        n = faults.get(name, 0)
        if n > 0:
            faults[name] = n - 1
            if n == 1:
                del faults[name]
        return n != 0

    def on_time(self, ts):
        return not self.o.clock or abs(time.time() - ts) <= self.o.clock

    # ---- The account's data ----

    def _schedules(self):
        """Two for each robot of the family. Newer ones have a record of each in the cloud."""
        self.jobs = {u.duid: [] for u in self.units.values()}
        self.next_job = 42001
        plans = (("30 9 * * 1,3,5", "17,19", "on"), ("0 14 * * 0,6", "0", "off"))
        for u in self.units.values():
            if not u.robot or u.shared:
                continue
            newer = "new" in u.robot.can
            for i, (cron, rooms, on) in enumerate(plans):
                name = str((1792000000000 if newer else 1792000000) + 1000 * i + len(self.jobs))
                how = {"repeat": 1, "water_box_mode": u.robot.water, "fan_power": 102, "mop_mode": 300,
                       "segments": rooms if "rooms" in u.robot.can else "0", "clean_mop": 1, "map_index": -1}
                if rooms != "0" and newer:
                    how["map_index"] = 0
                if not newer:
                    how = {"fan_power": u.robot.fan}
                u.robot.timers.append([name, on, [cron, ["start_clean", how]]])
                if newer:
                    m, h, _, _, days = cron.split()
                    self.jobs[u.duid].append({
                        "id": self.next_job, "cron": "%s %s ? * %s" % (m, h, days), "repeated": True,
                        "enabled": on == "on", "param": {"id": 1, "method": "server_scheduled_start",
                                                         "params": [dict(how, name=name)]}})
                    self.next_job += 1

    def _scenes(self):
        def scene(n, name, *steps, enabled=True):
            items = [{"id": i, "type": "CMD", "name": "", "entityId": self.units[key].duid,
                      "param": json.dumps({"id": i, "method": method, "params": params}), "finishDpIds": [130]}
                     for i, (key, method, params) in enumerate(steps, 1)]
            return {"id": n, "name": name, "enabled": enabled, "type": "WORKFLOW", "extra": None,
                    "param": json.dumps({"triggers": [], "action": {"type": "S", "items": items}, "matchType": "NONE",
                                         "tagId": "0"})}
        how = {"fan_power": 103, "water_box_mode": 235, "mop_mode": 300, "repeat": 1, "source": 101}
        dry = {"fan_power": 104, "water_box_mode": 200, "mop_mode": 300, "repeat": 1, "source": 101}
        rooms = {"tid": "1790000000000", "segs": [{"sid": 17}, {"sid": 18}], "map_flag": 0}
        return [
            scene(501, "After dinner", ("top", "do_scenes_segments", {"data": [dict(how, **rooms)], "source": 101})),
            scene(502, "Vacuum, then mop", ("top", "do_scenes_app_start", [dry]),
                  ("top", "do_scenes_app_start", [dict(how, fan_power=105)])),
            scene(503, "Everyone out", ("top", "do_scenes_app_start", [dry]),
                  ("middle", "do_scenes_app_start", [dict(dry, fan_power=102)])),
            scene(504, "Not any more", ("middle", "do_scenes_app_start", [dry]), enabled=False),
        ]

    def home(self):
        products, devices, received = {}, [], []
        for u in self.units.values():
            wet = u.robot is None
            products[u.product] = {
                "id": u.product, "name": u.robot.spec.title if u.robot else "Dyad Air", "code": u.model,
                "model": ("roborock.wetdryvac." if wet else "roborock.vacuum.") + u.model, "iconUrl": None,
                "attribute": None, "capability": 0, "category": "roborock.wetdryvac" if wet else CATEGORY,
                "schema": [{"id": str(n), "name": code, "code": code, "mode": mode, "type": "ENUM", "property": None}
                           for n, code, mode in ([] if wet else SCHEMA)]}
            d = {"duid": u.duid, "name": u.name, "attribute": None, "activeTime": 1735732800, "localKey": u.local_key,
                 "runtimeEnv": None, "timeZoneId": "Europe/Berlin", "iconUrl": "", "productId": u.product, "lon": None,
                 "lat": None, "share": u.shared, "shareTime": 1738411200 if u.shared else None,
                 "online": not u.faults.get("offline"), "pv": u.pv, "roomId": None, "tuyaUuid": None,
                 "tuyaMigrated": False, "extra": "{}", "sn": u.sn, "silentOtaSwitch": True}
            if u.robot:
                spec = u.robot.spec
                d.update(fv=spec.firmware, featureSet=str(spec.features), newFeatureSet=spec.more.zfill(16).upper(),
                         deviceStatus=u.robot.dps())
            else:
                d.update(fv="01.12.34", featureSet="0", newFeatureSet="0",
                         deviceStatus={"10001": "{}", "201": 6, "209": 88})
            (received if u.shared else devices).append(d)
        rooms = [{"id": int(r.iot_id), "name": r.name} for f in rrmap.FLOORS for r in f.rooms.values()]
        return {"id": self.home_id, "name": "Simulated home", "lon": None, "lat": None, "geoName": None,
                "products": list(products.values()), "devices": devices, "receivedDevices": received, "rooms": rooms}

    # ---- Start and end ----

    async def start(self):
        o = self.o
        self.http = await self._serve(self._http_api, o.http_port)
        self.mqtt = await self._serve(self._mqtt, o.mqtt_port)
        self.control = await self._serve(self._http_control, o.control_port)
        for port, units in list(self.ports.items()):
            got = await self._serve(lambda r, w, units=units: self._local(units, r, w), port)
            for u in units:
                u.local = got
        # What the sign-in answer says; behind QEMU's network this computer has another address.
        self.api_url = "http://%s:%d" % (o.host, o.public_http_port or self.http)
        self.mqtt_url = "ssl://%s:%d" % (o.host, o.public_mqtt_port or self.mqtt)
        self.tasks.append(asyncio.ensure_future(self._live()))
        if o.announce:
            self.tasks.append(asyncio.ensure_future(self._announce()))

    async def _serve(self, handler, port):
        async def run(reader, writer):
            try:
                await handler(reader, writer)
            except (ConnectionError, asyncio.IncompleteReadError, asyncio.LimitOverrunError, asyncio.TimeoutError):
                pass
            except asyncio.CancelledError:
                pass  # the end of the simulation
            finally:
                writer.close()
        server = await asyncio.start_server(run, self.o.bind, port, limit=1 << 20)
        self.servers.append(server)
        return server.sockets[0].getsockname()[1]

    async def stop(self):
        for t in self.tasks:
            t.cancel()
        for s in self.servers:
            s.close()
        for c in list(self.clients.values()):
            c.close()
        for u in self.units.values():
            for s in list(u.sessions):
                s.close()
            for t in list(u.busy):
                t.cancel()
        await asyncio.gather(*self.tasks, return_exceptions=True)

    async def _live(self):
        """Time passes for the robots, and they tell what changed."""
        while True:
            for u in self.units.values():
                if u.robot:
                    u.robot.tick()
                    self.tell(u)
            await asyncio.sleep(0.5)

    def tell(self, unit):
        """What a robot reports by itself: only what is new."""
        now = unit.robot.dps()
        new = {k: v for k, v in now.items() if unit.said and unit.said.get(k) != v}
        unit.said = now
        if new and not unit.faults.get("offline"):
            text = json.dumps({"dps": new, "t": int(time.time())}, separators=(",", ":")).encode()
            self.publish(unit, REPLY, text)
            for s in list(unit.sessions):
                s.send(LOCAL, text)

    async def _announce(self):
        """The packets by which robots make themselves known on the home network."""
        host, _, port = self.o.announce.partition(":")
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
            s.setblocking(False)
            while True:
                for u in self.units.values():
                    if u.local and not u.faults.get("offline"):
                        text = json.dumps({"duid": u.duid, "ip": u.robot.ip}, separators=(",", ":")).encode()
                        try:
                            s.sendto(announcement(text, u.version if self.o.announce_l01 else "1.0", u.next_seq()),
                                     (host, int(port or ANNOUNCE_PORT)))
                        except OSError as e:
                            log("announcement: %s", e)
                await asyncio.sleep(ANNOUNCE_EVERY)

    # ---- The web API --------------------------------------------------------------------------------

    async def _http(self, reader, writer, handler, name):
        """HTTP/1.1, as much as a client of an API needs."""
        while True:
            head = (await reader.readuntil(b"\r\n\r\n")).decode("latin-1")
            first, *lines = head.split("\r\n")
            try:
                method, target, version = first.split(" ")
                headers = {k.strip().lower(): v.strip() for k, _, v in (line.partition(":") for line in lines if line)}
                size = int(headers.get("content-length", "0"))
                if not version.startswith("HTTP/1.") or not 0 <= size <= 1 << 20 or "transfer-encoding" in headers:
                    raise ValueError
            except ValueError:
                self.reject(name, "not a request: %r" % first[:80])
                return
            body = await reader.readexactly(size)
            path, _, query = target.partition("?")
            status, out = handler(Request(method, path, query, headers, body))
            if asyncio.iscoroutine(out):
                out = await out
            if status is None:
                return  # the connection ends without an answer
            data = out if isinstance(out, bytes) else json.dumps(out).encode()
            close = headers.get("connection", "").lower() == "close" or version == "HTTP/1.0"
            reason = {200: "OK", 204: "No Content", 400: "Bad Request", 401: "Unauthorized", 404: "Not Found",
                      405: "Method Not Allowed", 503: "Service Unavailable"}.get(status, "Error")
            writer.write(("HTTP/1.1 %d %s\r\nDate: %s\r\nContent-Type: application/json;charset=UTF-8\r\n"
                          "Content-Length: %d\r\nConnection: %s\r\n\r\n" % (
                              status, reason, email.utils.formatdate(usegmt=True), len(data),
                              "close" if close else "keep-alive")).encode() + data)
            await writer.drain()
            if close:
                return

    def _usage(self, q):
        """The relay of the usage statistics, which only exists here: it keeps what a bridge sends."""
        try:
            report = json.loads(q.body) if q.method == "POST" else None
            if not isinstance(report, dict) or report.get("schema") != 1:
                raise Refused("no report")
            for u in self.units.values():
                for what in (u.duid, u.name, u.sn, u.local_key):
                    if what and str(what) in q.body.decode():
                        raise Refused("it tells something of %s that is nobody's business" % u.key)
        except (ValueError, Refused) as e:
            self.reject("usage statistics", e)
            return 400, {}
        self.reports.append(report)
        log("usage statistics: a %s report", report.get("report"))
        return 204, b""

    async def _http_api(self, reader, writer):
        await self._http(reader, writer, self._api, "web API")

    def _api(self, q):
        """(HTTP status, answer) of a request to the web API."""
        if q.path == "/usage/v1":
            return self._usage(q)
        if self.hit("rest_silent"):
            async def never():
                await asyncio.sleep(3600)
            return None, never()
        if self.hit("rest_down"):
            return 503, b"<html>503 Service Temporarily Unavailable</html>"
        route = ACCOUNT_API.get(q.path)
        try:
            if route:
                method, handler = route
                if q.method != method:
                    raise Refused("%s instead of %s" % (q.method, method))
                out = getattr(self, handler)(q)
                code, data = out if isinstance(out, tuple) else (200, out)
                if code != 200:
                    log("web API: %s: %d", q.path, code)
                return 200, {"code": code, "msg": MESSAGES.get(code, "error"), "data": data}
            self._signature(q)
        except Refused as e:
            self.reject("web API %s %s" % (q.method, q.path), e)
            if q.path == "/api/v1/getHomeDetail":
                return 200, {"code": 2010, "msg": "invalid token", "data": None}
            if route:
                return 200, {"code": 1001, "msg": "parameter error", "data": None}
            return 401, {"api": None, "code": 401, "msg": "Unauthorized", "result": None, "status": "error",
                         "success": False}
        try:
            result = self._signed(q)
        except Refused as e:
            self.reject("web API %s %s" % (q.method, q.path), e)
            return 200, {"api": None, "code": 400, "msg": str(e), "result": None, "status": "error", "success": False}
        except Fault as e:
            if e.code is None:
                return None, None
            return 200, {"api": None, "code": e.code, "msg": str(e), "result": None, "status": "error",
                         "success": False}
        return 200, {"api": None, "code": 200, "result": result, "status": "ok", "success": True}

    # -- Signing in: nothing here is signed --

    def _client(self, q):
        client = q.headers.get("header_clientid", "")
        try:
            if len(base64.b64decode(client, validate=True)) != 16:
                raise ValueError
        except ValueError:
            raise Refused("header_clientid is no MD5 in base64") from None
        return client

    def _account(self, address):
        if "@" not in address:
            return 2003
        if address.lower() != self.o.email.lower() or self.hit("no_account"):
            return 2008
        return 0

    def _region(self, q):
        p = q.params()
        if "email" not in p or p.get("needtwostepauth") not in ("false", "true"):
            raise Refused("email or needtwostepauth is missing")
        wrong = self._account(p["email"])
        if wrong == 2003:
            return 2003, None
        if wrong:  # known nowhere: an answer without a country
            return {"url": self.api_url, "country": None, "countrycode": None}
        return {"url": self.api_url, "country": "DE", "countrycode": "49"}

    def _send_code(self, q):
        client, form = self._client(q), q.form()
        if form.get("type") != "login" or "platform" not in form or "email" not in form:
            raise Refused("type, platform or email is missing")
        wrong = self._account(form["email"])
        if wrong:
            return wrong, None
        for fault, code in (("too_many", 9002), ("other_region", 3030)):
            if self.hit(fault):
                return code, None
        self.code_for = (client, time.time())
        log("The sign-in code is %s", self.o.code)
        return None

    def _sign_key(self, q):
        s = q.params().get("s", "")
        self._client(q)
        if len(s) != 16 or not s.isalnum():
            raise Refused("s must be 16 letters and digits")
        k = "%016x" % random.getrandbits(64)
        self.keys[s] = (k, time.time())
        return {"k": k}

    def _terms(self, q):
        if not q.params().get("country"):
            raise Refused("country is missing")
        return {"userAgreement": {"language": "en", "country": "DE"}, "majorVersion": TERMS[0],
                "minorVersion": TERMS[1]}

    def _sign_in(self, q, wanted):
        client, form = self._client(q), q.form()
        k, when = self.keys.pop(q.headers.get("x-mercy-ks", ""), (None, 0))
        if k is None or q.headers.get("x-mercy-k") != k or time.time() - when > CODE_LIFE:
            raise Refused("x-mercy-ks and x-mercy-k are no pair of /api/v3/key/sign, or used twice")
        missing = [name for name in wanted if not form.get(name)]
        if missing:
            raise Refused("%s missing" % ", ".join(missing))
        wrong = self._account(form["email"])
        if wrong:
            return client, form, k, wrong
        if self.hit("terms") or (form["majorVersion"], form["minorVersion"]) != tuple(map(str, TERMS)):
            return client, form, k, 3006
        return client, form, k, 0

    def _with_code(self, q):
        client, form, _, wrong = self._sign_in(
            q, ("country", "countryCode", "email", "code", "majorVersion", "minorVersion"))
        if wrong:
            return wrong, None
        sent_to, when = self.code_for or (None, 0)
        if self.hit("code_wrong") or form["code"] != self.o.code or time.time() - when > CODE_LIFE:
            return 2018, None
        if sent_to != client:
            self.reject("web API " + q.path, "the code was sent to another header_clientid")
            return 2018, None
        self.code_for = None
        return self._signed_in()

    def _with_password(self, q):
        _, form, k, wrong = self._sign_in(q, ("email", "password", "majorVersion", "minorVersion"))
        if wrong:
            return wrong, None
        try:
            given = ecb_open((k[4:] + k[:4]).encode(), base64.b64decode(form["password"], validate=True)).decode()
        except (Refused, ValueError):
            raise Refused("the password isn't encrypted with this sign-in's key") from None
        return self._signed_in() if given == self.o.password else (2012, None)

    def _signed_in(self):
        log("Signed in as %s", self.o.email)
        return {"uid": 1000001, "tokentype": "", "token": self.token, "rruid": "rr" + made_up("rruid", 14),
                "region": "eu", "countrycode": "49", "country": "DE", "nickname": "Simulated", "tuyaDeviceState": 2,
                "avatarurl": "", "rriot": {
                    "u": self.u, "s": self.s, "h": self.h, "k": self.k,
                    "r": {"r": "EU", "a": self.api_url, "m": self.mqtt_url, "l": self.api_url}}}

    def _home_detail(self, q):
        self._client(q)
        if not hmac.compare_digest(q.headers.get("authorization", ""), self.token):
            raise Refused("the token is not this account's, or expired")
        return {"id": 7654321, "name": "Simulated home", "tuyaHomeId": 0, "rrHomeId": self.home_id}

    # -- The rest: signed, "Hawk" --

    def _signature(self, q):
        kind, _, rest = q.headers.get("authorization", "").partition(" ")
        if kind != "Hawk":
            raise Refused("no Hawk signature")
        given = {}
        for part in rest.split(","):
            name, eq, value = part.strip().partition("=")
            if not eq or len(value) < 2 or value[0] != '"' or value[-1] != '"':
                raise Refused("the signature can't be read at %r" % part)
            given[name] = value[1:-1]
        if set(given) != {"id", "s", "ts", "nonce", "mac"}:
            raise Refused("the signature has %s" % ", ".join(sorted(given)))
        if given["id"] != self.u or given["s"] != self.s:
            raise Refused("the sign-in is not this account's, or expired")
        if not given["ts"].isdigit() or not self.on_time(int(given["ts"])):
            raise Refused("the signature's time %s is off" % given["ts"])
        query = "&".join("%s=%s" % p for p in sorted(urllib.parse.parse_qsl(q.query, keep_blank_values=True)))
        body = q.body
        if q.headers.get("content-type", "").startswith("application/x-www-form-urlencoded"):
            body = "&".join("%s=%s" % p for p in sorted(q.form().items())).encode()
        text = ":".join((given["id"], given["s"], given["nonce"], given["ts"], md5hex(q.path),
                         md5hex(query) if query else "", md5hex(body) if body else ""))
        mac = base64.b64encode(hmac.new(self.h.encode(), text.encode(), hashlib.sha256).digest()).decode()
        if not hmac.compare_digest(mac, given["mac"]):
            raise Refused("the signature is wrong")
        if len(given["nonce"]) < 6 or given["nonce"] in self.nonces:
            raise Refused("the nonce %r is too short or was used before" % given["nonce"])
        self.nonces[given["nonce"]] = True
        while len(self.nonces) > 10000:
            self.nonces.popitem(last=False)

    def _signed(self, q):
        """The result of a signed request."""
        part = q.path.strip("/").split("/")
        if part[0] in ("v2", "v3") and part[1:3] == ["user", "homes"] and len(part) == 4:
            part = part[1:]
        if q.method == "GET" and part[:2] == ["user", "homes"] and len(part) in (3, 4):
            if part[2] != str(self.home_id):
                raise Refused("not this account's home")
            if self.hit("home_fails"):
                raise Fault(500, "system error")
            home = self.home()
            if len(part) == 4 and part[3] == "rooms":
                return home["rooms"]
            if len(part) == 3:
                return home
        if q.method == "GET" and part[:3] == ["user", "scene", "home"] and part[3:] == [str(self.home_id)]:
            return self.scenes
        if q.method == "GET" and part[:3] == ["user", "scene", "device"] and len(part) == 4:
            duid = self._device(part[3]).duid
            return [s for s in self.scenes if duid in s["param"]]
        if q.method == "POST" and part[:2] == ["user", "scene"] and part[3:] == ["execute"]:
            return self._run_scene(part[2])
        if q.method == "GET" and part[:3] == ["user", "deviceshare", "query"] and part[4:] == ["rooms"]:
            unit = self._device(part[3])
            if not unit.shared:
                raise Refused("not a shared device")
            return [{"roomId": int(r.iot_id), "name": r.name} for f in rrmap.FLOORS for r in f.rooms.values()]
        if part[:2] == ["user", "devices"] and part[3:4] == ["jobs"] and len(part) in (4, 5):
            return self._jobs(q, self._device(part[2]), part[4] if len(part) == 5 else None)
        raise Refused("there is no such request")

    def _device(self, duid):
        for u in self.units.values():
            if u.duid == duid:
                return u
        raise Refused("not a device of this account")

    def _run_scene(self, number):
        scene = next((s for s in self.scenes if str(s["id"]) == number), None)
        if not scene:
            raise Refused("no such routine")
        if self.hit("routine_fails"):
            raise Fault(500, "system error")
        self.tasks.append(asyncio.ensure_future(self._steps(json.loads(scene["param"])["action"]["items"])))
        return None

    async def _steps(self, items):
        """A routine's steps: each robot's next one when its last is done."""
        for item in items:
            unit, command = self._device(item["entityId"]), json.loads(item["param"])
            for _ in range(2 * 3600):
                if not unit.robot.job and unit.robot.act not in ("emptying", "washing"):
                    break
                await asyncio.sleep(0.5)
            if unit.faults.get("offline"):
                return
            try:
                unit.robot.call(command["method"], command["params"])
                log("%s: routine: %s", unit.key, command["method"])
            except robots.RobotError as e:
                log("%s: routine: %s: %s", unit.key, command["method"], e)
                return
            self.tell(unit)

    def _jobs(self, q, unit, number):
        """The cloud's records of a robot's schedules."""
        jobs = self.jobs[unit.duid]
        fault = {"GET": "job_list", "POST": "job_create", "PUT": "job_update", "DELETE": "job_delete"}.get(q.method)
        if not fault or (number is None) != (q.method in ("GET", "POST")):
            raise Refused("there is no such request")
        body = None
        if q.method in ("POST", "PUT"):
            if not q.headers.get("content-type", "").startswith("application/json"):
                raise Refused("the body isn't sent as application/json")
            try:
                body = json.loads(q.body)
                param = body["param"]
                param = json.loads(param) if isinstance(param, str) else param
                if len(body["cron"].split()) != 5 or not isinstance(body["repeated"], bool) or \
                        not isinstance(body["enabled"], bool) or not isinstance(param["params"][0]["name"], str):
                    raise ValueError
            except (ValueError, KeyError, TypeError, IndexError, AttributeError):
                raise Refused("the record lacks something") from None
        job = next((j for j in jobs if str(j["id"]) == number), None)
        if number is not None and not job:
            raise Fault(404, "the record is gone")
        if self.hit(fault):
            raise Fault(500, "system error")
        out = "done"
        if q.method == "GET":
            return jobs
        if q.method == "POST":
            job = {"id": self.next_job}
            self.next_job += 1
            jobs.append(job)
            out = str(job["id"])
        elif q.method == "DELETE":
            jobs.remove(job)
        if body:
            job.update((k, v) for k, v in body.items() if k != "id")
        if self.hit("job_lost"):
            raise Fault(None, "")
        return out

    # ---- The broker -----------------------------------------------------------------------------------

    async def _mqtt(self, reader, writer):
        c = Client(writer)
        try:
            await self._mqtt_session(reader, c)
        except Refused as e:
            self.reject("mqtt " + (c.id or "?"), e)
        except asyncio.TimeoutError:
            log("mqtt: %s: silent for longer than its keep-alive", c.id)
        finally:
            if self.clients.get(c.id) is c:
                del self.clients[c.id]
                log("mqtt: %s is gone", c.id)

    async def _mqtt_session(self, reader, c):
        head, body = await asyncio.wait_for(mqtt_read(reader), 10)
        if head != 0x10:
            raise Refused("the first packet is no CONNECT")
        at = Reader(body)
        name, level, flags, keep = at.text(), at.byte(), at.byte(), at.short()
        if (name, level) not in (("MQTT", 4), ("MQIsdp", 3)):
            c.send(0x20, b"\0\1")
            raise Refused("protocol %s %d" % (name, level))
        c.id = at.text()
        if flags & 1 or not flags & 2 or not c.id:
            raise Refused("CONNECT flags %02x, client %r: only clean sessions" % (flags, c.id))
        if flags & 4:
            at.text(), at.blob()  # a last will, which nobody gets
        user = at.text() if flags & 0x80 else ""
        password = at.text() if flags & 0x40 else ""
        if self.hit("mqtt_refuse"):
            c.send(0x20, b"\0\5")
            return
        if user != self.mqtt_user or password != self.mqtt_password:
            c.send(0x20, b"\0\5" if self.generation else b"\0\4")
            raise Refused("the user or the password is wrong, or expired")
        if c.id in self.clients:
            log("mqtt: %s connects again; the earlier connection ends", c.id)
            self.clients[c.id].close()
        self.clients[c.id] = c
        c.send(0x20, b"\0\0")
        log("mqtt: %s is there", c.id)
        while True:
            head, body = await asyncio.wait_for(mqtt_read(reader), keep * 1.5 if keep else None)
            kind, at = head >> 4, Reader(body)
            if kind == 3:
                qos = head >> 1 & 3
                topic = at.text()
                if qos > 1:
                    raise Refused("QoS 2")
                if qos:
                    c.send(0x40, struct.pack(">H", at.short()))
                self._published(topic, at.rest())
            elif kind == 8:
                if head != 0x82:
                    raise Refused("a SUBSCRIBE with flags %x" % (head & 15))
                number, answers = at.short(), b""
                while at.left():
                    wanted, qos = at.text(), at.byte()
                    answers += bytes([self._subscribe(c, wanted, qos)])
                c.send(0x90, struct.pack(">H", number) + answers)
            elif kind == 10:
                number = at.short()
                while at.left():
                    c.topics.pop(at.text(), None)
                c.send(0xB0, struct.pack(">H", number))
            elif kind == 12:
                c.send(0xD0, b"")
            elif kind == 14:
                return
            elif kind != 4:  # what we sent with QoS 1 arrived
                raise Refused("packet %02x" % head)

    def _subscribe(self, c, wanted, qos):
        own = ("rr/m/o/%s/%s/" % (self.u, self.mqtt_user), "rr/m/i/%s/%s/" % (self.u, self.mqtt_user))
        if self.hit("mqtt_deaf"):
            return 0x80
        if not wanted.startswith(own) or qos > 2 or ("#" in wanted and not wanted.endswith("/#")):
            self.reject("mqtt " + c.id, "subscribes to %r" % wanted)
            return 0x80
        c.topics[wanted] = min(qos, 1)
        return min(qos, 1)

    def _published(self, topic, payload):
        prefix = "rr/m/i/%s/%s/" % (self.u, self.mqtt_user)
        if not topic.startswith(prefix):
            self.reject("mqtt", "publishes on %r, not under %r" % (topic, prefix))
            return
        self.deliver(topic, payload)
        duid = topic[len(prefix):]
        unit = next((u for u in self.units.values() if u.duid == duid), None)
        if not unit or not unit.robot:
            self.reject("mqtt", "a request to %s" % (
                unit.key + ", which speaks another protocol" if unit else repr(duid)))
            return
        if unit.faults.get("offline"):
            return
        try:
            f = frame_read(payload)
            if f.version != "1.0" or f.protocol != REQUEST or not f.payload:
                raise Refused("version %s, protocol %d instead of a request" % (f.version, f.protocol))
            self._request(unit, f, unseal(f, unit.local_key), "cloud", REPLY,
                          lambda protocol, plain, **more: self.publish(unit, protocol, plain, **more))
        except Refused as e:
            self.reject("%s, through the cloud" % unit.key, e)

    def deliver(self, topic, payload):
        for c in list(self.clients.values()):
            qos = [q for t, q in c.topics.items() if topic_fits(t, topic)]
            if qos:
                c.publish(topic, payload, max(qos))

    def publish(self, unit, protocol, plain, seq=None, rnd=None, ts=None, garble=False):
        """From a robot to everyone in the account."""
        raw = seal(self._frame(unit, "1.0", protocol, seq, rnd, ts), unit.local_key, plain)
        self.deliver("rr/m/o/%s/%s/%s" % (self.u, self.mqtt_user, unit.duid), garbled(raw) if garble else raw)

    @staticmethod
    def _frame(unit, version, protocol, seq=None, rnd=None, ts=None):
        return Frame(version, unit.next_seq() if seq is None else seq,
                     random.randrange(10000, 99999) if rnd is None else rnd, int(time.time()) if ts is None else ts,
                     protocol)

    # ---- Requests to robots -------------------------------------------------------------------------------

    def _request(self, unit, f, plain, way, reply, send):
        """One request, from the cloud or the home network. send(protocol, plain) takes the answer there."""
        if not self.on_time(f.ts):
            raise Refused("the frame's time %d is off" % f.ts)
        if (f.seq, f.random, f.ts) in unit.seen:
            raise Refused("this frame came before")
        unit.seen[(f.seq, f.random, f.ts)] = True
        while len(unit.seen) > 1000:
            unit.seen.popitem(last=False)
        try:
            outer = json.loads(plain)
            inner = outer["dps"].get("101") if way == "cloud" else outer["dps"].get("101") or outer["dps"].get("4")
            if not isinstance(inner, str) or not isinstance(outer["t"], int):
                raise ValueError
            q = json.loads(inner)
            number, method, params = q["id"], q["method"], q.get("params", [])
            if not isinstance(number, int) or not isinstance(method, str) or not isinstance(params, (list, dict)):
                raise ValueError
        except (ValueError, KeyError, TypeError, AttributeError):
            raise Refused("the request can't be read: %r" % plain[:200]) from None
        if outer["t"] != f.ts:
            raise Refused("t is %d, the frame's time %d" % (outer["t"], f.ts))
        security = q.get("security")
        maps = method in ("get_map_v1", "get_clean_record_map")
        if maps:
            try:
                nonce = bytes.fromhex(security["nonce"])
                if len(nonce) != 16 or len(security["endpoint"]) != 8 or not 0 < number < 1 << 16:
                    raise ValueError
            except (TypeError, KeyError, ValueError):
                raise Refused("%s without a good endpoint and nonce, or an ID over 16 bits" % method) from None
        if self.hit("cloud_silent" if way == "cloud" else "local_silent", unit):
            return
        answer = {"id": number}
        if maps and self.hit("map_retry", unit):
            answer["result"], blob = ["retry"], None
        else:
            if self.hit("locked", unit):
                unit.robot.locked = 1
            try:
                answer["result"] = unit.robot.call(method, params)
            except robots.RobotError as e:
                answer["error"] = {"code": e.code, "message": e.message}
            unit.robot.locked = 0
            blob = unit.robot.take_blob()
        if self.o.verbose:
            log("%s, %s: %s %s -> %.300s", unit.key, way, method, json.dumps(params)[:200], json.dumps(answer))
        self.tell(unit)

        def go():
            text = json.dumps({"t": int(time.time()), "dps": {"102": json.dumps(answer, separators=(",", ":"))}},
                              separators=(",", ":"))
            send(reply, text.encode(), garble=self.hit("garbled", unit))
            if blob:
                self._send_map(unit, map_message(security["endpoint"], number, nonce, blob), send)

        async def later():
            await asyncio.sleep(unit.faults["slow"])
            if not unit.faults.get("offline"):
                go()
        if unit.faults.get("slow"):
            task = asyncio.ensure_future(later())
            unit.busy.add(task)
            task.add_done_callback(unit.busy.discard)
        else:
            go()

    def _send_map(self, unit, message, send):
        """A map in one message, or in parts of --map-part bytes: all but the last have protocol 300."""
        def pieces(whole):
            size = self.o.map_part or len(whole)
            parts = [whole[i:i + size] for i in range(0, len(whole), size)]
            seq = unit.next_seq(len(parts))
            rnd, ts = random.randrange(10000, 99999), int(time.time())
            return [(MAP if i == len(parts) - 1 else MAP_PART, p, {"seq": seq + i, "rnd": rnd, "ts": ts})
                    for i, p in enumerate(parts)]
        out = pieces(message)
        if self.hit("map_lost", unit):
            del out[len(out) // 2]
        if self.hit("map_shuffled", unit):
            out = out[1::2] + out[::2]
        if self.hit("map_foreign", unit):
            # Another app of this account looks at its own map at the same time.
            blob = rrmap.encode(rrmap.FLOORS[0], 0, 1)
            other = pieces(map_message("OtherApp", 4321, bytes(range(16)), blob))
            out = [p for pair in zip(other, out) for p in pair] + other[len(out):] + out[len(other):]
        for protocol, part, more in out:
            send(protocol, part, **more)

    # ---- The home network -----------------------------------------------------------------------------------

    async def _local(self, units, reader, writer):
        """One connection to the port of a robot, or of several that share it."""
        s = Session(writer, units[0].version)
        s.units = units
        where = "%s, at home" % "/".join(u.key for u in units)
        if all(u.faults.get("offline") for u in units) or any(self.hit("local_closed", u) for u in units):
            return
        if len(units) == 1:
            s.unit = units[0]
            s.unit.sessions.add(s)
        log("%s: connected", where)
        try:
            while True:
                head = await asyncio.wait_for(reader.readexactly(4), SILENCE if s.version == "L01" else None)
                size = struct.unpack(">I", head)[0]
                if not 21 <= size <= FRAME_MAX + 23:
                    raise Refused("a frame of %d bytes" % size)
                self._local_frame(s, where, await reader.readexactly(size))
        except Refused as e:
            self.reject(where, e)  # and hangs up
        except asyncio.TimeoutError:
            log("%s: silent for %d s", where, SILENCE)
        finally:
            if s.unit:
                s.unit.sessions.discard(s)
            log("%s: disconnected", where)

    def _local_frame(self, s, where, raw):
        f = frame_read(raw)
        silent = all(u.faults.get("local_silent") for u in s.units)
        if f.version != s.version:
            if f.protocol != HELLO:
                raise Refused("a frame of protocol version %s, this one speaks %s" % (f.version, s.version))
            log("%s: a hello of version %s is ignored", where, f.version)
        elif f.protocol == HELLO:
            if f.payload is not None or f.seq != 1:
                raise Refused("a hello has the sequence number 1 and no payload")
            if silent:
                return
            s.nonces = (f.random, random.randrange(10000, 32768))
            s.header(HELLO_REPLY, f.seq, s.nonces[1])
        elif f.protocol == PING:
            if s.version == "L01" and not s.nonces:
                raise Refused("a ping before the hello")
            if not silent:
                s.header(PING_REPLY, f.seq, f.random)
        elif f.protocol == LOCAL and f.payload:
            if s.version == "L01" and not s.nonces:
                raise Refused("a request before the hello")
            for u in [s.unit] if s.unit else s.units:
                try:
                    plain = unseal(f, u.local_key, s.nonces)
                    # One time in 256 another robot's key gives an end that looks right.
                    if len(s.units) > 1:
                        json.loads(plain)
                    break
                except Refused as e:
                    why = e
                except ValueError:
                    why = Refused("a request that is no JSON")
            else:
                raise why
            if not s.unit:
                if u.faults.get("offline"):
                    raise ConnectionError  # it shares the port with one that is there
                s.unit = u
                u.sessions.add(s)
            self._request(s.unit, f, plain, "home", LOCAL, s.send)
        else:
            raise Refused("protocol %d on the home network" % f.protocol)

    # ---- The control port ----------------------------------------------------------------------------------

    async def _http_control(self, reader, writer):
        await self._http(reader, writer, self._control, "control port")

    def _control(self, q):
        p = q.params()
        try:
            key = p.pop("robot", None)
            if q.path == "/fault":
                for name, value in p.items():
                    self.set_fault(name, value, key)
                    log("fault: %s=%s%s", name, value, " on " + key if key else "")
            elif q.path == "/rejected":
                out = list(self.rejected)
                if p.get("clear"):
                    self.rejected.clear()
                return 200, out
            elif q.path == "/reports":  # usage statistics that came
                return 200, self.reports
            elif q.path == "/call":  # as the maker's app would, past every check
                unit = self.unit(key)
                try:
                    out = {"result": unit.robot.call(p["method"], json.loads(p.get("params", "[]")))}
                except robots.RobotError as e:
                    out = {"error": {"code": e.code, "message": e.message}}
                self.tell(unit)
                return 200, out
            elif q.path == "/map":
                return 200, self.unit(key).robot.map()
            elif q.path == "/expire":
                self.expire()
            elif q.path == "/drop":
                self.drop("disconnected from the control port")
            elif q.path == "/speed":
                self.o.speed = float(p["speed"])
                for u in self.units.values():
                    if u.robot:
                        u.robot.tick()
                        u.robot.speed = self.o.speed
            elif q.path == "/faults":
                return 200, {"cloud": CLOUD_FAULTS, "robot": {**ROBOT_FAULTS, **ROBOT_VALUES}}
            elif q.path not in ("/", "/state"):
                return 404, {"error": "there are /state /fault /faults /rejected /reports /call /map /expire /drop /speed"}
        except (ValueError, KeyError, AttributeError) as e:
            return 400, {"error": str(e)}
        return 200, self.state()

    def state(self):
        robots_ = {}
        for u in self.units.values():
            d = {"duid": u.duid, "name": u.name, "model": u.model, "protocol": u.version if u.robot else u.pv,
                 "faults": u.faults}
            if u.robot:
                u.robot.tick()
                s = u.robot._status()
                d.update(address=u.robot.ip, port=u.local, connections=len(u.sessions),
                         doing=u.robot.act, schedules=[t[:2] for t in u.robot.timers],
                         records=len(self.jobs[u.duid]),
                         **{k: s.get(k) for k in ("state", "battery", "error_code", "in_cleaning", "clean_area",
                                                  "clean_percent", "map_status", "fan_power", "water_box_mode",
                                                  "mop_mode")})
            robots_[u.key] = d
        return {"account": self.o.email, "speed": self.o.speed, "faults": self.faults, "robots": robots_,
                "mqtt": sorted(self.clients), "rejected": len(self.rejected)}


class Fault(Exception):
    """An answer that says no because a fault is on; without a code there is no answer at all."""

    def __init__(self, code, message):
        super().__init__(message)
        self.code = code


ACCOUNT_API = {
    "/api/v1/getUrlByEmail": ("POST", "_region"),
    "/api/v4/email/code/send": ("POST", "_send_code"),
    "/api/v3/key/sign": ("POST", "_sign_key"),
    "/api/v3/app/agreement/latest": ("GET", "_terms"),
    "/api/v4/auth/email/login/code": ("POST", "_with_code"),
    "/api/v4/auth/email/login/pwd": ("POST", "_with_password"),
    "/api/v1/getHomeDetail": ("GET", "_home_detail"),
}
MESSAGES = {200: "success", 2003: "invalid email", 2008: "account does not exist", 2010: "invalid token",
            2012: "wrong password", 2018: "wrong code", 3006: "agree to the user agreement first",
            3030: "wrong region", 9002: "too many requests"}


class Request:
    def __init__(self, method, path, query, headers, body):
        self.method, self.path, self.query, self.headers, self.body = method, path, query, headers, body

    def params(self):
        return dict(urllib.parse.parse_qsl(self.query, keep_blank_values=True))

    def form(self):
        if not self.headers.get("content-type", "").startswith("application/x-www-form-urlencoded"):
            raise Refused("the body isn't sent as a form")
        try:
            return dict(urllib.parse.parse_qsl(self.body.decode(), keep_blank_values=True, strict_parsing=True))
        except ValueError:
            raise Refused("the form can't be read") from None


class Session:
    """A connection to a robot on the home network."""

    def __init__(self, writer, version):
        self.writer, self.version = writer, version
        self.units, self.unit, self.nonces = [], None, None

    def _write(self, raw):
        if not self.writer.is_closing():
            self.writer.write(struct.pack(">I", len(raw)) + raw)

    def header(self, protocol, seq, rnd):
        self._write(frame_write(Frame(self.version, seq, rnd, int(time.time()), protocol)))

    def send(self, protocol, plain, seq=None, rnd=None, ts=None, garble=False):
        if self.version == "L01" and not self.nonces:
            return  # nothing is said before the hello
        raw = seal(Simulation._frame(self.unit, self.version, protocol, seq, rnd, ts), self.unit.local_key, plain,
                   self.nonces)
        self._write(garbled(raw) if garble else raw)

    def close(self):
        self.writer.close()


class Client:
    """A connection to the broker."""

    def __init__(self, writer):
        self.writer, self.id, self.topics, self.number = writer, None, {}, 0

    def send(self, head, body):
        if self.writer.is_closing():
            return
        size, n = b"", len(body)
        while True:
            size += bytes([n % 128 | (128 if n > 127 else 0)])
            n //= 128
            if not n:
                break
        self.writer.write(bytes([head]) + size + body)

    def publish(self, topic, payload, qos):
        name = topic.encode()
        body = struct.pack(">H", len(name)) + name
        if qos:
            self.number = self.number % 65535 + 1
            body += struct.pack(">H", self.number)
        self.send(0x30 | qos << 1, body + payload)

    def close(self):
        self.writer.close()


class Reader:
    """The fields of an MQTT packet, one after the other."""

    def __init__(self, data):
        self.data, self.at = data, 0

    def left(self):
        return len(self.data) - self.at

    def take(self, n):
        if self.left() < n:
            raise Refused("a packet ends too early")
        self.at += n
        return self.data[self.at - n:self.at]

    def byte(self):
        return self.take(1)[0]

    def short(self):
        return struct.unpack(">H", self.take(2))[0]

    def blob(self):
        return self.take(self.short())

    def text(self):
        try:
            return self.blob().decode()
        except UnicodeDecodeError:
            raise Refused("a text isn't UTF-8") from None

    def rest(self):
        return self.take(self.left())


async def mqtt_read(reader):
    """(first byte, the rest) of the next packet."""
    head, size, shift = (await reader.readexactly(1))[0], 0, 0
    while True:
        b = (await reader.readexactly(1))[0]
        size |= (b & 127) << shift
        shift += 7
        if b < 128:
            break
        if shift > 21:
            raise Refused("a length of more than four bytes")
    if size > 1 << 20:
        raise Refused("a packet of %d bytes" % size)
    return head, await reader.readexactly(size)


def topic_fits(pattern, topic):
    p, t = pattern.split("/"), topic.split("/")
    for i, part in enumerate(p):
        if part == "#":
            return True
        if i >= len(t) or part not in ("+", t[i]):
            return False
    return len(p) == len(t)


def map_message(endpoint, number, nonce, blob):
    """A map as it is sent: for whom, which request, and the map encrypted with that request's nonce."""
    return struct.pack("<8s8sH6s", endpoint.encode(), b"", number, b"") + cbc(nonce, blob)


def garbled(raw):
    return raw[:-1] + bytes([raw[-1] ^ 1])


def announcement(text, version, seq):
    if version == "L01":
        # From memory, without a source to check it against: docs/testing.md.
        head = b"L01" + struct.pack(">IH", seq, 1)
        iv = hashlib.sha256(head).digest()[:12]
        sealed = AESGCM(hashlib.sha256(ANNOUNCE_KEY).digest()).encrypt(iv, text, None)
    else:
        head = b"1.0" + struct.pack(">IH", seq, 1)
        sealed = ecb(ANNOUNCE_KEY, text)
    raw = head + struct.pack(">H", len(sealed)) + sealed
    return raw + struct.pack(">I", zlib.crc32(raw))


# ---- From the command line --------------------------------------------------------------------------------------

def options(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n\n")[0], formatter_class=argparse.RawDescriptionHelpFormatter,
                                epilog="Faults: " + ", ".join([*CLOUD_FAULTS, *ROBOT_FAULTS, *ROBOT_VALUES]) +
                                "\n(docs/testing.md, or /faults on the control port)")
    p.add_argument("--bind", default="127.0.0.1", help="address to listen on (default %(default)s)")
    p.add_argument("--host", default="10.0.2.2",
                   help="address the bridge reaches this computer at (default %(default)s, as from QEMU)")
    p.add_argument("--http-port", type=int, default=18080)
    p.add_argument("--mqtt-port", type=int, default=18883)
    p.add_argument("--control-port", type=int, default=18081)
    p.add_argument("--local-port", type=int, default=58867, help="the port robots have on the home network")
    p.add_argument("--public-http-port", type=int, help="as the bridge sees it, when it isn't --http-port")
    p.add_argument("--public-mqtt-port", type=int, help="as the bridge sees it, when it isn't --mqtt-port")
    p.add_argument("--local", action="append", metavar="NAME[:PORT[:ADDRESS]]",
                   help='a robot on the home network, again for more; "none" for none (default: top)')
    p.add_argument("--robot-address", help="the address those robots report (default: --host)")
    p.add_argument("--protocol", action="append", default=[], metavar="NAME=VERSION",
                   help="1.0 or L01 on the home network (default: L01 for top, 1.0 for the others)")
    p.add_argument("--announce", metavar="HOST[:PORT]", help="send the home robots' UDP announcements there")
    p.add_argument("--announce-l01", action="store_true", help="L01 robots announce themselves encrypted their own way")
    p.add_argument("--speed", type=float, default=1, help="how much faster than real time robots live")
    p.add_argument("--map-part", type=int, default=0, metavar="BYTES", help="send maps in parts of this size")
    p.add_argument("--email", default="someone@example.com")
    p.add_argument("--code", default="123456", help="the sign-in code (default %(default)s)")
    p.add_argument("--password", default="simulated")
    p.add_argument("--pin", default="1234", help="the camera's PIN")
    p.add_argument("--old-suction", action="store_true", help="the old robot has the suction codes of its first years")
    p.add_argument("--clock", type=int, default=CLOCK, metavar="SECONDS",
                   help="how far the bridge's clock may be off, 0 for any time (default %(default)s)")
    p.add_argument("--fault", action="append", default=[], metavar="NAME[=VALUE][:ROBOT]",
                   help="a trouble from the start: on, off, or how many times")
    p.add_argument("--verbose", action="store_true", help="log every request to a robot")
    o = p.parse_args(argv)
    o.local = o.local or ["top"]
    return o


async def run(o):
    sim = Simulation(o)
    try:
        await sim.start()
    except OSError as e:
        await sim.stop()
        sys.exit("Can't listen: %s" % e)
    stop = asyncio.Event()
    for s in (signal.SIGINT, signal.SIGTERM):
        asyncio.get_running_loop().add_signal_handler(s, stop.set)
    log("Web API %d, MQTT %d, control http://%s:%d, all on %s; the bridge is told %s", sim.http, sim.mqtt, o.bind,
        sim.control, o.bind, o.host)
    log("Sign in as %s with the code %s or the password %s", o.email, o.code, o.password)
    for u in sim.units.values():
        log("%-7s %-19s %s", u.key, u.name, "at home, port %d, protocol %s, says it is at %s" % (
            u.local, u.version, u.robot.ip) if u.local else "through the cloud only" if u.robot else "not a robot")
    await stop.wait()
    await sim.stop()


def main():
    o = options()
    try:
        asyncio.run(run(o))
    except ValueError as e:
        sys.exit(str(e))
    return 0


if __name__ == "__main__":
    sys.exit(main())
