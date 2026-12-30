# SPDX-License-Identifier: GPL-3.0-or-later
"""A made-up home on two floors, and the map a robot sends of it.

    python3 tools/sim/rrmap.py [--floor N] [--out FILE] [--dump FILE]

Floor holds the rooms as a grid of 50 mm cells and finds ways through it,
for robot.py. encode() writes the robots' own map format ("RRMap"); --out
saves one as the robot would send it (gzipped), --dump lists what a map
file holds.

The format, little-endian throughout: a file header of 20 bytes ("rr", its
length, the length of the rest, version 1.x, the map's number and a counter
that grows with every map), then blocks of

    u16 type, u16 header length, u32 data length, the header's rest, data

and at the end a block with the SHA-1 of everything before it. Positions
are millimetres, y grows upwards, and the home lies somewhere around
(25600, 25600), which is where the robot stood when it began to map.

Standard library only: the web page's mock server uses this too.
"""

import argparse
import gzip
import hashlib
import struct
import sys
from collections import deque
from pathlib import Path

CELL = 50  # mm
RADIUS = 3  # cells a robot's middle keeps from walls: 175 mm, less what brushes past
LANE = 5  # cells between two lanes

OUTSIDE, WALL, FLOOR = 0, 1, 7  # the low three bits of a cell; the room's number is in the other five
PLAIN = 0xFF  # floor on a map without rooms

CHARGER, IMAGE, PATH, GOTO_PATH, GOTO_PREDICTED, ZONES, GOTO_TARGET, ROBOT = 1, 2, 3, 4, 5, 6, 7, 8
NO_GO, VIRTUAL_WALLS, ACTIVE_ROOMS, NO_MOP, CARPET, MOP_PATH, DIGEST = 9, 10, 11, 12, 17, 18, 1024
NAMES = {CHARGER: "charger", IMAGE: "image", PATH: "path", GOTO_PATH: "goto path", GOTO_PREDICTED: "predicted path",
         ZONES: "zones", GOTO_TARGET: "goto target", ROBOT: "robot", NO_GO: "no-go", VIRTUAL_WALLS: "virtual walls",
         ACTIVE_ROOMS: "active rooms", NO_MOP: "no-mop", CARPET: "carpet", MOP_PATH: "mop path", DIGEST: "digest"}

