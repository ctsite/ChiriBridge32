# SPDX-License-Identifier: GPL-3.0-or-later
"""A simulated robot vacuum.

    robot = Robot("a147", speed=20)
    robot.call("app_segment_clean", [{"segments": [16, 17], "repeat": 1}])
    robot.call("get_status")

Robot answers the requests a real one answers and lives in time: it leaves
the dock, drives its lanes room by room, washes its mop in between, comes
back, empties the dustbin and charges. Time passes when somebody looks:
every call, map() and tick() first catch up with the clock, `speed` times
as fast as real time. Each of them takes the time as `now`, so that a test
need not wait for anything.

Requests and answers have the shapes that published clients of these robots
send and expect; no robot was asked. What those leave open is marked
"Assumed", and docs/testing.md lists what is known least.

Standard library only: the web page's mock server uses this too.
"""

import base64
import hashlib
import json
import math
import random
import sys
import time
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import rrmap  # noqa: E402

DRIVE, CLEAN = 0.3, 0.12         # m/s on the way and while cleaning: about 30 s for a square metre
POINT = 100                      # mm between two points of the path
PATH_MAX = 20000                 # points kept; more than any home needs
FULL_CLEAN = 170 * 60            # s a full battery lasts
FULL_CHARGE = 4 * 3600           # s to fill an empty one
LOW, ENOUGH = 20, 80             # %: goes to charge in the middle of a clean, and on with it
WASH_FIRST, WASH, EMPTY = 60, 150, 25  # s: wetting the mop before a clean, washing it, emptying the dustbin
DRY_STOP = 5                     # s in the state "air drying stopping"
LOCATING = 10                    # s
LOAD_MAP = 4                     # s until another map is in use
RC_IDLE = 60                     # s without a word until remote control ends. Assumed.
RECORDS = 20                     # as many as get_clean_summary lists
TURN_RETRIES, SDP_RETRIES, ICE_RETRIES = 2, 3, 1  # "retry" answers before the camera's side is ready

LIVES = {"main_brush_work_time": 300 * 3600, "side_brush_work_time": 200 * 3600, "filter_work_time": 150 * 3600}


class RobotError(Exception):
    """The robot's own "no": {"code": code, "message": message} in the answer."""

    def __init__(self, code, message):
        super().__init__("%s (%d)" % (message, code))
        self.code, self.message = code, message


def locked(message="invalid status"):
    return RobotError(-10007, message)


def bad(message="Param error"):
    return RobotError(-10005, message)


def bits(*which):
    return sum(1 << n for n in which)


