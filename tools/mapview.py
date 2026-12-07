#!/usr/bin/env python3
"""mapview.py - reference reader for BlackDeck map packs (.bdm, see docs/MAPS.md).

Written independently of tools/mkmaps.py (it shares no code with it), using only the
Python standard library, so it can be used to verify the converter.

  Render what the 320x240 screen would show to a PNG:

    python3 tools/mapview.py PACK.bdm [PACK.bdm ...] --lat 47.141 --lon 9.521 \
        --ppd 20000 --out vaduz.png [--scale 3] [--list] [--level N]

  The level is chosen from --ppd (pixels per degree of latitude) exactly as the
  firmware does; packs of other levels are ignored.

  Validate packs and print statistics:

    python3 tools/mapview.py --check PACK.bdm [PACK.bdm ...] [--borders]

  --borders also verifies that every line leaving a tile continues in the
  neighbouring tile (slow on big packs).
"""

import argparse
import array
import itertools
import math
import struct
import sys
import unicodedata
import zlib

# ----------------------------------------------------------------------------------
# Format (docs/MAPS.md)
# ----------------------------------------------------------------------------------

HEADER = struct.Struct("<4sBBHiiHHI8s")     # 32 bytes
TILE_SIZE = {0: 512, 1: 64, 2: 8, 3: 2}     # tile size in 1/64 degree, per level
TILE_UNITS = 4096
SLACK_LO, SLACK_HI = -200, 4300             # where line coordinates are expected to stay

LINE_NAMES = {
    1: "shore", 2: "river", 3: "stream", 4: "border", 5: "railway", 6: "motorway",
    7: "trunk", 8: "primary", 9: "secondary", 10: "tertiary", 11: "street",
    12: "service", 13: "track", 14: "path", 15: "ferry", 16: "cable car",
}
POINT_NAMES = {
    32: "city", 33: "town", 34: "village", 35: "hamlet", 36: "peak", 37: "pass",
    38: "hut", 39: "station",
}


class FormatError(Exception):
    pass


def level_for_ppd(ppd):
    """Level the firmware uses at a zoom, or None below the range of the packs."""
    if ppd < 12:
        return None
    if ppd < 250:
        return 0
    if ppd < 1500:
        return 1
    if ppd < 8000:
        return 2
    return 3


class Pack:
    """One open .bdm file."""

    def __init__(self, path):
        self.path = path
        self.file = open(path, "rb")
        self.file.seek(0, 2)
        self.file_size = self.file.tell()
        self.file.seek(0)
        raw = self.file.read(HEADER.size)
        if len(raw) < HEADER.size:
            raise FormatError("file shorter than the header")
        (magic, self.level, self.flags, self.size, self.x0, self.y0,
         self.nx, self.ny, self.tile_count, name) = HEADER.unpack(raw)
        if magic != b"BDM1":
            raise FormatError("bad magic %r" % magic)
        self.name = name.rstrip(b"\0").decode("utf-8", "replace")
        self.data_start = HEADER.size + 8 * self.nx * self.ny

    def index_entry(self, col, row):
        """(offset, length) of a tile, (0, 0) when empty or outside the grid."""
        i = col - self.x0
        j = row - self.y0
        if not (0 <= i < self.nx and 0 <= j < self.ny):
            return 0, 0
        self.file.seek(HEADER.size + 8 * (j * self.nx + i))
        return struct.unpack("<II", self.file.read(8))

    def tile(self, col, row):
        """Raw bytes of a tile (empty bytes when there is none)."""
        offset, length = self.index_entry(col, row)
        if offset == 0:
            return b""
        self.file.seek(offset)
        return self.file.read(length)

    def degrees_per_unit(self):
        return self.size / 64.0 / TILE_UNITS