# Each floor in metres from its lower left corner. Rooms are (number, name, the id the account knows it by,
# what kind of room, x0, y0, x1, y1); between two rooms are 0.1 m of wall, and doors are cut through it.
# Furniture is a gap in the map: the robot sees its front and never what is behind.
GROUND = {
    "name": "Ground floor",
    "rooms": [
        (16, "Living room", "1200016", 1, 0.0, 0.0, 5.2, 4.4),
        (17, "Kitchen", "1200017", 14, 5.3, 0.0, 8.6, 3.0),
        (18, "Dining room", "1200018", 13, 8.7, 0.0, 11.4, 3.0),
        (19, "Hallway", "1200019", 9, 5.3, 3.1, 11.4, 4.4),
        (20, "Bedroom", "1200020", 2, 0.0, 4.5, 4.2, 8.2),
        (21, "Bathroom", "1200021", 15, 4.3, 4.5, 6.5, 7.0),
        (22, "Study", "1200022", 6, 6.6, 4.5, 11.4, 8.2),
    ],
    "doors": [
        (16, 5.2, 0.9, 5.3, 2.3),    # a wide opening to the kitchen
        (19, 5.2, 3.3, 5.3, 4.2),
        (18, 8.6, 1.0, 8.7, 1.9),
        (18, 9.6, 3.0, 10.5, 3.1),
        (20, 2.6, 4.4, 3.5, 4.5),
        (21, 5.4, 4.4, 6.2, 4.5),
        (22, 8.0, 4.4, 8.9, 4.5),
    ],
    "furniture": [
        (0.0, 1.2, 0.95, 3.4),       # sofa
        (4.7, 0.0, 5.2, 0.6),
        (7.95, 0.0, 8.6, 2.2),       # kitchen units
        (5.3, 0.0, 6.6, 0.5),
        (9.7, 1.2, 9.8, 1.3), (10.6, 1.2, 10.7, 1.3), (9.7, 2.0, 9.8, 2.1), (10.6, 2.0, 10.7, 2.1),  # table legs
        (0.0, 5.6, 0.12, 5.7), (2.0, 5.6, 2.12, 5.7), (0.0, 7.4, 0.12, 7.5), (2.0, 7.4, 2.12, 7.5),  # bed legs
        (3.5, 7.0, 4.2, 8.2),        # wardrobe
        (4.3, 6.2, 6.5, 7.0),        # bath
        (6.6, 7.5, 9.0, 8.2),        # desk
        (11.0, 5.0, 11.4, 7.0),      # shelves
    ],
    "carpets": [(1.6, 1.1, 4.0, 3.3), (7.4, 5.4, 9.8, 7.0)],
    "charger": (10.9, 3.35, 90),
    "no_go": [(10.2, 7.3, 11.4, 8.2)],
    "no_mop": [(1.5, 1.0, 4.1, 3.4)],
    "walls": [(6.65, 2.6, 7.9, 2.6)],
}
UPSTAIRS = {
    "name": "Upstairs",
    "rooms": [
        (16, "Main bedroom", "1200031", 2, 0.0, 0.0, 4.6, 4.2),
        (17, "Kids' room", "1200032", 5, 4.7, 0.0, 8.8, 3.0),
        (18, "Landing", "1200033", 9, 4.7, 3.1, 8.8, 4.2),
        (19, "Bathroom", "1200034", 15, 0.0, 4.3, 3.4, 6.6),
        (20, "Guest room", "1200035", 3, 3.5, 4.3, 8.8, 7.4),
    ],
    "doors": [
        (16, 4.6, 3.2, 4.7, 4.1),
        (17, 6.2, 3.0, 7.1, 3.1),
        (19, 2.2, 4.2, 3.0, 4.3),
        (20, 7.0, 4.2, 7.9, 4.3),
    ],
    "furniture": [
        (0.0, 1.0, 0.12, 1.1), (2.1, 1.0, 2.2, 1.1), (0.0, 2.8, 0.12, 2.9), (2.1, 2.8, 2.2, 2.9),
        (3.9, 0.0, 4.6, 2.0),
        (7.9, 0.0, 8.8, 1.9),
        (0.0, 5.7, 1.7, 6.6),
        (3.5, 6.6, 5.4, 7.4),
    ],
    "carpets": [(5.2, 0.6, 7.2, 2.4)],
    "charger": (5.1, 3.35, 90),
    "no_go": [(8.0, 3.1, 8.8, 3.9)],   # the stairs
    "no_mop": [],
    "walls": [],
}
MARGIN = 0.3  # m of nothing around the home


class Room:
    def __init__(self, number, name, iot_id, tag):
        self.number, self.name, self.iot_id, self.tag = number, name, iot_id, tag
        self.area = 0  # mm2 of floor