def hexbits(*which):
    n = bits(*which)
    return "%0*x" % (-(-n.bit_length() // 4) or 1, n)


class Spec:
    """What a model is: its abilities, its dock, and how old its way of answering is."""

    def __init__(self, short, title, dock, can, features, more, ids, fan, water=(), route=(), firmware="02.18.52",
                 floors=2):
        self.short, self.model, self.title = short, "roborock.vacuum." + short, title
        self.dock, self.can = dock, set(can.split())
        # The three places where a robot lists its abilities: a 64-bit number, a long hexadecimal one, and
        # a list of numbers.
        self.features, self.more, self.ids = features, more, ids
        self.fan, self.water, self.route = fan, water, route
        self.firmware, self.floors = firmware, floors


MODELS = {s.short: s for s in (
    # A top model: camera, water in 30 steps, a dock that does everything.
    Spec("a147", "Saros 10", 18,
         "rooms mop pure route custom sequence camera dust wash dry carpet child_lock flow_led collision valley dss "
         "progress smart_wash new detail names",
         bits(3, 8, 9, 11, 14, 18, 24, 25, 27, 28, 32 + 1, 32 + 5, 32 + 8, 32 + 9, 32 + 12, 32 + 13, 32 + 15),
         hexbits(1, 2, 8, 17, 34, 51, 55, 93, 106, 108), list(range(111, 119)) + [120, 122, 123, 124, 125],
         (101, 102, 103, 104, 105, 106, 108, 110), tuple(range(221, 251)) + (200, 204, 209), (300, 302, 303, 304, 306)),
    # In the middle: rooms and a mop with three levels, on a dock that only charges.
    Spec("a38", "Q7 Max", 0, "rooms mop carpet child_lock led new",
         bits(8, 9, 14, 25), hexbits(), list(range(111, 126)),
         (101, 102, 103, 104, 105, 106), (200, 201, 202, 203, 204), firmware="02.16.30"),
    # An old one that only vacuums, knows one floor and no rooms, and answers with lists where later ones name things.
    Spec("s5", "S5", 0, "carpet_old led", 0, "", [111, 112, 113, 114, 119, 122, 123, 125],
         (101, 102, 103, 104, 105), firmware="02.20.08", floors=1),
)}

# Requests a model has only with an ability; every other one all have.
NEEDS = {
    "app_segment_clean": "rooms", "resume_segment_clean": "rooms", "get_room_mapping": "rooms",
    "set_water_box_custom_mode": "mop", "get_water_box_custom_mode": "mop",
    "set_mop_mode": "route", "get_mop_mode": "route", "set_clean_motor_mode": "route",
    "get_customize_clean_mode": "custom", "set_customize_clean_mode": "custom",
    "app_start_collect_dust": "dust", "app_stop_collect_dust": "dust",
    "app_start_wash": "wash", "app_stop_wash": "wash",
    "app_set_dryer_status": "dry", "app_get_dryer_setting": "dry", "app_set_dryer_setting": "dry",
    "get_valley_electricity_timer": "valley", "set_valley_electricity_timer": "valley",
    "close_valley_electricity_timer": "valley",
    "get_led_status": "led", "set_led_status": "led",
    "resolve_error": "new",
}
NEEDS.update(dict.fromkeys(("check_homesec_password", "get_homesec_connect_status", "start_camera_preview",
                            "stop_camera_preview", "get_turn_server", "send_sdp_to_robot", "get_device_sdp",
                            "send_ice_to_robot", "get_device_ice", "start_voice_chat", "stop_voice_chat",
                            "switch_video_quality"), "camera"))

# Settings that are an object read with get_ and written with set_: name, ability, value at the start.
SETTINGS = (
    ("child_lock_status", "child_lock", {"lock_status": 0}),
    ("flow_led_status", "flow_led", {"status": 1}),
    ("collision_avoid_status", "collision", {"status": 1}),
    ("carpet_clean_mode", "carpet", {"carpet_clean_mode": 0}),
    ("dust_collection_mode", "dust", {"mode": 0}),
    ("dust_collection_switch_status", "dust", {"status": 1}),
    ("wash_towel_mode", "wash", {"wash_mode": 1}),
    ("smart_wash_params", "smart_wash", {"smart_wash": 0, "wash_interval": 1200}),
)


class Job:
    """One clean, from its start to its record."""

    # kind: (state, state with the mop alone, vacuuming before mopping, mopping after it, in_cleaning, clean_type)
    KINDS = {"all": (5, 6301, 6302, 6303, 1, 1), "zones": (17, 6307, 6308, 6309, 2, 2),
             "rooms": (18, 6304, 6305, 6306, 3, 3), "spot": (11, 11, 11, 11, 0, 4)}

    def __init__(self, kind, begin):
        self.kind, self.begin = kind, begin
        self.legs = []           # still to do: (room number or box, how, metres, mm2 it adds)
        self.leg = None          # the one it is at
        self.rooms, self.boxes = [], []
        self.metres = self.done = 0
        self.seconds = self.area = 0
        self.mopped = 0          # s since the mop was washed
        self.washes = 0
        self.dust = False


class Robot:
    def __init__(self, model="a147", name=None, speed=1.0, now=None, seed=None, fan_codes="new", pin="1234"):
        self.spec = spec = MODELS[model]
        self.can = spec.can
        self.name = name or spec.title
        self.speed = speed
        self.now = time.time() if now is None else now
        self.random = random.Random(seed or spec.model)
        digits = "%012d" % self.random.randrange(10 ** 12)
        self.serial = "SIM" + digits
        self.ip = "192.0.2.10"
        self.mac = "02:00:5e" + "".join(":" + digits[i:i + 2] for i in (0, 2, 4))
        self.timezone = "Europe/Berlin"
        # Firmware of the first years had other numbers for the suction: 38, 60, 75, 100.
        self.fan_list = (38, 60, 75, 100) if fan_codes == "old" else spec.fan

        self.flag = 0            # the map in use
        self.counter = 1         # of maps sent
        self.x, self.y = self.floor.charger
        self.angle = self.floor.charger_angle
        self.act = "charging"    # what it does; see state()
        self.before = None       # what it did when it was paused
        self.queue = []          # points to drive to: (x, y, mm2 cleaned per metre, or None on the way)
        self.odd = 0.0           # mm driven since the last point of the path
        self.path, self.mopped = [], bytearray()
        self.goto_way, self.target = [], None
        self.job = None
        self.saved = None        # where to go on after washing or charging in the middle of a clean
        self.tasks = []          # to do on the dock
        self.wait = 0.0          # s until what it does on the dock is done
        self.drying = 0.0        # s left
        self.battery = 100.0
        self.last = None         # the last clean, for get_status

        self.fan = 60 if fan_codes == "old" else 102
        self.water = 235 if "camera" in self.can else 202
        self.route = 300
        self.volume, self.led = 60, 1
        self.settings = {name: dict(value) for name, need, value in SETTINGS if need in self.can}
        self.carpet_mode = {"enable": 1, "current_integral": 450, "current_high": 500, "current_low": 400,
                            "stall_time": 10}
        self.dryer = {"status": 1, "on": {"cliff_on": 1, "cliff_off": 1, "count": 10, "dry_time": 7200},
                      "off": {"cliff_on": 2, "cliff_off": 1, "count": 10}}
        self.dnd = [22, 0, 8, 0, 1]
        self.dnd_actions = {"resume": 0, "vol": 1, "led": 1, "dust": 0, "dry": 1}
        self.valley = [0, 0, 6, 0, 0]
        self.custom = {}         # room number: how it is cleaned
        for f in rrmap.FLOORS[:spec.floors]:
            for n in f.rooms:
                self.custom[n] = {"segment": n, "fan_power": 102, "water_box_mode": self.water, "mop_mode": 300,
                                  "repeat": 1, "seq_type": 0}
        self.timers = []         # [id, "on", [cron, ["start_clean", settings]]]
        # Hours for the parts that wear, times for the dock's.
        self.wear = {"main_brush_work_time": 120 * 3600, "side_brush_work_time": 150 * 3600,
                     "filter_work_time": 60 * 3600, "filter_element_work_time": 0, "sensor_dirty_time": 26 * 3600}
        if "wash" in self.can:
            self.wear.update(strainer_work_times=40, cleaning_brush_work_times=95)
        if "dust" in self.can:
            self.wear.update(dust_collection_work_times=31)

        self.locate_until = 0
        self.load = None         # (map to use, when)
        self.rc_seq, self.rc_move, self.rc_heard = -1, None, 0  # omega, velocity, s left
        self.pin = pin
        self.viewer = None       # the camera's: client id
        self.sdp = self.ice = None
        self.turn_retries = self.sdp_retries = self.ice_retries = 0
        self.preview_quality = "HD"

        # Troubles to try a client with; see set_fault().
        self.error = self.dock_error = 0
        self.tanks = {"clean_water": 2, "dirty_water": 2, "dust_bag": 2, "fluid": 2}
        self.busy_maps = 0       # so many map requests are answered with "retry"
        self.locked = 0          # so many commands that move it are refused

        self.records = []        # newest first
        self.blob = None         # what follows the answer: a map
        self._history()

    # ---- Looking at it ----------------------------------------------------------------------

    @property
    def floor(self):
        return rrmap.FLOORS[self.flag]

    @property
    def docked(self):
        return self.act in ("charging", "emptying", "washing", "dry_stop")

    @property
    def mopping(self):
        """Whether the mop is down now."""
        if self.water == 200 or "mop" not in self.can:
            return False
        return not (self.job and self.job.leg and self.job.leg[1] == "vacuum")

    @property
    def state(self):
        if self.error:
            return 12
        if self.act == "cleaning":
            normal, alone, first, second = Job.KINDS[self.job.kind][:4]
            how = self.job.leg[1] if self.job.leg else "both"
            if "detail" not in self.can:
                return normal
            return {"vacuum": first, "mop": second}.get(how) or (alone if self.fan == 105 else normal)
        if self.act == "charging":
            # The older ones stay at "charging" with a full battery.
            return 100 if self.battery >= 100 and "new" in self.can else 8
        if self.act == "returning":
            cx, cy = self.floor.charger
            return 15 if math.hypot(self.x - cx, self.y - cy) < 600 else 6
        return {"idle": 3, "paused": 10, "remote": 7, "goto": 16, "to_wash": 26, "washing": 23, "emptying": 22,
                "dry_stop": 202}[self.act]

    def dps(self):
        """What it reports by itself, as numbered in the account's product data."""
        left = lambda k: max(0, round(100 - 100 * self.wear[k] / LIVES[k]))  # noqa: E731
        out = {"120": self.error, "121": self.state, "122": int(self.battery), "123": self.fan}
        if "mop" in self.can:
            out["124"] = self.water
        out.update({"125": left("main_brush_work_time"), "126": left("side_brush_work_time"),
                    "127": left("filter_work_time")})
        if "new" in self.can:
            out["133"] = int(self.act == "charging")
        if "dry" in self.can:
            out["134"] = int(self.drying > 0)
        return out

    def map(self, now=None):
        """The map of this moment, gzipped."""
        self.tick(now)
        self.counter += 1
        job = self.job
        return rrmap.encode(
            self.floor, self.flag, self.counter, (self.x, self.y, self.angle), self.path,
            rooms="rooms" in self.can, mop=self.mopped if "mop" in self.can else None,
            active=sorted(set(job.rooms)) if job and job.kind == "rooms" else (),
            zones=job.boxes if job and job.kind == "zones" else (),
            target=self.target, goto=self.goto_way if self.act == "goto" else None)

    def set_fault(self, name, value):
        """Give it a trouble, or take it away with 0."""
        if name == "error":
            self._trouble(value)
        elif name == "dock_error":
            self.dock_error = value
        elif name in self.tanks:
            self.tanks[name] = 1 if value else 2
        elif name == "battery":
            self.battery = float(min(max(value, 1), 100))
        elif name in ("busy_maps", "locked"):
            setattr(self, name, value)
        else:
            raise KeyError(name)

    def _trouble(self, code):
        if code and self.act in ("cleaning", "returning", "goto", "to_wash", "remote"):
            self.before, self.act = self.act, "paused"
        self.error = code

    # ---- Time ----------------------------------------------------------------------------------

    def tick(self, now=None):
        """Live until `now`."""
        now = time.time() if now is None else now
        left = (now - self.now) * self.speed
        if left <= 0:
            return
        start, self.now = self.now, now
        if self.load and now >= self.load[1]:
            self._use_map(self.load[0])
        if self.act == "remote" and now - self.rc_heard > RC_IDLE:
            self.act = "idle"
        idle = 0
        while left > 1e-6 and idle < 100:
            used = self._step(left)
            idle = 0 if used else idle + 1
            left -= used
        for minute in range(max(int(start // 60), int(now // 60) - 5) + 1, int(now // 60) + 1):
            self._timers(time.localtime(minute * 60))

    def _step(self, left):
        """Do what it does for at most `left` seconds, and say for how many."""
        if self.error:
            return left
        if self.queue and self.act in ("cleaning", "returning", "goto", "to_wash"):
            return self._drive(left)
        if self.act == "remote":
            return self._steer(left)
        if self.act in ("emptying", "washing", "dry_stop"):
            used = min(left, self.wait)
            self.wait -= used
            self._charge(used)
            if self.wait <= 0:
                self._dock_next()
            return used
        if self.act == "charging":
            used = left
            if self.saved:  # only to charge: until it has enough
                used = min(left, max(0, ENOUGH - self.battery) * FULL_CHARGE / 100 + 1e-3)
            self._charge(used)
            if self.saved and self.battery >= ENOUGH:
                self._go_on()
            return used
        if self.act in ("cleaning", "returning", "goto", "to_wash"):
            self._arrived()
            return 0
        self._drain(left, 0.1)
        return left

    def _charge(self, seconds):
        self.battery = min(100.0, self.battery + 100 * seconds / FULL_CHARGE)
        self.drying = max(0.0, self.drying - seconds)

    def _drain(self, seconds, how=1.0):
        self.battery = max(1.0, self.battery - how * 100 * seconds / FULL_CLEAN)

    def _drive(self, left):
        """Towards the next point, at most to where the next point of the path is due."""
        x, y, rate = self.queue[0]
        far = math.hypot(x - self.x, y - self.y)
        speed = CLEAN if rate is not None else DRIVE
        step = min(far, POINT - self.odd, left * speed * 1000)
        seconds = step / speed / 1000
        if far > 0:
            self.angle = math.degrees(math.atan2(y - self.y, x - self.x))
            self.x += (x - self.x) * step / far
            self.y += (y - self.y) * step / far
        self.odd += step
        if self.odd >= POINT - 1e-6 or step >= far:
            self._point()
        if step >= far:
            self.queue.pop(0)
        self._drain(seconds)
        job = self.job
        if job and self.act == "cleaning":
            job.seconds += seconds
            wet = self.mopping
            if rate is not None:
                job.done += step / 1000
                job.area += rate * step / 1000
                job.mopped += seconds if wet else 0
                for part in ("main_brush_work_time", "side_brush_work_time", "filter_work_time", "sensor_dirty_time"):
                    self.wear[part] += seconds
            if self.battery <= LOW:
                self._leave("returning", [])
            elif wet and "wash" in self.can and job.mopped >= self._wash_every():
                self._leave("to_wash", ["wash"])
        return seconds or 1e-6

    def _point(self):
        self.odd = 0.0
        self.path.append((self.x, self.y))
        self.mopped.append(1 if self.act == "cleaning" and self.mopping else 0)
        if len(self.path) > PATH_MAX:
            del self.path[:PATH_MAX // 10], self.mopped[:PATH_MAX // 10]

    def _wash_every(self):
        s = self.settings.get("smart_wash_params", {})
        return 1500 if s.get("smart_wash") else s.get("wash_interval") or 1200

    def _steer(self, left):
        """Remote control: one move after the other, until something is in the way."""
        if not self.rc_move:
            self._drain(left, 0.2)
            return left
        omega, velocity, rest = self.rc_move
        used = min(left, rest, 0.1)
        self.angle = (self.angle + math.degrees(omega * used)) % 360
        x = self.x + velocity * used * 1000 * math.cos(math.radians(self.angle))
        y = self.y + velocity * used * 1000 * math.sin(math.radians(self.angle))
        if velocity and self.floor.can_be(x, y):
            self.odd += math.hypot(x - self.x, y - self.y)
            self.x, self.y = x, y
            if self.odd >= POINT:
                self._point()
        self.rc_move = (omega, velocity, rest - used) if rest - used > 1e-6 else None
        self._drain(used)
        return used

    # ---- One thing after the other ---------------------------------------------------------------

    def _to(self, x, y):
        return [(px, py, None) for px, py in self.floor.way((self.x, self.y), (x, y))]

    def _to_dock(self):
        return self._to(*self.floor.charger) + [(*self.floor.charger, None)]

    def _leave(self, act, tasks):
        """To the dock in the middle of a clean."""
        self.saved = (self.x, self.y, self.queue)
        self.act, self.tasks, self.queue = act, tasks, self._to_dock()

    def _go_on(self):
        """From the dock back to where the clean was left."""
        x, y, rest = self.saved
        self.saved = None
        self.act, self.queue = "cleaning", self._to(x, y) + rest

    def _arrived(self):
        if self.act == "cleaning":
            self._next_leg()
        elif self.act == "goto":
            self.act, self.goto_way = "idle", []
        else:
            self.x, self.y = self.floor.charger
            self.angle = self.floor.charger_angle
            self._dock_next()

    def _next_leg(self):
        job = self.job
        if not job.legs:
            self._finish(True)
            return
        job.leg = where, how, metres, area = job.legs.pop(0)
        lanes = self.floor.lanes(where, self._keeps_dry(how))
        if lanes:
            rate = area / metres if metres else 0
            self.queue = self._to(*lanes[0]) + [(x, y, rate) for x, y in lanes]

    def _keeps_dry(self, how):
        """Whether it stays out of the no-mop zones now."""
        return "mop" in self.can and self.water != 200 and how != "vacuum"

    def _finish(self, complete, home=True):
        """The clean ends: its record, and what the dock has to do."""
        job, self.job, self.saved = self.job, None, None
        self.queue = []
        self.target = None
        if job:
            job.done = job.metres if complete else job.done
            wet = self.water != 200 and "mop" in self.can
            empties = "dust" in self.can and self.settings["dust_collection_switch_status"]["status"] and job.area > 0
            finish = {"all": 56, "rooms": 52, "zones": 55, "spot": 54}[job.kind] if complete else 21
            if job.kind == "spot":
                pass  # Assumed: a spot is no entry in the history
            elif job.seconds >= 1:
                self._record(job, complete, finish, bool(empties and home))
            self.last = job
            if home:
                self.tasks = (["empty"] if empties else []) + (["wash", "dry"] if wet and "wash" in self.can else [])
        if home:
            self.act, self.queue = "returning", self._to_dock()

    def _dock_next(self):
        task = self.tasks.pop(0) if self.tasks else None
        if task == "empty":
            self.act, self.wait = "emptying", EMPTY
            self.wear["dust_collection_work_times"] += 1
        elif task in ("wash", "wash_first"):
            self.act, self.wait = "washing", WASH if task == "wash" else WASH_FIRST
            self.wear["cleaning_brush_work_times"] += 1
            self.wear["strainer_work_times"] += 1
            if self.job:
                self.job.mopped = 0
                self.job.washes += task == "wash"
        elif task == "dry":
            if self.dryer["status"]:
                self.drying = float(self.dryer["on"]["dry_time"])
            self._dock_next()
        elif self.job and self.saved and self.battery > LOW + 5:
            self._go_on()
        elif self.job and not self.saved:
            self.act = "cleaning"  # wetted: off it goes
        else:
            self.act = "charging"

    # ---- Starting to clean ----------------------------------------------------------------------

    def _start(self, kind, wheres, repeat=1, rooms=(), boxes=()):
        if self.job:
            # Assumed: a clean under way is not replaced, whether it is paused or not.
            if self.act == "paused":
                self._resume()
            return
        if self.act in ("emptying", "washing"):
            raise locked("action locked")
        if self.battery < LOW:
            raise locked("low battery")  # Assumed
        job = Job(kind, int(self.now))
        while any(r["begin"] == job.begin for r in self.records):
            job.begin += 1  # the time is also the record's name
        job.rooms, job.boxes = list(rooms), list(boxes)
        custom = 106 in (self.fan,) or 204 in (self.water,)
        for i, where in enumerate(wheres):
            own = self.custom.get(where, {}) if custom and "custom" in self.can else {}
            area = 0 if where in wheres[:i] else self._area(where)  # Assumed: another round is no more area
            sequence = own.get("seq_type") == 1 and "sequence" in self.can
            for n in range(own.get("repeat", repeat)):
                for how in ("vacuum", "mop") if sequence else ("both",):
                    lanes = self.floor.lanes(where, self._keeps_dry(how))
                    metres = sum(math.dist(a, b) for a, b in zip(lanes, lanes[1:])) / 1000
                    job.legs.append((where, how, metres, 0 if n or how == "mop" else area))
        if any(leg[1] == "vacuum" for leg in job.legs):
            job.legs.sort(key=lambda leg: leg[1] == "mop")  # the whole home dry first, then wet
        job.metres = sum(leg[2] for leg in job.legs)
        self.job, self.queue, self.saved = job, [], None
        self.path, self.mopped, self.target, self.goto_way = [], bytearray(), None, []
        self.drying = 0.0
        self.tasks = []
        self.act = "cleaning"
        self._point()
        if self._at_dock() and "wash" in self.can and self._keeps_dry(job.legs[0][1] if job.legs else ""):
            self.tasks = ["wash_first"]
            self._dock_next()

    def _at_dock(self):
        return (round(self.x), round(self.y)) == self.floor.charger

    def _area(self, where):
        if isinstance(where, int):
            return self.floor.rooms[where].area
        lanes = self.floor.lanes(where)
        metres = sum(math.dist(a, b) for a, b in zip(lanes, lanes[1:])) / 1000
        box = (where[2] - where[0]) * (where[3] - where[1])
        return min(box, metres * 1000 * rrmap.LANE * rrmap.CELL)

    def _order(self, rooms):
        """Rooms as it takes them: always the nearest next."""
        rooms, out, at = list(rooms), [], (self.x, self.y)
        while rooms:
            n = min(rooms, key=lambda r: math.dist(at, (self.floor.lanes(r) or [at])[0]))
            rooms.remove(n)
            out.append(n)
            at = (self.floor.lanes(n) or [at])[-1]
        return out

    def _resume(self):
        if self.act != "paused" or self.error:
            raise locked()
        self.act = self.before if self.before != "remote" else "idle"

    def _moves(self):
        """Before every command that sets it in motion."""
        if self.locked:
            self.locked -= 1
            raise locked("action locked")
        if self.load:
            raise locked()

    # ---- Requests ----------------------------------------------------------------------------------

    def call(self, method, params=None, now=None):
        """What the robot answers; RobotError when it refuses."""
        self.tick(now)
        self.blob = None
        name = "do_" + method.replace(".", "_")
        need = NEEDS.get(method)
        for setting, ability, _ in SETTINGS:
            if method in ("get_" + setting, "set_" + setting):
                if ability not in self.can:
                    return "unknown_method"
                if method.startswith("get_"):
                    return dict(self.settings[setting])
                return self._set(setting, params)
        if not hasattr(self, name) or (need and need not in self.can):
            return "unknown_method"
        out = getattr(self, name)([] if params is None else params)
        return ["ok"] if out is None else out

    def take_blob(self):
        """The map that goes out after the last answer, or None."""
        blob, self.blob = self.blob, None
        return blob

    def _set(self, name, value):
        value = value[0] if isinstance(value, list) and value else value
        if not isinstance(value, dict) or not set(value) & set(self.settings[name]):
            raise bad()
        if not all(isinstance(v, int) for v in value.values()):
            raise bad()
        self.settings[name].update((k, v) for k, v in value.items() if k in self.settings[name])
        return ["ok"]

    def do_app_start(self, _):
        self._moves()
        if self.act == "paused" and self.job and self.job.kind in ("all", "spot"):
            self._resume()
            return
        if self.job and self.act != "paused":
            return
        if self.job:
            self._finish(False, home=False)  # a paused clean of rooms gives way to one of everything
        rooms = self._order(self.floor.rooms)
        self._start("all", rooms, rooms=rooms)

    def do_app_stop(self, _):
        if self.act in ("emptying", "washing") and not self.job:
            raise locked("action locked")
        if self.docked and not self.job:
            return
        docked = self.docked
        self._finish(False, home=False)
        self.goto_way, self.target, self.queue, self.tasks = [], None, [], []
        self.act = "charging" if docked else "idle"

    def do_app_pause(self, _):
        if self.act in ("cleaning", "returning", "goto", "to_wash"):
            self.before, self.act = self.act, "paused"
        elif self.act == "remote":
            self.act = "idle"
        elif self.act in ("emptying", "washing"):
            raise locked("action locked")

    def do_app_charge(self, _):
        self._moves()
        if self.act == "returning" and not self.saved:
            return
        if self.docked and not self.job:
            return
        if self.docked:
            self._finish(False, home=False)
            self.act = "charging"
            return
        self.goto_way = []
        if self.job:
            self._finish(False)
        else:
            self.act, self.tasks, self.target, self.queue = "returning", [], None, self._to_dock()

    def do_app_segment_clean(self, params):
        self._moves()
        first = params[0] if isinstance(params, list) and params else params
        rooms, repeat = params, 1
        if isinstance(first, dict):
            rooms, repeat = first.get("segments"), first.get("repeat", 1)
        if not isinstance(rooms, list) or not rooms or not all(isinstance(r, int) for r in rooms) or \
                not isinstance(repeat, int) or not 1 <= repeat <= 3:
            raise bad()
        rooms = [r for r in dict.fromkeys(rooms) if r in self.floor.rooms]
        if not rooms:
            raise bad()
        self._start("rooms", self._order(rooms), repeat, rooms=rooms)

    def do_app_zoned_clean(self, params):
        self._moves()
        if not isinstance(params, list) or not params or not all(
                isinstance(z, list) and len(z) == 5 and all(isinstance(v, (int, float)) for v in z) for z in params):
            raise bad()
        boxes, legs = [], []
        for x0, y0, x1, y1, repeat in params:
            box = (min(x0, x1), min(y0, y1), max(x0, x1), max(y0, y1))
            boxes.append(box)
            legs += [box] * min(max(int(repeat), 1), 3)
        self._start("zones", legs, boxes=boxes)

    def do_app_goto_target(self, params):
        self._moves()
        if not isinstance(params, list) or len(params) != 2 or not all(isinstance(v, (int, float)) for v in params):
            raise bad()
        if self.act in ("emptying", "washing"):
            raise locked("action locked")
        if self.job:
            self._finish(False, home=False)
        self.path, self.mopped = [], bytearray()
        self.target = tuple(params)
        self.act, self.queue = "goto", self._to(*params)
        self.goto_way = [(self.x, self.y)] + [p[:2] for p in self.queue]
        self._point()

    def do_app_spot(self, _):
        self._moves()
        x, y = self.x, self.y
        box = (x - 750, y - 750, x + 750, y + 750)
        self._start("spot", [box])

    def do_resume_segment_clean(self, _):
        self._continue("rooms")

    def do_resume_zoned_clean(self, _):
        self._continue("zones")

    def _continue(self, kind):
        self._moves()
        if not self.job or self.job.kind != kind:
            raise locked()
        self._resume()

    def do_stop_zoned_clean(self, _):
        self.do_app_stop(_)

    do_stop_segment_clean = do_stop_zoned_clean

    def do_test_sound_volume(self, _):
        pass  # it says something

    def do_find_me(self, _):
        self.locate_until = self.now + LOCATING

    # ---- As a routine's step ----

    def _routine(self, entry):
        """The settings a routine's step brings along."""
        for key, attr in (("fan_power", "fan"), ("water_box_mode", "water"), ("mop_mode", "route")):
            if isinstance(entry.get(key), int):
                setattr(self, attr, entry[key])
        self._tidy(["fan", "water", "route"])

    def _entries(self, params):
        params = params.get("data") if isinstance(params, dict) else params
        if not isinstance(params, list) or not params or not all(isinstance(e, dict) for e in params):
            raise bad()
        return params

    def do_do_scenes_app_start(self, params):
        self._routine(self._entries(params)[0])
        self.do_app_start([])

    def do_do_scenes_segments(self, params):
        entries = self._entries(params)
        rooms = [s.get("sid") if isinstance(s, dict) else s for e in entries for s in e.get("segs", [])]
        self._routine(entries[0])
        self.do_app_segment_clean([{"segments": rooms, "repeat": entries[0].get("repeat", 1)}])

    # ---- By hand ----

    def do_app_rc_start(self, _):
        self._moves()
        if self.act in ("emptying", "washing"):
            raise locked("action locked")
        if self.job:
            self._finish(False, home=False)
        if self.docked:  # it backs off the dock first
            self.path, self.mopped = [], bytearray()
            self.x += 400 * math.cos(math.radians(self.angle))
            self.y += 400 * math.sin(math.radians(self.angle))
        self.act, self.queue, self.rc_seq, self.rc_move = "remote", [], -1, None
        self.rc_heard = self.now
        self._point()

    def do_app_rc_move(self, params):
        move = params[0] if isinstance(params, list) and params else params
        try:
            omega, velocity = float(move["omega"]), float(move["velocity"])
            seq, duration = int(move["seqnum"]), float(move["duration"])
        except (TypeError, KeyError, ValueError):
            raise bad() from None
        if self.act != "remote":
            raise locked()
        self.rc_heard = self.now
        if seq <= self.rc_seq:
            return  # came late: a newer one has been followed already
        self.rc_seq = seq
        # rad/s and m/s; faster than the motors can is as fast as they can
        self.rc_move = (min(max(omega, -math.pi), math.pi), min(max(velocity, -0.3), 0.3), min(duration, 10000) / 1000)

    def do_app_rc_stop(self, _):
        self.rc_move = None

    def do_app_rc_end(self, _):
        if self.act == "remote":
            self.act, self.rc_move = "idle", None

    # ---- On the dock ----

    def _on_dock(self):
        if self.act != "charging" or self.job:
            raise locked()

    def do_app_start_collect_dust(self, _):
        self._on_dock()
        self.tasks = ["empty"]
        self._dock_next()

    def do_app_stop_collect_dust(self, _):
        if self.act == "emptying":
            self._dock_next()

    def do_app_start_wash(self, _):
        self._on_dock()
        self.tasks = ["wash", "dry"]
        self._dock_next()

    def do_app_stop_wash(self, _):
        if self.act == "washing":
            self.tasks = []
            self._dock_next()

    def do_app_set_dryer_status(self, params):
        params = params[0] if isinstance(params, list) and params else params
        if not isinstance(params, dict) or "status" not in params:
            raise bad()
        if params["status"]:
            self._on_dock()
            self.drying = float(self.dryer["on"]["dry_time"])
        elif self.drying:
            self.drying = 0.0
            if self.act == "charging":
                self.act, self.wait = "dry_stop", DRY_STOP

    def do_app_get_dryer_setting(self, _):
        return json.loads(json.dumps(self.dryer))

    def do_app_set_dryer_setting(self, params):
        params = params[0] if isinstance(params, list) and params else params
        if not isinstance(params, dict):
            raise bad()
        if "status" in params:
            self.dryer["status"] = int(params["status"])
        for part in ("on", "off"):
            self.dryer[part].update(params.get(part) or {})

    # ---- How it cleans ----

    def _one(self, params, allowed=None, name=None):
        value = params[0] if isinstance(params, list) and params else params
        if isinstance(value, dict) and name:
            value = value.get(name)
        if not isinstance(value, int) or isinstance(value, bool) or (allowed is not None and value not in allowed):
            raise bad()
        return value

    def _tidy(self, set_now):
        """No robot keeps a mix that makes no sense: what was set last wins, the others follow. Assumed."""
        special = {"fan": (106, 110), "water": (204, 209), "route": (302, 306)}
        for name in ("fan", "water", "route"):
            value = getattr(self, name)
            if name not in set_now and value in special[name] and not any(
                    getattr(self, n) in special[n] for n in set_now):
                setattr(self, name, {"fan": 102, "water": self._some_water(), "route": 300}[name])
        if "pure" in self.can and self.fan == 105 and self.water == 200:
            if "fan" in set_now:
                self.water = self._some_water()
            else:
                self.fan = 102

    def _some_water(self):
        return 235 if 235 in self.spec.water else 202

    def do_set_custom_mode(self, params):
        self.fan = self._one(params, self.fan_list)
        self._tidy(["fan"])

    def do_get_custom_mode(self, _):
        return [self.fan]

    def do_set_water_box_custom_mode(self, params):
        self.water = self._one(params, self.spec.water, "water_box_mode")
        self._tidy(["water"])

    def do_get_water_box_custom_mode(self, _):
        return [self.water]

    def do_set_mop_mode(self, params):
        self.route = self._one(params, self.spec.route)
        self._tidy(["route"])

    def do_get_mop_mode(self, _):
        return [self.route]

    def do_set_clean_motor_mode(self, params):
        mode = params[0] if isinstance(params, list) and params else params
        if not isinstance(mode, dict):
            raise bad()
        fan = self._one(mode.get("fan_power", self.fan), self.fan_list)
        water = self._one(mode.get("water_box_mode", self.water), self.spec.water)
        route = self._one(mode.get("mop_mode", self.route), self.spec.route)
        self.fan, self.water, self.route = fan, water, route
        self._tidy(["fan", "water", "route"])

    def do_get_customize_clean_mode(self, _):
        return [dict(self.custom[n]) for n in self.floor.rooms]

    def do_set_customize_clean_mode(self, params):
        # The whole table at once; each room needs its route, and one it isn't told a number of times for is
        # cleaned once.
        if not isinstance(params, list) or not all(
                isinstance(p, dict) and p.get("segment") in self.floor.rooms and "mop_mode" in p for p in params):
            raise bad()
        for n in self.floor.rooms:
            row = next((p for p in params if p["segment"] == n), None)
            if row is None:
                row = {"segment": n, "fan_power": 102, "water_box_mode": self._some_water(), "mop_mode": 300}
            old = {"segment": n, "fan_power": 102, "water_box_mode": self._some_water(), "mop_mode": 300,
                   "repeat": 1, "seq_type": 0}
            old.update((k, v) for k, v in row.items() if k in old)
            self.custom[n] = old

    # ---- Settings ----

    def do_get_sound_volume(self, _):
        return [self.volume]

    def do_change_sound_volume(self, params):
        self.volume = self._one(params, range(101))

    def do_get_led_status(self, _):
        return [self.led]

    def do_set_led_status(self, params):
        self.led = self._one(params, (0, 1))

    def do_get_carpet_mode(self, _):
        return [dict(self.carpet_mode)]

    def do_set_carpet_mode(self, params):
        params = params[0] if isinstance(params, list) and params else params
        if not isinstance(params, dict) or "enable" not in params:
            raise bad()
        self.carpet_mode.update((k, v) for k, v in params.items() if k in self.carpet_mode)

    def _span(self, params):
        if not isinstance(params, list) or len(params) != 4 or not all(isinstance(v, int) for v in params) or \
                not (0 <= params[0] < 24 and 0 <= params[2] < 24 and 0 <= params[1] < 60 and 0 <= params[3] < 60):
            raise bad()
        return params + [1]

    def _span_out(self, span, **more):
        keys = ("start_hour", "start_minute", "end_hour", "end_minute", "enabled")
        out = dict(zip(keys, span), **more)
        return out if "new" in self.can else [out]

    def do_get_dnd_timer(self, _):
        more = {"actions": dict(self.dnd_actions)} if "dust" in self.can else {}
        return self._span_out(self.dnd, **more)

    def do_set_dnd_timer(self, params):
        self.dnd = self._span(params)

    def do_close_dnd_timer(self, _):
        self.dnd[4] = 0

    def do_get_valley_electricity_timer(self, _):
        return self._span_out(self.valley)

    def do_set_valley_electricity_timer(self, params):
        self.valley = self._span(params)

    def do_close_valley_electricity_timer(self, _):
        self.valley[4] = 0

    # ---- Schedules ----
    #
    # Two kinds. Older robots keep the whole schedule and give it back (get_timer and so on). Newer ones,
    # which say so in local_info.featureset, keep it too but list only [id, "on", floor]; what it does is
    # in a record of the cloud. Asked in the other kind's way, they answer "timer type error".

    TIMER_KEYS = {"repeat", "water_box_mode", "segments", "mop_mode", "fan_power", "clean_mop", "map_index"}

    def _timer_kind(self, newer):
        if ("new" in self.can) != newer:
            raise bad("timer type error")

    def _add_timer(self, entry):
        try:
            key, (cron, (method, args)) = str(entry[0]), entry[1]
            if len(cron.split()) != 5 or method != "start_clean":
                raise ValueError
        except (TypeError, ValueError, IndexError, KeyError, AttributeError):
            raise bad() from None
        if "new" in self.can and not (isinstance(args, dict) and self.TIMER_KEYS <= set(args)):
            raise bad()  # it wants to be told everything
        self.timers = [t for t in self.timers if t[0] != key] + [[key, "on", [cron, [method, args]]]]

    def _turn_timer(self, row):
        if not isinstance(row, list) or len(row) != 2 or row[1] not in ("on", "off"):
            raise bad()
        for t in self.timers:
            if t[0] == str(row[0]):
                t[1] = row[1]
                return
        raise bad()

    def _drop_timer(self, params):
        keys = [str(p) for p in params] if isinstance(params, list) else []
        if not any(t[0] in keys for t in self.timers):
            raise bad()
        self.timers = [t for t in self.timers if t[0] not in keys]

    def do_get_timer(self, _):
        self._timer_kind(False)
        return json.loads(json.dumps(self.timers))

    def do_set_timer(self, params):
        self._timer_kind(False)
        self._add_timer(params[0] if isinstance(params, list) and params else None)

    def do_upd_timer(self, params):
        self._timer_kind(False)
        self._turn_timer(params)

    def do_del_timer(self, params):
        self._timer_kind(False)
        self._drop_timer(params)

    def do_get_server_timer(self, _):
        self._timer_kind(True)
        return [[key, on, what[1][1]["map_index"]] for key, on, what in self.timers]

    def do_set_server_timer(self, params):
        self._timer_kind(True)
        data = params.get("data") if isinstance(params, dict) else None
        self._add_timer(data[0] if isinstance(data, list) and data else None)

    def do_upd_server_timer(self, params):
        self._timer_kind(True)
        self._turn_timer(params[0] if isinstance(params, list) and params else None)

    def do_del_server_timer(self, params):
        self._timer_kind(True)
        self._drop_timer(params)

    def _timers(self, when):
        """Once a minute: minute, hour, day, month and weekday, each "*" or numbers and ranges."""
        def fits(field, value):
            for part in field.split(","):
                a, _, b = part.partition("-")
                if part in ("*", "?") or (a.isdigit() and int(a) <= value <= int(b if b.isdigit() else a)):
                    return True
            return False
        for t in list(self.timers):
            cron, (_, how) = t[2]
            minute, hour, day, month, weekday = cron.split()
            sunday = (when.tm_wday + 1) % 7
            if t[1] != "on" or not (fits(minute, when.tm_min) and fits(hour, when.tm_hour) and
                                    fits(day, when.tm_mday) and fits(month, when.tm_mon) and
                                    (fits(weekday, sunday) or (sunday == 0 and fits(weekday, 7)))):
                continue
            if day.isdigit():
                t[1] = "off"  # that was the one time
            how = how if isinstance(how, dict) else {}
            rooms = [int(r) for r in str(how.get("segments", "0")).split(",") if r.isdigit() and int(r)]
            if self.job:
                continue
            for key, attr in (("fan_power", "fan"), ("water_box_mode", "water"), ("mop_mode", "route")):
                if key in how:
                    setattr(self, attr, how[key])
            try:
                if rooms and "rooms" in self.can:
                    self.do_app_segment_clean([{"segments": rooms, "repeat": how.get("repeat", 1)}])
                else:
                    self.do_app_start([])
            except RobotError:
                pass  # it was busy at that time

    # ---- What it knows of itself ----

    def do_get_status(self, _):
        s = self._status()
        return [s]

    def do_get_prop(self, params):
        names = params if isinstance(params, list) else []
        if names != ["get_status"]:
            raise bad()
        return self.do_get_status([])

    def _status(self):
        job = self.job or self.last
        self.msg_seq = getattr(self, "msg_seq", 0) + 1
        s = {
            "msg_ver": 2, "msg_seq": self.msg_seq, "state": self.state, "battery": int(self.battery),
            "clean_time": int(job.seconds) if job else 0, "clean_area": int(job.area) if job else 0,
            "error_code": self.error, "map_present": 1,
            "in_cleaning": Job.KINDS[self.job.kind][4] if self.job else 0,
            "in_returning": int(self.act in ("returning", "to_wash")), "in_fresh_state": int(not self.job),
            "lab_status": 1 if self.spec.floors == 1 else 3, "fan_power": self.fan, "dnd_enabled": self.dnd[4],
            "map_status": self.flag << 2 | 3, "is_locating": int(self.now < self.locate_until),
            "lock_status": self.settings.get("child_lock_status", {}).get("lock_status", 0),
        }
        if "mop" in self.can:
            s.update(water_box_status=1, water_box_mode=self.water, water_box_carriage_status=1,
                     mop_forbidden_enable=1, water_shortage_status=0)
        if "new" in self.can:
            s.update(adbumper_status=[0, 0, 0], dock_type=self.spec.dock, dust_collection_status=0,
                     auto_dust_collection=0, avoid_count=0, mop_mode=self.route, debug_mode=0,
                     collision_avoid_status=self.settings.get("collision_avoid_status", {}).get("status", 0),
                     switch_map_mode=0, charge_status=int(self.act == "charging"), unsave_map_reason=0,
                     unsave_map_flag=-1, dock_error_status=self.dock_error)
        if "wash" in self.can:
            s.update(back_type=1 if self.act == "to_wash" else -1, wash_phase=12 if self.act == "washing" else 0,
                     wash_ready=1, wash_status=0, dry_status=int(self.drying > 0), rdt=int(self.drying),
                     in_warmup=0, distance_off=60, replenish_mode=0,
                     dust_collection_status=int(self.act == "emptying"),
                     auto_dust_collection=int(self.settings["dust_collection_switch_status"]["status"] > 0))
        if "camera" in self.can:
            s.update(camera_status=1457, is_exploring=0, home_sec_status=int(self.viewer is not None),
                     home_sec_enable_password=1)
        if "progress" in self.can:
            done = job.done / job.metres if job and job.metres else 0
            s.update(clean_percent=min(100, int(100 * done)), rss=2, common_status=2, corner_clean_mode=0,
                     last_clean_t=self.records[0]["end"] if self.records else 0, repeat=1, kct=0, subdivision_sets=0)
        if "dss" in self.can:
            # Two bits for each part of the dock: 0 it has none, 1 look at it, 2 all is well.
            t = self.tanks
            s["dss"] = t["clean_water"] << 2 | t["dirty_water"] << 4 | t["dust_bag"] << 6 | t["fluid"] << 10
        return s

    def do_resolve_error(self, params):
        self.error = 0

    def do_get_consumable(self, _):
        return [{k: int(v) for k, v in self.wear.items()}]

    def do_reset_consumable(self, params):
        name = params[0] if isinstance(params, list) and params else None
        if name not in self.wear:
            raise bad()
        self.wear[name] = 0

    def do_app_get_init_status(self, _):
        out = {
            "local_info": {"name": "custom_A.03.0069_CE", "bom": "A.03.0069", "location": "de", "language": "en",
                           "wifiplan": "", "timezone": self.timezone, "logserver": "awsde0.example.com",
                           "featureset": int("new" in self.can)},
            "feature_info": list(self.spec.ids),
            "status_info": {"state": self.state, "battery": int(self.battery), "in_cleaning": int(bool(self.job)),
                            "lock_status": 0, "lab_status": 1, "water_box_status": 0, "map_status": self.flag << 2 | 3},
        }
        if "new" in self.can:
            out.update(new_feature_info=self.spec.features, new_feature_info_str=self.spec.more)
        return [out]

    def do_get_network_info(self, _):
        return {"ssid": "Example Wi-Fi", "ip": self.ip, "mac": self.mac, "bssid": "02:00:5e:00:00:01", "rssi": -52}

    def do_get_serial_number(self, _):
        return [{"serial_number": self.serial}]

    def do_get_timezone(self, _):
        return [self.timezone]

    def do_get_fw_features(self, _):
        return list(self.spec.ids)

    def do_get_current_sound(self, _):
        return [{"sid_in_use": 109, "sid_version": 1, "sid_in_progress": 0, "location": "de", "bom": "A.03.0069",
                 "language": "en", "msg_ver": 2}]

    # ---- Maps ----

    def do_get_room_mapping(self, _):
        return [[r.number, r.iot_id, r.tag] for r in self.floor.rooms.values()]

    def do_get_multi_maps_list(self, _):
        maps = []
        for flag, f in enumerate(rrmap.FLOORS[:self.spec.floors]):
            m = {"mapFlag": flag, "add_time": 1735732800 + 86400 * flag, "length": len(f.name), "name": f.name,
                 "bak_maps": [{"mapFlag": flag + 4, "add_time": 1738411200}]}
            if "names" in self.can:
                m["rooms"] = [{"id": r.number, "tag": r.tag, "iot_name_id": r.iot_id, "iot_name": r.name}
                              for r in f.rooms.values()]
            maps.append(m)
        return [{"max_multi_map": 4 if self.spec.floors > 1 else 1, "max_bak_map": 1, "multi_map_count": len(maps),
                 "map_info": maps}]

    def do_load_multi_map(self, params):
        flag = self._one(params, range(self.spec.floors))
        if self.job or self.act not in ("charging", "idle"):
            raise locked()
        if flag != self.flag:
            self.load = (flag, self.now + LOAD_MAP)  # the status tells when it is done

    def _use_map(self, flag):
        """Carried to another floor, which has a dock of its own."""
        self.load = None
        self.flag = flag
        self.x, self.y = self.floor.charger
        self.angle = self.floor.charger_angle
        self.act, self.path, self.mopped, self.target = "charging", [], bytearray(), None

    def do_get_map_v1(self, _):
        if self.busy_maps or self.load:
            self.busy_maps = max(0, self.busy_maps - 1)
            return ["retry"]
        self.blob = self.map(self.now)
        return ["ok"]

    # ---- The past ----

    def _history(self):
        """Some weeks of cleans before today."""
        begin = self.now - 86400 * 24
        for i in range(12):
            begin += 86400 * self.random.choice((1, 2, 2, 3)) * 0.98
            job = Job("rooms" if i % 3 == 1 and "rooms" in self.can else "all", int(begin))
            floor = rrmap.FLOORS[0]
            job.rooms = self.random.sample(sorted(floor.rooms), 2) if job.kind == "rooms" else list(floor.rooms)
            full = i != 5
            job.area = int(sum(floor.rooms[n].area for n in job.rooms) * (1 if full else 0.4))
            job.seconds = int(job.area / 1e6 * 32)
            if begin + job.seconds >= self.now:
                break
            self._record(job, full, (52 if job.kind == "rooms" else 56) if full else 21, "dust" in self.can,
                         end=int(begin + job.seconds))
        self.total = [sum(r["duration"] for r in self.records) + 180 * 3600,
                      sum(r["area"] for r in self.records) + 9000 * 10 ** 6, len(self.records) + 160]

    def _record(self, job, complete, finish, dust, end=None):
        r = {"begin": job.begin, "end": int(self.now) if end is None else end, "duration": int(job.seconds),
             "area": int(job.area), "error": 0, "complete": int(complete), "start_type": 2,
             "clean_type": Job.KINDS[job.kind][5], "finish_reason": finish, "dust_collection_status": int(dust),
             "avoid_count": 0, "wash_count": job.washes, "map_flag": self.flag, "cleaned_area": int(job.area)}
        r["rooms"], r["boxes"] = list(job.rooms), list(job.boxes)  # for its map; not sent
        r["path"] = (list(self.path), bytes(self.mopped)) if end is None else None
        self.records.insert(0, r)
        for old in self.records[5:]:
            old["path"] = None
        if end is None:
            self.total[0] += r["duration"]
            self.total[1] += r["area"]
            self.total[2] += 1

    def do_get_clean_summary(self, _):
        ids = [r["begin"] for r in self.records[:RECORDS]]
        if "new" not in self.can:
            return [*self.total, ids]
        out = {"clean_time": self.total[0], "clean_area": self.total[1], "clean_count": self.total[2], "records": ids}
        if "dust" in self.can:
            out["dust_collection_count"] = self.wear["dust_collection_work_times"]
        return out

    def _find(self, params):
        if isinstance(params, dict) and "camera" in self.can:
            params = [params.get("start_time")]  # the newer way to say it
        wanted = params[0] if isinstance(params, list) and params else None
        for r in self.records:
            if r["begin"] == wanted:
                return r
        raise bad("no such record")

    def do_get_clean_record(self, params):
        r = self._find(params)
        if "new" not in self.can:
            return [[r[k] for k in ("begin", "end", "duration", "area", "error", "complete")]]
        return [{k: v for k, v in r.items() if k not in ("rooms", "boxes", "path")}]

    def do_get_clean_record_map(self, params):
        r = self._find(params)
        floor = rrmap.FLOORS[r["map_flag"]]
        points, mop = r["path"] or (None, None)
        if points is None:
            points = [p for n in r["rooms"] for p in floor.lanes(n)] or [p for b in r["boxes"] for p in floor.lanes(b)]
            mop = b"\1" * len(points)
        self.counter += 1
        self.blob = rrmap.encode(floor, r["map_flag"], self.counter, (*floor.charger, floor.charger_angle), points,
                                 rooms="rooms" in self.can, mop=mop if "mop" in self.can else None,
                                 active=sorted(r["rooms"]) if r["clean_type"] == 3 else ())
        return ["ok"]

    # ---- The camera -------------------------------------------------------------------------------
    #
    # Only the talk that sets a video call up: password, start, the address of a relay, then an offer, an
    # answer and candidates in both directions, each as JSON in base64. No picture ever comes.

    def _pin_ok(self, params):
        given = params.get("password") if isinstance(params, dict) else None
        if given != hashlib.md5(self.pin.encode()).hexdigest():
            raise RobotError(-10000, "incorrect old_password")

    def do_check_homesec_password(self, params):
        self._pin_ok(params)

    def do_get_homesec_connect_status(self, _):
        return {"status": 0 if self.viewer is None else 1, "client_id": self.viewer or "none"}

    def do_start_camera_preview(self, params):
        self._pin_ok(params)
        client = params.get("client_id")
        if not isinstance(client, str) or not client:
            raise bad()
        if self.viewer not in (None, client):
            raise locked("camera busy")  # Assumed: one at a time is sure, the words are not
        self.viewer, self.preview_quality = client, params.get("quality", "HD")
        self.turn_retries = TURN_RETRIES
        self.sdp = self.ice = None

    def do_stop_camera_preview(self, params):
        client = params.get("client_id") if isinstance(params, dict) else None
        if client in (None, self.viewer):
            self.viewer = self.sdp = self.ice = None

    def _watching(self):
        if self.viewer is None:
            raise locked("no preview")  # Assumed

    def do_switch_video_quality(self, params):
        self._watching()
        self.preview_quality = params.get("quality", "HD") if isinstance(params, dict) else "HD"

    def do_start_voice_chat(self, _):
        self._watching()

    do_stop_voice_chat = do_start_voice_chat

    def do_get_turn_server(self, _):
        if self.viewer is None or self.turn_retries > 0:
            self.turn_retries -= 1
            return {"url": "retry"}
        return {"url": "turn:turn.example.com:3478?transport=udp", "user": "sim:%d" % (int(self.now) + 86400),
                "pwd": base64.b64encode(hashlib.sha1(self.serial.encode()).digest()).decode()}

    @staticmethod
    def _unpack(text):
        try:
            return json.loads(base64.b64decode(text, validate=True))
        except (TypeError, ValueError):
            raise bad() from None

    def do_send_sdp_to_robot(self, params):
        self._watching()
        offer = self._unpack(params.get("app_sdp") if isinstance(params, dict) else None)
        if not isinstance(offer, dict) or offer.get("type") != "offer" or "v=0" not in str(offer.get("sdp")):
            raise bad()
        self.sdp, self.sdp_retries, self.ice_retries = self._answer(offer["sdp"]), SDP_RETRIES, ICE_RETRIES

    def _answer(self, offer):
        """An answer with the offer's parts in the offer's order, as WebRTC demands."""
        ufrag, pwd = "sim%d" % self.random.randrange(10), "%024x" % self.random.getrandbits(96)
        finger = ":".join("%02X" % self.random.getrandbits(8) for _ in range(32))
        lines = ["v=0", "o=- %d 2 IN IP4 127.0.0.1" % self.random.getrandbits(48), "s=-", "t=0 0"]
        kinds = [l.split()[0][2:] for l in offer.splitlines() if l.startswith("m=")]
        mids = [l[6:].strip() for l in offer.splitlines() if l.startswith("a=mid:")]
        lines.append("a=group:BUNDLE " + " ".join(mids))
        for kind, mid in zip(kinds, mids):
            codec = {"video": ("UDP/TLS/RTP/SAVPF 96", "a=rtpmap:96 H264/90000"),
                     "audio": ("UDP/TLS/RTP/SAVPF 111", "a=rtpmap:111 opus/48000/2")}.get(kind)
            lines += ["m=%s 9 %s" % (kind, codec[0] if codec else "UDP/DTLS/SCTP webrtc-datachannel"),
                      "c=IN IP4 0.0.0.0", "a=ice-ufrag:" + ufrag, "a=ice-pwd:" + pwd, "a=fingerprint:sha-256 " + finger,
                      "a=setup:active", "a=mid:" + mid]
            lines += ["a=sendrecv" if kind == "audio" else "a=sendonly", "a=rtcp-mux", codec[1]] if codec else \
                ["a=sctp-port:5000"]
        return base64.b64encode(json.dumps({"sdp": "\r\n".join(lines) + "\r\n", "type": "answer"}).encode()).decode()

    def do_get_device_sdp(self, _):
        self._watching()
        if self.sdp is None or self.sdp_retries > 0:
            self.sdp_retries -= 1
            return {"dev_sdp": "retry"}
        return {"dev_sdp": self.sdp}

    def do_send_ice_to_robot(self, params):
        self._watching()
        c = self._unpack(params.get("app_ice") if isinstance(params, dict) else None)
        if not isinstance(c, dict) or "candidate" not in c:
            raise bad()
        self.ice = (self.ice or 0) + 1

    def do_get_device_ice(self, _):
        self._watching()
        if self.sdp is None or self.ice_retries > 0:
            self.ice_retries -= 1
            return {"dev_ice": "retry"}
        # On the home network, and through the relay; both in address ranges that belong to nobody.
        found = ("candidate:1 1 udp 2130706431 %s 50000 typ host" % self.ip,
                 "candidate:2 1 udp 16777215 198.51.100.7 50001 typ relay raddr 0.0.0.0 rport 0")
        return {"dev_ice": [base64.b64encode(json.dumps(
            {"candidate": c, "sdpMid": "0", "sdpMLineIndex": 0}).encode()).decode() for c in found]}