def parse_tile(data):
    """Decode the records of a tile.

    Yields ("L", class, xs, ys, name, has_name) for lines and
    ("P", class, x, y, value, name) for points; names are bytes.
    Raises FormatError when the data does not parse exactly to its end."""
    pos = 0
    end = len(data)
    while pos < end:
        cls = data[pos]
        if cls & 0x7F < 32:
            if pos + 7 > end:
                raise FormatError("line header cut short at byte %d" % pos)
            n, x, y = struct.unpack_from("<Hhh", data, pos + 1)
            if n < 2:
                raise FormatError("line with %d points at byte %d" % (n, pos))
            pos += 7
            if pos + 2 * (n - 1) > end:
                raise FormatError("line steps cut short at byte %d" % pos)
            steps = array.array("b")
            steps.frombytes(data[pos:pos + 2 * (n - 1)])
            pos += 2 * (n - 1)
            xs = list(itertools.accumulate(steps[0::2], initial=x))
            ys = list(itertools.accumulate(steps[1::2], initial=y))
            name = b""
            if cls & 0x80:
                if pos >= end or pos + 1 + data[pos] > end:
                    raise FormatError("line name cut short at byte %d" % pos)
                name = data[pos + 1:pos + 1 + data[pos]]
                pos += 1 + len(name)
            yield ("L", cls & 0x7F, xs, ys, name, bool(cls & 0x80))
        else:
            if cls & 0x80:
                raise FormatError("point class %d with bit 7 set at byte %d" % (cls, pos))
            if pos + 8 > end:
                raise FormatError("point record cut short at byte %d" % pos)
            x, y, value, length = struct.unpack_from("<hhhB", data, pos + 1)
            pos += 8
            if pos + length > end:
                raise FormatError("point name cut short at byte %d" % pos)
            yield ("P", cls, x, y, value, data[pos:pos + length])
            pos += length


# ----------------------------------------------------------------------------------
# --check
# ----------------------------------------------------------------------------------

def clip_range(ax, ay, bx, by, lo, hi):
    """Part (t0, t1) of the segment a-b inside the square lo..hi, or None."""
    t0, t1 = 0.0, 1.0
    for d, a in ((bx - ax, ax), (by - ay, ay)):
        if d == 0:
            if a < lo or a > hi:
                return None
            continue
        ta, tb = (lo - a) / d, (hi - a) / d
        if ta > tb:
            ta, tb = tb, ta
        t0, t1 = max(t0, ta), min(t1, tb)
        if t0 > t1:
            return None
    return t0, t1


def point_segment_distance(px, py, ax, ay, bx, by):
    dx, dy = bx - ax, by - ay
    d2 = dx * dx + dy * dy
    t = 0.0 if d2 == 0 else max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / d2))
    return math.hypot(px - ax - t * dx, py - ay - t * dy)