class Floor:
    """One floor: its cells, and ways through it."""

    def __init__(self, plan):
        self.name = plan["name"]
        cells = lambda m: round(m * 1000 / CELL)  # noqa: E731
        edge = cells(MARGIN)
        width = max(r[6] for r in plan["rooms"])
        height = max(r[7] for r in plan["rooms"])
        self.width, self.height = cells(width) + 2 * edge, cells(height) + 2 * edge
        # The charger is near where the robot began to map.
        cx, cy, self.charger_angle = plan["charger"]
        self.left = 25600 // CELL - cells(cx) - edge
        self.top = 25500 // CELL - cells(cy) - edge
        self.edge = edge
        self.grid = bytearray(self.width * self.height)
        self.carpet = bytearray(self.width * self.height)
        self.rooms = {}
        for number, name, iot_id, tag, *box in plan["rooms"]:
            self.rooms[number] = Room(number, name, iot_id, tag)
            x0, y0, x1, y1 = (cells(v) + edge for v in box)
            self._fill(x0 - 2, y0 - 2, x1 + 2, y1 + 2, WALL, only=OUTSIDE)
        for number, _, _, _, *box in plan["rooms"]:
            self._fill(*(cells(v) + edge for v in box), number << 3 | FLOOR)
        for number, *box in plan["doors"]:
            self._fill(*(cells(v) + edge for v in box), number << 3 | FLOOR)
        for box in plan["furniture"]:
            x0, y0, x1, y1 = (cells(v) + edge for v in box)
            self._fill(x0, y0, x1, y1, WALL)
            self._fill(x0 + 1, y0 + 1, x1 - 1, y1 - 1, OUTSIDE)
        for box in plan["carpets"]:
            self._fill(*(cells(v) + edge for v in box), 1, grid=self.carpet)
        for number, room in self.rooms.items():
            room.area = self.grid.count(number << 3 | FLOOR) * CELL * CELL
        self.area = sum(r.area for r in self.rooms.values())
        self.charger = self._mm(cx, cy)
        self.no_go = [self._box(*b) for b in plan["no_go"]]
        self.no_mop = [self._box(*b) for b in plan["no_mop"]]
        self.walls = [self._mm(*w[:2]) + self._mm(*w[2:]) for w in plan["walls"]]
        self._masks = {}
        self._lanes = {}
        self._images = {}

    def _mm(self, x, y):
        """Metres in the plan to millimetres on the map."""
        return round(x * 1000) + (self.left + self.edge) * CELL, round(y * 1000) + (self.top + self.edge) * CELL

    def _box(self, x0, y0, x1, y1):
        return self._mm(x0, y0) + self._mm(x1, y1)

    def _fill(self, x0, y0, x1, y1, value, only=None, grid=None):
        grid = self.grid if grid is None else grid
        for y in range(max(y0, 0), min(y1, self.height)):
            for i in range(y * self.width + max(x0, 0), y * self.width + min(x1, self.width)):
                if only is None or grid[i] == only:
                    grid[i] = value

    def cell(self, x, y):
        return int(x // CELL) - self.left, int(y // CELL) - self.top

    def mm(self, col, row):
        """The middle of a cell."""
        return (self.left + col) * CELL + CELL // 2, (self.top + row) * CELL + CELL // 2

    def room_at(self, x, y):
        """The number of the room at this place, or 0."""
        col, row = self.cell(x, y)
        if not (0 <= col < self.width and 0 <= row < self.height):
            return 0
        c = self.grid[row * self.width + col]
        return c >> 3 if c & 7 == FLOOR else 0

    # ---- Where a robot can be ------------------------------------------------------------

    def mask(self, mop=False):
        """For each row a number whose bit n says that the robot's middle can be in column n."""
        if mop in self._masks:
            return self._masks[mop]
        w = self.width
        blocked = [sum(1 << x for x in range(w) if self.grid[y * w + x] & 7 != FLOOR) for y in range(self.height)]
        for x0, y0, x1, y1 in self.no_go + (self.no_mop if mop else []):
            (c0, r0), (c1, r1) = self.cell(x0, y0), self.cell(x1, y1)
            for y in range(max(r0, 0), min(r1, self.height)):
                blocked[y] |= (1 << min(c1, w)) - (1 << max(c0, 0))
        for x0, y0, x1, y1 in self.walls:
            for col, row in self._line(self.cell(x0, y0), self.cell(x1, y1)):
                blocked[row] |= 1 << col
        wide = []
        for b in blocked:
            for i in range(1, RADIUS + 1):
                b |= blocked[len(wide)] << i | blocked[len(wide)] >> i
            wide.append(b)
        full = (1 << w) - 1
        free = []
        for y in range(self.height):
            b = 0
            for k in range(y - RADIUS, y + RADIUS + 1):
                b |= wide[k] if 0 <= k < self.height else full
            free.append(~b & full)
        # Leave out pockets it can't get to from the dock.
        reach = [0] * self.height
        start = self._nearest(free, *self.cell(*self.charger))
        todo = deque([start])
        reach[start[1]] |= 1 << start[0]
        while todo:
            c, r = todo.popleft()
            for c2, r2 in ((c + 1, r), (c - 1, r), (c, r + 1), (c, r - 1)):
                if free[r2] >> c2 & 1 and not reach[r2] >> c2 & 1:
                    reach[r2] |= 1 << c2
                    todo.append((c2, r2))
        self._masks[mop] = reach
        return reach

    def _nearest(self, mask, col, row):
        """The free cell nearest to this one."""
        best = None
        for far in range(max(self.width, self.height)):
            for r in {row - far, row + far} | (set(range(row - far, row + far + 1)) if far else set()):
                if not 0 <= r < self.height:
                    continue
                cols = range(col - far, col + far + 1) if abs(r - row) == far else (col - far, col + far)
                for c in cols:
                    if 0 <= c < self.width and mask[r] >> c & 1:
                        d = (c - col) ** 2 + (r - row) ** 2
                        if best is None or d < best[0]:
                            best = (d, c, r)
            if best and best[0] <= far * far:
                break
        return best[1], best[2]

    @staticmethod
    def _line(a, b):
        """The cells on a straight line."""
        n = max(abs(b[0] - a[0]), abs(b[1] - a[1]))
        for i in range(n + 1):
            yield round(a[0] + (b[0] - a[0]) * i / (n or 1)), round(a[1] + (b[1] - a[1]) * i / (n or 1))

    def _clear(self, mask, a, b):
        return all(mask[r] >> c & 1 for c, r in self._line(a, b))

    def _way(self, mask, a, b):
        """Cells from a to b around the walls, as few turns as a robot would take."""
        if self._clear(mask, a, b):
            return [b]
        came = {b: None}  # from the end, so that following it gives the way in order
        todo = deque([b])
        while todo and a not in came:
            c, r = todo.popleft()
            for n in ((c + 1, r), (c - 1, r), (c, r + 1), (c, r - 1),
                      (c + 1, r + 1), (c - 1, r - 1), (c + 1, r - 1), (c - 1, r + 1)):
                if n not in came and mask[n[1]] >> n[0] & 1:
                    came[n] = (c, r)
                    todo.append(n)
        cells = [a]
        while came.get(cells[-1]):
            cells.append(came[cells[-1]])
        out, at = [], 0
        while at < len(cells) - 1:
            # As far ahead as it can see, looking in growing steps.
            far, step = at + 1, 1
            while far + step < len(cells) and self._clear(mask, cells[at], cells[far + step]):
                far += step
                step *= 2
            out.append(cells[far])
            at = far
        return out

    def way(self, a, b, mop=False):
        """Points (mm) to drive from a to b, without a itself. Both are moved to where the robot can be."""
        mask = self.mask(mop)
        return [self.mm(*p) for p in self._way(mask, self._nearest(mask, *self.cell(*a)),
                                               self._nearest(mask, *self.cell(*b)))]

    def can_be(self, x, y):
        col, row = self.cell(x, y)
        return 0 <= row < self.height and col >= 0 and bool(self.mask()[row] >> col & 1)

    def lanes(self, where, mop=False):
        """The way to clean a room (its number) or a box (mm): points from its first lane to its last."""
        key = (where, mop)
        if key in self._lanes:
            return self._lanes[key]
        mask = self.mask(mop)
        if isinstance(where, int):
            inside = lambda c, r: self.grid[r * self.width + c] >> 3 == where  # noqa: E731
            cells = [i for i, c in enumerate(self.grid) if c >> 3 == where and c & 7 == FLOOR]
            r0, r1 = (cells[0] // self.width, cells[-1] // self.width) if cells else (0, -1)
        else:
            (c0, r0), (c1, r1) = self.cell(*where[:2]), self.cell(*where[2:])
            r0, r1 = max(r0, 0), min(r1, self.height - 1)
            inside = lambda c, r: c0 <= c <= c1  # noqa: E731
        spans = []  # (row, first, last) of every free stretch
        for row in range(r0, r1 + 1):
            start = None
            for c in range(self.width + 1):
                ok = c < self.width and mask[row] >> c & 1 and inside(c, row)
                if ok and start is None:
                    start = c
                elif not ok and start is not None:
                    spans.append((row, start, c - 1))
                    start = None
        rows = sorted({s[0] for s in spans})
        keep = rows[::LANE] + ([rows[-1]] if rows and rows[-1] not in rows[::LANE] else [])
        spans = [s for s in spans if s[0] in keep]
        points, at = [], None
        while spans:
            # The nearest end of a stretch not driven yet: that makes the usual back and forth.
            def cost(s):
                return min(abs(s[1] - at[0]), abs(s[2] - at[0])) + 3 * abs(s[0] - at[1]) if at else s[0] * 1000 + s[1]
            s = min(spans, key=cost)
            spans.remove(s)
            a, b = (s[1], s[0]), (s[2], s[0])
            if at and abs(b[0] - at[0]) < abs(a[0] - at[0]):
                a, b = b, a
            points += self._way(mask, at, a) if at else [a]
            if b != a:
                points.append(b)
            at = b
        self._lanes[key] = [self.mm(*p) for p in points]
        return self._lanes[key]

    # ---- As blocks of a map ---------------------------------------------------------------

    def image(self, rooms):
        """The image block, the same for every map of this floor."""
        if rooms not in self._images:
            cells, extra = bytes(self.grid), b""
            if rooms:
                extra = struct.pack("<I", len(self.rooms))
            else:
                cells = bytes(c if c in (OUTSIDE, WALL) else PLAIN for c in cells)
            head = extra + struct.pack("<4i", self.top, self.left, self.height, self.width)
            self._images[rooms] = block(IMAGE, head, cells)
        return self._images[rooms]


FLOORS = [Floor(GROUND), Floor(UPSTAIRS)]


def block(kind, head, data):
    return struct.pack("<HHI", kind, 8 + len(head), len(data)) + head + data


def _u16(values):
    # Positions are millimetres in 16 bits; anything outside would be an error of ours.
    return struct.pack("<%dH" % len(values), *(round(v) for v in values))


def _shapes(kind, shapes):
    return block(kind, struct.pack("<I", len(shapes)), b"".join(_u16(s) for s in shapes))


def corners(box):
    """The four corners of a box, as no-go and no-mop zones are sent."""
    x0, y0, x1, y1 = box
    return x0, y0, x0, y1, x1, y1, x1, y0


def _pose(kind, x, y, angle):
    return block(kind, b"", struct.pack("<3i", round(x), round(y), round(angle)))


def _path(kind, points, angle=0):
    data = _u16([v for p in points for v in p[:2]])
    return block(kind, struct.pack("<3I", len(points), 4, round(angle) % 360), data)


def encode(floor, flag, counter, robot=None, path=(), rooms=True, mop=None, active=(), zones=(), target=None,
           goto=None, carpets=True, compress=True):
    """A map as the robot sends it.

    robot is (x, y, angle), path the points driven, mop one byte for each of
    them (1: with the mop) or None for robots that don't tell, active the
    numbers of the rooms being cleaned, zones boxes (x0, y0, x1, y1),
    target a point the robot was sent to and goto the way there.
    """
    blocks = [floor.image(rooms), _pose(CHARGER, *floor.charger, floor.charger_angle)]
    if robot:
        blocks.append(_pose(ROBOT, *robot))
    blocks.append(_path(PATH, path, robot[2] if robot else 0))
    if goto:
        blocks.append(_path(GOTO_PREDICTED, goto))
    if zones:
        blocks.append(_shapes(ZONES, zones))
    if target:
        blocks.append(block(GOTO_TARGET, b"", _u16(target)))
    blocks.append(_shapes(NO_GO, [corners(b) for b in floor.no_go]))
    blocks.append(_shapes(VIRTUAL_WALLS, floor.walls))
    if active:
        blocks.append(block(ACTIVE_ROOMS, struct.pack("<I", len(active)), bytes(active)))
    if mop is not None:
        blocks.append(_shapes(NO_MOP, [corners(b) for b in floor.no_mop]))
        if carpets:
            blocks.append(block(CARPET, b"", bytes(floor.carpet)))
        blocks.append(block(MOP_PATH, struct.pack("<I", len(mop)), bytes(mop)))
    body = b"".join(blocks)
    size = len(body) + 8 + 20
    out = b"rr" + struct.pack("<HIHHII", 20, size, 1, 1, flag, counter) + body + struct.pack("<HHI", DIGEST, 8, 20)
    out += hashlib.sha1(out).digest()
    return gzip.compress(out, 5, mtime=0) if compress else out


def blocks_of(data):
    """(type, header after its first 8 bytes, data) of each block of a map file, gzipped or not."""
    if data[:2] == b"\x1f\x8b":
        data = gzip.decompress(data)
    if data[:2] != b"rr":
        raise ValueError("not a map")
    at = struct.unpack_from("<H", data, 2)[0]
    while at < len(data):
        kind, head, size = struct.unpack_from("<HHI", data, at)
        if head < 8 or at + head + size > len(data):
            raise ValueError("block %d at %d does not fit" % (kind, at))
        yield kind, data[at + 8:at + head], data[at + head:at + head + size]
        at += head + size


def main():
    ap = argparse.ArgumentParser(description="Maps of the simulated home.")
    ap.add_argument("--floor", type=int, default=0, choices=range(len(FLOORS)))
    ap.add_argument("--out", type=Path, help="save the floor's map, with every room driven")
    ap.add_argument("--dump", type=Path, help="list the blocks of this map file")
    args = ap.parse_args()
    if args.dump:
        for kind, head, data in blocks_of(args.dump.read_bytes()):
            print("%5d %-15s header %-32s data %d bytes" % (kind, NAMES.get(kind, "?"), head.hex(), len(data)))
        return 0
    floor = FLOORS[args.floor]
    points = [p for n in floor.rooms for p in floor.lanes(n)]
    out = encode(floor, args.floor, 1, (*floor.charger, floor.charger_angle), points, mop=bytes(len(points)))
    if args.out:
        args.out.write_bytes(out)
    print("%s: %d x %d cells, %d rooms, %.1f m2, %d bytes" % (floor.name, floor.width, floor.height,
                                                              len(floor.rooms), floor.area / 1e6, len(out)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