class BorderChecker:
    """Checks that a line leaving a tile is also present in the tile it enters, and
    that the two copies meet: the point where the line crosses the border must lie
    within one unit of a line of the same class in the neighbouring tile."""

    CACHE_TILES = 4000

    def __init__(self, pack):
        self.pack = pack
        self.cache = {}
        self.crossings = 0
        self.at_pack_edge = 0
        self.failures = []
        self.max_gap = 0.0

    def lines(self, col, row):
        """Lines of a tile as {class: [(xs, ys, xmin, xmax, ymin, ymax), ...]}."""
        key = (col, row)
        got = self.cache.get(key)
        if got is None:
            if len(self.cache) >= self.CACHE_TILES:
                self.cache.pop(next(iter(self.cache)))
            got = {}
            for rec in parse_tile(self.pack.tile(col, row)):
                if rec[0] == "L":
                    xs, ys = rec[2], rec[3]
                    got.setdefault(rec[1], []).append(
                        (xs, ys, min(xs), max(xs), min(ys), max(ys)))
            self.cache[key] = got
        return got

    def gap(self, col, row, cls, px, py):
        """Distance from a point to the nearest line of a class in a tile."""
        best = float("inf")
        for xs, ys, x_lo, x_hi, y_lo, y_hi in self.lines(col, row).get(cls, ()):
            if px < x_lo - 1 or px > x_hi + 1 or py < y_lo - 1 or py > y_hi + 1:
                continue
            for i in range(len(xs) - 1):
                d = point_segment_distance(px, py, xs[i], ys[i], xs[i + 1], ys[i + 1])
                if d < best:
                    best = d
        return best

    def check_tile(self, col, row):
        pack = self.pack
        for cls, records in self.lines(col, row).items():
            for xs, ys, x_lo, x_hi, y_lo, y_hi in records:
                if x_lo >= 0 and x_hi <= TILE_UNITS and y_lo >= 0 and y_hi <= TILE_UNITS:
                    continue
                for i in range(len(xs) - 1):
                    ax, ay, bx, by = xs[i], ys[i], xs[i + 1], ys[i + 1]
                    if (0 <= ax <= TILE_UNITS and 0 <= bx <= TILE_UNITS
                            and 0 <= ay <= TILE_UNITS and 0 <= by <= TILE_UNITS):
                        continue
                    t = clip_range(ax, ay, bx, by, 0, TILE_UNITS)
                    if t is None or t[1] <= t[0]:
                        continue
                    length = math.hypot(bx - ax, by - ay)
                    # Where the segment enters (t0) and leaves (t1) the tile.
                    for tc, outward in ((t[0], -1), (t[1], 1)):
                        if not 0 < tc < 1:
                            continue
                        px = ax + tc * (bx - ax)
                        py = ay + tc * (by - ay)
                        # A point just outside tells which neighbour is entered.
                        qx = px + outward * 0.01 * (bx - ax) / length
                        qy = py + outward * 0.01 * (by - ay) / length
                        ncol = col + math.floor(qx / TILE_UNITS)
                        nrow = row + math.floor(qy / TILE_UNITS)
                        self.crossings += 1
                        if not (0 <= ncol - pack.x0 < pack.nx and 0 <= nrow - pack.y0 < pack.ny):
                            self.at_pack_edge += 1
                            continue
                        gap = self.gap(ncol, nrow, cls,
                                       px - (ncol - col) * TILE_UNITS,
                                       py - (nrow - row) * TILE_UNITS)
                        self.max_gap = max(self.max_gap, min(gap, 1e9))
                        if gap > 1.0:
                            self.failures.append(
                                "tile %d,%d class %d: line leaving at %.1f,%.1f has no "
                                "continuation in tile %d,%d (nearest %.1f units)"
                                % (col, row, cls, px, py, ncol, nrow, gap))


def check_pack(path, borders):
    """Validate one pack and print its statistics. Returns True when it is valid."""
    print("%s" % path)
    errors = []
    warnings = []

    def error(text):
        if len(errors) < 20:
            errors.append(text)
        elif len(errors) == 20:
            errors.append("... more errors not shown")

    try:
        pack = Pack(path)
    except (OSError, FormatError) as e:
        print("  ERROR: %s" % e)
        return False

    if pack.level not in TILE_SIZE:
        error("level %d is not 0..3" % pack.level)
    elif pack.size != TILE_SIZE[pack.level]:
        error("tile size %d does not match level %d" % (pack.size, pack.level))
    if pack.flags != 0:
        error("flags are %d, expected 0" % pack.flags)
    if pack.data_start > pack.file_size:
        print("  ERROR: the index (%d x %d tiles) does not fit the file" % (pack.nx, pack.ny))
        return False
    if pack.size:
        if pack.x0 < 0 or (pack.x0 + pack.nx) * pack.size > 360 * 64:
            error("columns %d..%d outside the world" % (pack.x0, pack.x0 + pack.nx - 1))
        if pack.y0 < 0 or (pack.y0 + pack.ny) * pack.size > 180 * 64:
            error("rows %d..%d outside the world" % (pack.y0, pack.y0 + pack.ny - 1))

    # Index: every tile inside the file, after the index, not overlapping another.
    pack.file.seek(HEADER.size)
    index = array.array("I")
    index.frombytes(pack.file.read(8 * pack.nx * pack.ny))
    if sys.byteorder != "little":
        index.byteswap()
    tiles = []                          # (offset, length, col, row)
    for slot in range(pack.nx * pack.ny):
        offset, length = index[2 * slot], index[2 * slot + 1]
        col, row = pack.x0 + slot % pack.nx, pack.y0 + slot // pack.nx
        if offset == 0:
            if length != 0:
                error("tile %d,%d: empty (offset 0) but length %d" % (col, row, length))
            continue
        if length == 0:
            error("tile %d,%d: offset %d with length 0" % (col, row, offset))
        if offset < pack.data_start or offset + length > pack.file_size:
            error("tile %d,%d: bytes %d..%d outside the tile data"
                  % (col, row, offset, offset + length))
            continue
        tiles.append((offset, length, col, row))
    tiles.sort()
    covered = 0
    for i, (offset, length, col, row) in enumerate(tiles):
        covered += length
        if i and offset < tiles[i - 1][0] + tiles[i - 1][1]:
            error("tile %d,%d overlaps tile %d,%d in the file"
                  % (col, row, tiles[i - 1][2], tiles[i - 1][3]))
    if len(tiles) != pack.tile_count:
        error("header says %d non-empty tiles, the index has %d"
              % (pack.tile_count, len(tiles)))
    unused = pack.file_size - pack.data_start - covered
    if unused and not errors:
        warnings.append("%d bytes of tile data are not referenced by the index" % unused)

    # Tiles: every record parses, classes ascending, coordinates sane, names UTF-8.
    records = {}
    points = {}
    size_by_class = {}
    named = {}
    largest = (0, 0, 0)
    x_range = [0, 0]
    y_range = [0, 0]
    outside_slack = 0
    repeated = 0
    for offset, length, col, row in tiles:
        if length > largest[0]:
            largest = (length, col, row)
        pack.file.seek(offset)
        data = pack.file.read(length)
        where = "tile %d,%d" % (col, row)
        previous = 0
        try:
            for rec in parse_tile(data):
                cls = rec[1]
                if cls < previous:
                    error("%s: class %d after class %d, not sorted" % (where, cls, previous))
                previous = cls
                records[cls] = records.get(cls, 0) + 1
                if rec[0] == "L":
                    xs, ys, name = rec[2], rec[3], rec[4]
                    if cls == 0:
                        error("%s: line of class 0" % where)
                    lo_x, hi_x, lo_y, hi_y = min(xs), max(xs), min(ys), max(ys)
                    if min(lo_x, lo_y) < -32768 or max(hi_x, hi_y) > 32767:
                        error("%s: class %d line leaves the int16 range" % (where, cls))
                    if min(lo_x, lo_y) < SLACK_LO or max(hi_x, hi_y) > SLACK_HI:
                        outside_slack += 1
                    x_range = [min(x_range[0], lo_x), max(x_range[1], hi_x)]
                    y_range = [min(y_range[0], lo_y), max(y_range[1], hi_y)]
                    for i in range(1, len(xs)):
                        if xs[i] == xs[i - 1] and ys[i] == ys[i - 1]:
                            repeated += 1
                    points[cls] = points.get(cls, 0) + len(xs)
                    size = 7 + 2 * (len(xs) - 1) + (1 + len(name) if rec[5] else 0)
                    if rec[5]:
                        named[cls] = named.get(cls, 0) + 1
                else:
                    x, y, name = rec[2], rec[3], rec[5]
                    if cls > 63:
                        error("%s: point class %d" % (where, cls))
                    if not (0 <= x < TILE_UNITS and 0 <= y < TILE_UNITS):
                        error("%s: point of class %d at %d,%d outside the tile"
                              % (where, cls, x, y))
                    points[cls] = points.get(cls, 0) + 1
                    size = 8 + len(name)
                    if name:
                        named[cls] = named.get(cls, 0) + 1
                size_by_class[cls] = size_by_class.get(cls, 0) + size
                try:
                    name.decode("utf-8")
                except UnicodeDecodeError:
                    error("%s: class %d name %r is not valid UTF-8" % (where, cls, name))
        except FormatError as e:
            error("%s: %s" % (where, e))
    if outside_slack:
        warnings.append("%d lines run outside %d..%d" % (outside_slack, SLACK_LO, SLACK_HI))
    if repeated:
        warnings.append("%d zero-length steps" % repeated)

    deg = pack.size / 64.0
    print("  level %d  name %r  tile %g deg  grid %d x %d from column %d, row %d"
          % (pack.level, pack.name, deg, pack.nx, pack.ny, pack.x0, pack.y0))
    print("  covers lon %.4f..%.4f  lat %.4f..%.4f"
          % (pack.x0 * deg - 180, (pack.x0 + pack.nx) * deg - 180,
             pack.y0 * deg - 90, (pack.y0 + pack.ny) * deg - 90))
    print("  %d bytes: header 32, index %d, tile data %d in %d tiles (%d empty)"
          % (pack.file_size, 8 * pack.nx * pack.ny, covered, len(tiles),
             pack.nx * pack.ny - len(tiles)))
    if tiles:
        print("  largest tile %d bytes (column %d, row %d: lon %.4f, lat %.4f), "
              "average %d bytes"
              % (largest[0], largest[1], largest[2], largest[1] * deg - 180,
                 largest[2] * deg - 90, covered // len(tiles)))
        print("  line coordinates: x %d..%d, y %d..%d"
              % (x_range[0], x_range[1], y_range[0], y_range[1]))
    print("  class            records     points      bytes    named")
    for cls in sorted(records):
        label = LINE_NAMES.get(cls) or POINT_NAMES.get(cls) or "?"
        print("  %2d %-10s %10d %10d %10d %8d"
              % (cls, label, records[cls], points[cls], size_by_class[cls],
                 named.get(cls, 0)))
    print("  total         %10d %10d %10d"
          % (sum(records.values()), sum(points.values()), sum(size_by_class.values())))

    if borders and not errors:
        checker = BorderChecker(pack)
        for _, _, col, row in sorted(tiles, key=lambda t: (t[3], t[2])):
            checker.check_tile(col, row)
        print("  borders: %d crossings, %d of them at the edge of the pack, "
              "largest gap %.2f units, %d without continuation"
              % (checker.crossings, checker.at_pack_edge, checker.max_gap,
                 len(checker.failures)))
        for text in checker.failures[:20]:
            error(text)

    for text in warnings:
        print("  warning: %s" % text)
    for text in errors:
        print("  ERROR: %s" % text)
    print("  %s" % ("FAILED" if errors else "OK"))
    return not errors


# ----------------------------------------------------------------------------------
# Rendering
# ----------------------------------------------------------------------------------

SCREEN_W, SCREEN_H = 320, 240
BACKGROUND = (8, 10, 14)

LINE_COLOUR = {
    1: (70, 140, 235), 2: (60, 120, 215), 3: (45, 85, 160), 4: (215, 90, 215),
    5: (175, 175, 175), 6: (255, 80, 60), 7: (255, 135, 55), 8: (255, 200, 80),
    9: (225, 225, 120), 10: (215, 215, 215), 11: (140, 140, 140), 12: (95, 95, 95),
    13: (150, 110, 60), 14: (80, 135, 80), 15: (70, 170, 190), 16: (225, 110, 170),
}
POINT_COLOUR = {
    32: (255, 255, 255), 33: (240, 240, 200), 34: (200, 200, 170), 35: (150, 150, 130),
    36: (240, 170, 110), 37: (200, 150, 200), 38: (240, 120, 120), 39: (150, 200, 240),
}
OTHER_COLOUR = (255, 0, 255)
# Minor classes first, so the important lines end up on top.
DRAW_ORDER = [14, 13, 12, 3, 11, 2, 1, 10, 9, 16, 15, 5, 4, 8, 7, 6]

# 3x5 pixel font: five rows per glyph, each a digit whose bits are the three pixels.
FONT = {
    "A": "25755", "B": "65656", "C": "34443", "D": "65556", "E": "74647", "F": "74644",
    "G": "34553", "H": "55755", "I": "72227", "J": "11152", "K": "55655", "L": "44447",
    "M": "57755", "N": "65555", "O": "25552", "P": "65644", "Q": "25563", "R": "65655",
    "S": "34216", "T": "72222", "U": "55557", "V": "55552", "W": "55775", "X": "55255",
    "Y": "55222", "Z": "71247", "0": "75557", "1": "26227", "2": "61247", "3": "61216",
    "4": "55711", "5": "74616", "6": "34757", "7": "71222", "8": "75757", "9": "75716",
    ".": "00002", "-": "00700", "'": "22000", "/": "11244", "(": "12221", ")": "42224",
    ",": "00024", "?": "61202", " ": "00000",
}


def font_text(text):
    """Reduce a name to the characters of the tiny font (upper case, no accents)."""
    plain = unicodedata.normalize("NFKD", text)
    plain = "".join(c for c in plain if not unicodedata.combining(c)).upper()
    return "".join(c if c in FONT else "?" for c in plain)


class Canvas:
    def __init__(self, width, height):
        self.width = width
        self.height = height
        self.pixels = bytearray(BACKGROUND * (width * height))
        self.labels = []                # rectangles already used by text

    def pixel(self, x, y, colour):
        if 0 <= x < self.width and 0 <= y < self.height:
            i = 3 * (y * self.width + x)
            self.pixels[i:i + 3] = bytes(colour)

    def line(self, x0, y0, x1, y1, colour):
        """One pixel wide line between two points given as floats; the part outside
        the canvas is clipped away before any pixel is drawn."""
        t = clip_range_rect(x0, y0, x1, y1, 0, 0, self.width - 1, self.height - 1)
        if t is None:
            return
        ax = round(x0 + t[0] * (x1 - x0))
        ay = round(y0 + t[0] * (y1 - y0))
        bx = round(x0 + t[1] * (x1 - x0))
        by = round(y0 + t[1] * (y1 - y0))
        dx, dy = abs(bx - ax), -abs(by - ay)
        sx = 1 if ax < bx else -1
        sy = 1 if ay < by else -1
        err = dx + dy
        while True:
            self.pixel(ax, ay, colour)
            if ax == bx and ay == by:
                return
            e2 = 2 * err
            if e2 >= dy:
                err += dy
                ax += sx
            if e2 <= dx:
                err += dx
                ay += sy

    def dot(self, x, y, colour):
        for dx in (-1, 0, 1):
            for dy in (-1, 0, 1):
                self.pixel(x + dx, y + dy, colour)

    def label(self, x, y, text, colour):
        """Draw text with its top left corner at x, y unless it would leave the
        canvas or overlap an earlier label. Returns True when drawn."""
        w, h = 4 * len(text) - 1, 5
        if not text or x < 0 or y < 0 or x + w > self.width or y + h > self.height:
            return False
        for lx, ly, lw, lh in self.labels:
            if x < lx + lw + 2 and lx < x + w + 2 and y < ly + lh + 2 and ly < y + h + 2:
                return False
        self.labels.append((x, y, w, h))
        for i, ch in enumerate(text):
            for r, digit in enumerate(FONT[ch]):
                bits = int(digit)
                for c in range(3):
                    if bits & (4 >> c):
                        self.pixel(x + 4 * i + c, y + r, colour)
        return True

    def write_png(self, path, scale):
        """8-bit RGB PNG, each pixel repeated scale x scale times."""
        w, h = self.width * scale, self.height * scale
        rows = bytearray()
        for y in range(self.height):
            row = self.pixels[3 * y * self.width:3 * (y + 1) * self.width]
            if scale > 1:
                row = b"".join(bytes(row[i:i + 3]) * scale for i in range(0, len(row), 3))
            rows += (b"\0" + row) * scale

        def chunk(kind, body):
            return (struct.pack(">I", len(body)) + kind + body
                    + struct.pack(">I", zlib.crc32(kind + body)))

        with open(path, "wb") as f:
            f.write(b"\x89PNG\r\n\x1a\n"
                    + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                    + chunk(b"IDAT", zlib.compress(bytes(rows), 9))
                    + chunk(b"IEND", b""))


def clip_range_rect(ax, ay, bx, by, x_lo, y_lo, x_hi, y_hi):
    """Part (t0, t1) of the segment a-b inside a rectangle, or None."""
    t0, t1 = 0.0, 1.0
    for d, a, lo, hi in ((bx - ax, ax, x_lo, x_hi), (by - ay, ay, y_lo, y_hi)):
        if d == 0:
            if a < lo or a > hi:
                return None
            continue
        ta, tb = (lo - a) / d, (hi - a) / d
        if ta > tb:
            ta, tb = tb, ta
        t0, t1 = max(t0, ta), min(t1, tb)
        if t0 > t1:
            return None
    return t0, t1


def render(packs, lat, lon, ppd, level, out, scale, listing):
    """Draw the 320x240 view centred on lat, lon at ppd pixels per degree of
    latitude. Longitudes are squeezed by cos(lat) of the centre, as on the device."""
    if level is None:
        level = level_for_ppd(ppd)
    canvas = Canvas(SCREEN_W, SCREEN_H)
    used = [p for p in packs if p.level == level]
    print("centre %.5f, %.5f  ppd %g  ->  level %s, %d pack(s): %s"
          % (lat, lon, ppd, level, len(used), ", ".join(p.path for p in used) or "none"))
    if not used:
        print("no pack of that level: the firmware would draw its built-in map")
        canvas.write_png(out, scale)
        return

    kx = math.cos(math.radians(lat))
    half_w = SCREEN_W / 2 / (ppd * kx)
    half_h = SCREEN_H / 2 / ppd
    lines = {}                  # class -> [(screen xs, screen ys)]
    dots = []                   # (class, sx, sy, value, name, lat, lon)
    road_names = set()
    tiles_drawn = 0
    for pack in used:
        deg = pack.size / 64.0
        unit = pack.degrees_per_unit()
        for row in range(math.floor((lat - half_h + 90) / deg),
                         math.floor((lat + half_h + 90) / deg) + 1):
            for col in range(math.floor((lon - half_w + 180) / deg),
                             math.floor((lon + half_w + 180) / deg) + 1):
                data = pack.tile(col, row)
                if not data:
                    continue
                tiles_drawn += 1
                # Screen position of the tile's south-west corner, pixels per unit.
                ox = SCREEN_W / 2 + (col * deg - 180 - lon) * ppd * kx
                oy = SCREEN_H / 2 - (row * deg - 90 - lat) * ppd
                ux = unit * ppd * kx
                uy = unit * ppd
                for rec in parse_tile(data):
                    if rec[0] == "L":
                        lines.setdefault(rec[1], []).append(
                            ([ox + x * ux for x in rec[2]], [oy - y * uy for y in rec[3]]))
                        if rec[4]:
                            road_names.add(rec[4].decode("utf-8", "replace"))
                    else:
                        sx = round(ox + rec[2] * ux)
                        sy = round(oy - rec[3] * uy)
                        if 0 <= sx < SCREEN_W and 0 <= sy < SCREEN_H:
                            dots.append((rec[1], sx, sy, rec[4],
                                         rec[5].decode("utf-8", "replace"),
                                         row * deg - 90 + rec[3] * unit,
                                         col * deg - 180 + rec[2] * unit))

    order = DRAW_ORDER + sorted(c for c in lines if c not in DRAW_ORDER)
    for cls in order:
        colour = LINE_COLOUR.get(cls, OTHER_COLOUR)
        for xs, ys in lines.get(cls, ()):
            for i in range(len(xs) - 1):
                canvas.line(xs[i], ys[i], xs[i + 1], ys[i + 1], colour)
    dots.sort(key=lambda d: (d[0], -d[3], d[4]))
    for cls, sx, sy, value, name, _, _ in dots:
        canvas.dot(sx, sy, POINT_COLOUR.get(cls, OTHER_COLOUR))
    labelled = 0
    for cls, sx, sy, value, name, _, _ in dots:
        text = font_text(name)
        if cls == 36 and value:
            text = (text + " " + str(value)).strip()
        labelled += canvas.label(sx + 3, sy - 2, text, POINT_COLOUR.get(cls, OTHER_COLOUR))
    canvas.write_png(out, scale)

    print("%d tiles, %d line records (%d segments), %d points on screen (%d labelled), "
          "%d different line names"
          % (tiles_drawn, sum(len(v) for v in lines.values()),
             sum(len(xs) - 1 for v in lines.values() for xs, _ in v),
             len(dots), labelled, len(road_names)))
    print("lines per class: " + ", ".join(
        "%s %d" % (LINE_NAMES.get(c, c), len(lines[c])) for c in sorted(lines)))
    if listing:
        for cls, sx, sy, value, name, plat, plon in dots:
            print("  %-8s %-40s %6d  %.5f, %.5f"
                  % (POINT_NAMES.get(cls, cls), name, value, plat, plon))
        for name in sorted(road_names):
            print("  line name: %s" % name)
    print("wrote %s" % out)


# ----------------------------------------------------------------------------------
# Command line
# ----------------------------------------------------------------------------------

def main():
    parser = argparse.ArgumentParser(
        description="Check BlackDeck map packs or render a 320x240 view to a PNG.")
    parser.add_argument("packs", nargs="+", metavar="PACK.bdm")
    parser.add_argument("--check", action="store_true",
                        help="validate the packs and print statistics")
    parser.add_argument("--borders", action="store_true",
                        help="with --check: verify line continuity across tile borders")
    parser.add_argument("--lat", type=float, help="latitude of the centre")
    parser.add_argument("--lon", type=float, help="longitude of the centre")
    parser.add_argument("--ppd", type=float, help="zoom: pixels per degree of latitude")
    parser.add_argument("--level", type=int, choices=(0, 1, 2, 3),
                        help="use this level instead of the one the zoom selects")
    parser.add_argument("--out", metavar="PNG", help="output image")
    parser.add_argument("--scale", type=int, default=1,
                        help="enlarge the PNG by this integer factor (default 1)")
    parser.add_argument("--list", action="store_true",
                        help="list the visible points and line names")
    args = parser.parse_args()

    if args.check:
        results = [check_pack(path, args.borders) for path in args.packs]
        sys.exit(0 if all(results) else 1)

    if args.lat is None or args.lon is None or args.ppd is None or not args.out:
        parser.error("rendering needs --lat, --lon, --ppd and --out")
    if args.scale < 1:
        parser.error("--scale must be at least 1")
    try:
        packs = [Pack(path) for path in args.packs]
    except (OSError, FormatError) as e:
        sys.exit("%s" % e)
    render(packs, args.lat, args.lon, args.ppd, args.level, args.out, args.scale,
           args.list)


if __name__ == "__main__":
    main()
