#!/usr/bin/env python3
"""mkmaps.py - build BlackDeck offline map packs (.bdm) on a PC.

The file format is described in docs/MAPS.md and is not repeated here.

  OpenStreetMap extract -> levels 1, 2 and 3 (NAME-1.bdm, NAME-2.bdm, NAME-3.bdm):

    uv run --no-project --with osmium python tools/mkmaps.py osm italy-latest.osm.pbf \
        --name italy --out sdcard/maps [--levels 1,2,3] [--bbox W,S,E,N]

  Natural Earth 10m GeoJSON files -> level 0 (NAME-0.bdm), standard library only:

    python3 tools/mkmaps.py ne NATURAL_EARTH_DIR --name europe --bbox -25,34,45,72 \
        --out sdcard/maps

How the OSM conversion works: the .pbf is read once, front to back, with pyosmium.
Tag filters run in C++, so Python only sees the few objects that can end up on the
map. Each line is simplified and quantized once per level, cut at tile borders and
appended, already encoded, to a temporary bucket file (one bucket per band of tile
rows). When the input is finished the buckets are read back one at a time, sorted
and written as the final pack, so memory stays bounded whatever the size of the
extract. Node locations of large extracts are kept in a file, not in RAM.
"""

import argparse
import array
import itertools
import json
import math
import os
import resource
import shutil
import struct
import sys
import tempfile
import time

# ----------------------------------------------------------------------------------
# Format constants (docs/MAPS.md)
# ----------------------------------------------------------------------------------

MAGIC = b"BDM1"
LEVEL_SIZE = {0: 512, 1: 64, 2: 8, 3: 2}   # tile size in 1/64 degree, per level
TILE_UNITS = 4096                          # coordinate units across one tile
TILE_SHIFT = 12                            # log2(TILE_UNITS)
NAME_FLAG = 0x80                           # bit 7 of a line class: a name follows
MAX_LINE_POINTS = 0xFFFF                   # "n" is a u16

C_SHORE, C_RIVER, C_STREAM, C_BORDER, C_RAIL = 1, 2, 3, 4, 5
C_MOTORWAY, C_TRUNK, C_PRIMARY, C_SECONDARY, C_TERTIARY = 6, 7, 8, 9, 10
C_STREET, C_SERVICE, C_TRACK, C_PATH, C_FERRY, C_AERIAL = 11, 12, 13, 14, 15, 16
P_CITY, P_TOWN, P_VILLAGE, P_HAMLET, P_PEAK, P_PASS, P_HUT, P_STATION = range(32, 40)

# ----------------------------------------------------------------------------------
# Converter tuning
# ----------------------------------------------------------------------------------

MAX_STEP = 127         # largest step stored in a signed byte (both directions)
MARGIN = MAX_STEP      # longest segment of a line that crosses tiles; such a line
                       # therefore never runs more than this many units outside a tile
SIMPLIFY_TOL = 1.5     # Douglas-Peucker tolerance, in units of the level
MIN_EXTENT = 2         # levels 0..2: lines whose bounding box is smaller are dropped
MAX_NAME_BYTES = 40
FLUSH_BYTES = 48 << 20             # buffered records are flushed to the buckets beyond this
BIG_INPUT_BYTES = 400 << 20        # larger .pbf files get an on-disk node location index

# Smallest lake or reservoir (square metres) whose shore is drawn, per level.
MIN_LAKE_M2 = {1: 1_000_000, 2: 20_000, 3: 500}

M_PER_DEG = 111_320.0

# ----------------------------------------------------------------------------------
# OSM tags -> classes
# ----------------------------------------------------------------------------------

# highway value -> (class, first level that shows it)
HIGHWAY = {
    "motorway": (C_MOTORWAY, 1), "motorway_link": (C_MOTORWAY, 1),
    "trunk": (C_TRUNK, 1), "trunk_link": (C_TRUNK, 1),
    "primary": (C_PRIMARY, 1), "primary_link": (C_PRIMARY, 1),
    "secondary": (C_SECONDARY, 2), "secondary_link": (C_SECONDARY, 2),
    "tertiary": (C_TERTIARY, 2), "tertiary_link": (C_TERTIARY, 2),
    "residential": (C_STREET, 3), "unclassified": (C_STREET, 3),
    "living_street": (C_STREET, 3), "pedestrian": (C_STREET, 3), "road": (C_STREET, 3),
    "service": (C_SERVICE, 3),
    "track": (C_TRACK, 3),
    "path": (C_PATH, 3), "footway": (C_PATH, 3), "cycleway": (C_PATH, 3),
    "steps": (C_PATH, 3), "bridleway": (C_PATH, 3),
}
SERVICE_SKIP = ("parking_aisle", "driveway")
RAILWAY = ("rail", "light_rail", "narrow_gauge", "funicular")
RAIL_SERVICE_SKIP = ("yard", "siding", "spur")
AERIALWAY = ("cable_car", "gondola", "chair_lift", "mixed_lift")
# natural=water polygons count as lakes unless "water" says they are something else
# (river banks, canals, sewage plants, fountains, ...).
LAKE_WATER = (None, "lake", "reservoir", "pond", "lagoon", "basin", "oxbow")

# place value -> (class, first level)
PLACE = {
    "city": (P_CITY, 1), "town": (P_TOWN, 1), "village": (P_VILLAGE, 2),
    "hamlet": (P_HAMLET, 3), "suburb": (P_HAMLET, 3),
    "neighbourhood": (P_HAMLET, 3), "quarter": (P_HAMLET, 3),
}
HUT = ("alpine_hut", "wilderness_hut")

# Everything the tag filter lets through to Python (exact key=value pairs).
OSM_TAGS = (
    [("highway", v) for v in HIGHWAY]
    + [("railway", v) for v in RAILWAY + ("station",)]
    + [("waterway", v) for v in ("river", "canal", "stream", "ditch", "drain")]
    + [("aerialway", v) for v in AERIALWAY]
    + [("place", v) for v in PLACE]
    + [("tourism", v) for v in HUT]
    + [("route", "ferry"), ("boundary", "administrative"), ("mountain_pass", "yes"),
       ("natural", "coastline"), ("natural", "water"), ("natural", "peak"),
       ("natural", "saddle"), ("water", "lake"), ("water", "reservoir"),
       ("landuse", "reservoir")]
)
# Multipolygon relations worth assembling into areas.
OSM_AREA_TAGS = [("natural", "water"), ("water", "lake"), ("water", "reservoir"),
                 ("landuse", "reservoir")]


# ----------------------------------------------------------------------------------
# Geometry
# ----------------------------------------------------------------------------------

def simplify(xs, ys, tol):
    """Douglas-Peucker on a polyline. Every dropped point stays within tol of the
    segment that replaces it (true distance to the segment, so loops and hairpins
    are handled correctly). Returns new coordinate lists."""
    n = len(xs)
    if n < 3:
        return xs, ys
    tol2 = tol * tol
    keep = bytearray(n)
    keep[0] = keep[n - 1] = 1
    stack = [(0, n - 1)]
    while stack:
        a, b = stack.pop()
        ax = xs[a]
        ay = ys[a]
        dx = xs[b] - ax
        dy = ys[b] - ay
        d2 = dx * dx + dy * dy
        worst = tol2
        split = 0
        for i in range(a + 1, b):
            px = xs[i] - ax
            py = ys[i] - ay
            if d2 > 0:
                t = (px * dx + py * dy) / d2
                if t >= 1:
                    px -= dx
                    py -= dy
                elif t > 0:
                    px -= t * dx
                    py -= t * dy
            d = px * px + py * py
            if d > worst:
                worst = d
                split = i
        if split:
            keep[split] = 1
            if split - a > 1:
                stack.append((a, split))
            if b - split > 1:
                stack.append((split, b))
    return list(itertools.compress(xs, keep)), list(itertools.compress(ys, keep))


def dedupe(xs, ys):
    """Drop points equal to their predecessor."""
    ox = [xs[0]]
    oy = [ys[0]]
    for x, y in zip(xs, ys):
        if x != ox[-1] or y != oy[-1]:
            ox.append(x)
            oy.append(y)
    return ox, oy


def densify(xs, ys):
    """Insert points so that no segment is longer than MARGIN units. The segment
    that crosses a tile border is stored whole in both tiles, so this bounds how far
    coordinates can leave a tile. As MARGIN is also the largest step a record can
    hold, encoding adds no further points: the two copies of a crossing segment are
    identical, and every tile a stored segment runs through has its copy."""
    ox = [xs[0]]
    oy = [ys[0]]
    for i in range(1, len(xs)):
        x0, y0, x1, y1 = xs[i - 1], ys[i - 1], xs[i], ys[i]
        k = (max(abs(x1 - x0), abs(y1 - y0)) + MARGIN - 1) // MARGIN
        for j in range(1, k):
            ox.append(x0 + round((x1 - x0) * j / k))
            oy.append(y0 + round((y1 - y0) * j / k))
        ox.append(x1)
        oy.append(y1)
    return ox, oy


def clip_range(ax, ay, bx, by, lo, hi):
    """Liang-Barsky: the part (t0, t1) of segment a-b, 0 <= t <= 1, that lies inside
    the square lo..hi, or None when the segment misses it."""
    t0 = 0.0
    t1 = 1.0
    dx = bx - ax
    dy = by - ay
    for p, q in ((-dx, ax - lo), (dx, hi - ax), (-dy, ay - lo), (dy, hi - ay)):
        if p == 0:
            if q < 0:
                return None
        else:
            t = q / p
            if p < 0:
                if t > t1:
                    return None
                if t > t0:
                    t0 = t
            else:
                if t < t0:
                    return None
                if t < t1:
                    t1 = t
    return t0, t1


def split_tiles(xs, ys, col_lo, col_hi, row_lo, row_hi):
    """Cut a polyline in global integer units into per-tile pieces.

    Returns a list of (col, row, xs, ys) with tile-local coordinates. A segment
    belongs to every tile it runs through (touching a border in a single point does
    not count), so the segment that crosses a border is stored on both sides, with
    the same end points. Long segments are subdivided first, which keeps local
    coordinates within -MARGIN .. TILE_UNITS + MARGIN. Tiles outside the given
    column and row limits are skipped."""
    c0 = min(xs) >> TILE_SHIFT
    c1 = max(xs) >> TILE_SHIFT
    r0 = min(ys) >> TILE_SHIFT
    r1 = max(ys) >> TILE_SHIFT
    if c0 == c1 and r0 == r1:
        if c0 < col_lo or c0 > col_hi or r0 < row_lo or r0 > row_hi:
            return []
        ox = c0 << TILE_SHIFT
        oy = r0 << TILE_SHIFT
        return [(c0, r0, [x - ox for x in xs], [y - oy for y in ys])]

    xs, ys = densify(xs, ys)
    done = []
    current = {}        # (col, row) -> [index of the last segment added, xs, ys]
    for i in range(len(xs) - 1):
        x0, y0, x1, y1 = xs[i], ys[i], xs[i + 1], ys[i + 1]
        ca, cb = (x0, x1) if x0 < x1 else (x1, x0)
        ra, rb = (y0, y1) if y0 < y1 else (y1, y0)
        for col in range(max(ca >> TILE_SHIFT, col_lo), min(cb >> TILE_SHIFT, col_hi) + 1):
            ox = col << TILE_SHIFT
            ax = x0 - ox
            bx = x1 - ox
            for row in range(max(ra >> TILE_SHIFT, row_lo), min(rb >> TILE_SHIFT, row_hi) + 1):
                oy = row << TILE_SHIFT
                ay = y0 - oy
                by = y1 - oy
                if not (0 <= ax <= TILE_UNITS and 0 <= bx <= TILE_UNITS
                        and 0 <= ay <= TILE_UNITS and 0 <= by <= TILE_UNITS):
                    t = clip_range(ax, ay, bx, by, 0, TILE_UNITS)
                    if t is None or t[1] <= t[0]:
                        continue
                key = (col, row)
                piece = current.get(key)
                if piece and piece[0] == i - 1:
                    piece[0] = i
                    piece[1].append(bx)
                    piece[2].append(by)
                else:
                    if piece:
                        done.append((key[0], key[1], piece[1], piece[2]))
                    current[key] = [i, [ax, bx], [ay, by]]
    for key, piece in current.items():
        done.append((key[0], key[1], piece[1], piece[2]))
    return done


# ----------------------------------------------------------------------------------
# Record encoding
# ----------------------------------------------------------------------------------

def cut_name(text):
    """UTF-8 bytes of a name, at most MAX_NAME_BYTES, never cutting a character."""
    raw = text.strip().encode("utf-8")
    if len(raw) > MAX_NAME_BYTES:
        raw = raw[:MAX_NAME_BYTES].decode("utf-8", "ignore").rstrip().encode("utf-8")
    return raw


def encode_line(cls, xs, ys, name):
    """Encode one tile-local polyline (at least 2 points, no repeated points) as one
    line record, or several if it has more than 65535 points. Steps that do not fit
    a signed byte are split into equal smaller steps (this only happens to lines
    that lie inside one tile, the others were subdivided before cutting)."""
    dxs = [b - a for a, b in zip(xs, xs[1:])]
    dys = [b - a for a, b in zip(ys, ys[1:])]
    if (max(dxs) > MAX_STEP or min(dxs) < -MAX_STEP
            or max(dys) > MAX_STEP or min(dys) < -MAX_STEP):
        sx = []
        sy = []
        for dx, dy in zip(dxs, dys):
            k = -(-max(abs(dx), abs(dy)) // MAX_STEP)
            for j in range(1, k + 1):
                sx.append(dx * j // k - dx * (j - 1) // k)
                sy.append(dy * j // k - dy * (j - 1) // k)
        dxs, dys = sx, sy
    if name:
        cls |= NAME_FLAG
        tail = bytes((len(name),)) + name
    else:
        tail = b""
    out = []
    x = xs[0]
    y = ys[0]
    for start in range(0, len(dxs), MAX_LINE_POINTS - 1):
        cx = dxs[start:start + MAX_LINE_POINTS - 1]
        cy = dys[start:start + MAX_LINE_POINTS - 1]
        steps = array.array("b", bytes(2 * len(cx)))
        steps[0::2] = array.array("b", cx)
        steps[1::2] = array.array("b", cy)
        out.append(struct.pack("<BHhh", cls, len(cx) + 1, x, y) + steps.tobytes() + tail)
        x += sum(cx)
        y += sum(cy)
    return b"".join(out), len(dxs) + len(out)


def encode_point(cls, x, y, value, name):
    return struct.pack("<BhhhB", cls, x, y, value, len(name)) + name


# ----------------------------------------------------------------------------------
# Tile store: temporary buckets on disk, then the final pack
# ----------------------------------------------------------------------------------

class TileStore:
    """Collects encoded records per tile and writes the pack at the end.

    Records are buffered in memory per bucket (a band of tile rows about half a
    degree high) and appended to one temporary file per bucket whenever the buffers
    grow beyond FLUSH_BYTES. finish() then needs only one bucket in memory at a time.
    """

    ENTRY = struct.Struct("<iiBI")      # column, row, class, record length

    def __init__(self, level, tmpdir):
        self.level = level
        self.size = LEVEL_SIZE[level]
        self.rows_per_bucket = max(1, 32 // self.size)
        self.tmpdir = tmpdir
        self.buffers = {}               # bucket -> bytearray
        self.buffered = 0
        self.on_disk = set()            # buckets that have a temporary file
        self.cols = None                # [lowest, highest] tile column seen
        self.rows = None
        self.records = {}               # class -> number of records
        self.points = {}                # class -> number of points

    def add(self, col, row, cls, record, npoints):
        """Add one record (or several of the same class back to back)."""
        cls &= ~NAME_FLAG
        bucket = row // self.rows_per_bucket
        buf = self.buffers.get(bucket)
        if buf is None:
            buf = self.buffers[bucket] = bytearray()
        buf += self.ENTRY.pack(col, row, cls, len(record))
        buf += record
        if self.cols is None:
            self.cols = [col, col]
            self.rows = [row, row]
        else:
            if col < self.cols[0]:
                self.cols[0] = col
            elif col > self.cols[1]:
                self.cols[1] = col
            if row < self.rows[0]:
                self.rows[0] = row
            elif row > self.rows[1]:
                self.rows[1] = row
        self.records[cls] = self.records.get(cls, 0) + 1
        self.points[cls] = self.points.get(cls, 0) + npoints
        self.buffered += len(record) + self.ENTRY.size
        if self.buffered > FLUSH_BYTES:
            self.flush()

    def bucket_path(self, bucket):
        return os.path.join(self.tmpdir, "L%d-%d.tmp" % (self.level, bucket))

    def flush(self):
        for bucket, buf in self.buffers.items():
            with open(self.bucket_path(bucket), "ab") as f:
                f.write(buf)
            self.on_disk.add(bucket)
        self.buffers = {}
        self.buffered = 0

    def read_bucket(self, bucket):
        """All tiles of a bucket: {(row, col): [(class, record), ...]}."""
        tiles = {}
        with open(self.bucket_path(bucket), "rb") as f:
            data = f.read()
        pos = 0
        size = self.ENTRY.size
        unpack = self.ENTRY.unpack_from
        while pos < len(data):
            col, row, cls, length = unpack(data, pos)
            pos += size
            tiles.setdefault((row, col), []).append((cls, data[pos:pos + length]))
            pos += length
        return tiles

    def finish(self, path, pack_name):
        """Write the pack. Returns (tiles, file size, largest tile in bytes) or None
        when there is nothing to write."""
        self.flush()
        if not self.on_disk:
            return None
        # The grid is the bounding rectangle of the tiles that got something.
        x0, y0 = self.cols[0], self.rows[0]
        nx, ny = self.cols[1] - x0 + 1, self.rows[1] - y0 + 1
        if nx > 0xFFFF or ny > 0xFFFF:
            raise SystemExit("level %d: %d x %d tiles do not fit the u16 grid size"
                             % (self.level, nx, ny))
        index = array.array("I", bytes(8 * nx * ny))
        header_size = 32 + 8 * nx * ny
        count = 0
        largest = 0
        with open(path, "wb") as out:
            out.seek(header_size)
            offset = header_size
            # Buckets and the tiles inside them in row-major order, so tiles that
            # are neighbours on the map are close together in the file.
            for bucket in sorted(self.on_disk):
                tiles = self.read_bucket(bucket)
                for row, col in sorted(tiles):
                    records = tiles[(row, col)]
                    records.sort(key=lambda r: r[0])        # stable: by class only
                    blob = b"".join(r[1] for r in records)
                    if offset + len(blob) > 0xFFFFFFFF:
                        raise SystemExit("level %d: pack larger than 4 GiB, the u32 "
                                         "offsets cannot address it" % self.level)
                    slot = 2 * ((row - y0) * nx + (col - x0))
                    index[slot] = offset
                    index[slot + 1] = len(blob)
                    out.write(blob)
                    offset += len(blob)
                    count += 1
                    largest = max(largest, len(blob))
                os.remove(self.bucket_path(bucket))
            out.seek(0)
            out.write(struct.pack("<4sBBHiiHHI8s", MAGIC, self.level, 0, self.size,
                                  x0, y0, nx, ny, count,
                                  pack_name.encode("utf-8")[:8]))
            if sys.byteorder != "little":
                index.byteswap()
            out.write(index.tobytes())
        return count, offset, largest


# ----------------------------------------------------------------------------------
# One level: degrees in, records out
# ----------------------------------------------------------------------------------

class Level:
    """Turns geographic features into records of one level."""

    def __init__(self, level, tmpdir, bbox):
        self.level = level
        self.size = LEVEL_SIZE[level]
        self.scale = TILE_UNITS * 64.0 / self.size     # units per degree
        self.store = TileStore(level, tmpdir)
        # Tiles that may be written: those touching the bounding box (all if none).
        if bbox:
            west, south, east, north = bbox
            per_degree = 64.0 / self.size
            self.col_lo = math.floor((west + 180) * per_degree)
            self.col_hi = math.ceil((east + 180) * per_degree) - 1
            self.row_lo = math.floor((south + 90) * per_degree)
            self.row_hi = math.ceil((north + 90) * per_degree) - 1
        else:
            self.col_lo = self.row_lo = 0
            self.col_hi = self.row_hi = 1 << 30

    def add_line(self, cls, lons, lats, name=b""):
        """Add a polyline given in degrees."""
        scale = self.scale
        xs = [(v + 180.0) * scale for v in lons]
        ys = [(v + 90.0) * scale for v in lats]
        x_lo, x_hi, y_lo, y_hi = min(xs), max(xs), min(ys), max(ys)
        if (x_hi < self.col_lo * TILE_UNITS or x_lo > (self.col_hi + 1) * TILE_UNITS
                or y_hi < self.row_lo * TILE_UNITS or y_lo > (self.row_hi + 1) * TILE_UNITS):
            return
        if self.level < 3 and x_hi - x_lo < MIN_EXTENT and y_hi - y_lo < MIN_EXTENT:
            return
        xs, ys = simplify(xs, ys, SIMPLIFY_TOL)
        xs, ys = dedupe([int(x + 0.5) for x in xs], [int(y + 0.5) for y in ys])
        if len(xs) < 2:
            return
        add = self.store.add
        for col, row, px, py in split_tiles(xs, ys, self.col_lo, self.col_hi,
                                            self.row_lo, self.row_hi):
            record, npoints = encode_line(cls, px, py, name)
            add(col, row, cls, record, npoints)

    def add_point(self, cls, lon, lat, value=0, name=b""):
        x = int((lon + 180.0) * self.scale + 0.5)
        y = int((lat + 90.0) * self.scale + 0.5)
        col = x >> TILE_SHIFT
        row = y >> TILE_SHIFT
        if self.col_lo <= col <= self.col_hi and self.row_lo <= row <= self.row_hi:
            self.store.add(col, row, cls,
                           encode_point(cls, x & (TILE_UNITS - 1), y & (TILE_UNITS - 1),
                                        value, name), 1)


def ring_area_m2(lons, lats):
    """Area enclosed by a ring given in degrees, in square metres (shoelace formula
    on a local equirectangular projection; good enough for a size threshold)."""
    n = len(lons)
    if n < 3:
        return 0.0
    lon0 = lons[0]
    lat0 = lats[0]
    twice = 0.0
    for i in range(n - 1):
        twice += ((lons[i] - lon0) * (lats[i + 1] - lat0)
                  - (lons[i + 1] - lon0) * (lats[i] - lat0))
    return abs(twice) * 0.5 * M_PER_DEG * M_PER_DEG * math.cos(math.radians(lat0))


# ----------------------------------------------------------------------------------
# Progress and summary
# ----------------------------------------------------------------------------------

def rss_mb():
    """(peak resident set, current anonymous memory) of this process in MiB. The
    peak includes the file-backed pages of the on-disk node index, which the kernel
    can drop at any time; the anonymous figure is what the converter really holds."""
    peak = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss / 1024.0
    anon = 0.0
    try:
        with open("/proc/self/status") as f:
            for line in f:
                if line.startswith("RssAnon:"):
                    anon = int(line.split()[1]) / 1024.0
    except OSError:
        pass
    return peak, anon


class Progress:
    """Prints a status line every few seconds and remembers the memory peak."""

    def __init__(self, started):
        self.started = started
        self.last = started
        self.peak_anon = 0.0

    def tick(self, text_fn, force=False):
        now = time.time()
        if force or now - self.last >= 5:
            self.last = now
            peak, anon = rss_mb()
            self.peak_anon = max(self.peak_anon, anon)
            print("  %6.0fs  %s  (memory %d MiB)" % (now - self.started, text_fn(), anon),
                  flush=True)


def write_packs(levels, out_dir, name, progress):
    """Assemble and write the pack of every level and print the summary."""
    os.makedirs(out_dir, exist_ok=True)
    for lv in levels:
        store = lv.store
        path = os.path.join(out_dir, "%s-%d.bdm" % (name, lv.level))
        result = store.finish(path, name)
        progress.tick(lambda: "level %d assembled" % lv.level, force=True)
        if result is None:
            print("level %d: no data, %s not written" % (lv.level, path))
            continue
        tiles, size, largest = result
        print("level %d: %s  %d tiles, %d bytes (%.1f MiB), largest tile %d bytes"
              % (lv.level, path, tiles, size, size / 1048576.0, largest))
        for cls in sorted(store.records):
            print("    class %2d: %9d records %10d points"
                  % (cls, store.records[cls], store.points[cls]))
    peak, _ = rss_mb()
    print("done in %.0f s, peak RSS %d MiB (of which anonymous memory, sampled: %d MiB)"
          % (time.time() - progress.started, peak, progress.peak_anon))


# ----------------------------------------------------------------------------------
# OpenStreetMap
# ----------------------------------------------------------------------------------

def parse_ele(text):
    """Elevation tag -> metres as int, or None. Accepts '2599', '2599.4', '2599 m'
    and a decimal comma."""
    if not text:
        return None
    text = text.lower().replace(",", ".").replace(" ", "")
    if text.endswith("m"):
        text = text[:-1]
    try:
        ele = float(text)
    except ValueError:
        return None
    if not -500 <= ele <= 9000:
        return None
    return int(round(ele))


def classify_way(tags):
    """What a way is drawn as: list of (class, first level, name bytes)."""
    found = []
    get = tags.get

    value = get("highway")
    if value is not None:
        entry = HIGHWAY.get(value)
        if (entry and get("area") != "yes"
                and not (value == "service" and get("service") in SERVICE_SKIP)):
            cls = entry[0]
            name = get("name")
            if not name and cls <= C_PRIMARY:
                name = get("ref")
            found.append((cls, entry[1], cut_name(name) if name else b""))

    value = get("waterway")
    if value is not None:
        if value == "river":
            found.append((C_RIVER, 1, b""))
        elif value == "canal":
            found.append((C_RIVER, 2, b""))
        elif value == "stream":
            found.append((C_STREAM, 2 if get("name") else 3, b""))
        elif value in ("ditch", "drain"):
            found.append((C_STREAM, 3, b""))

    value = get("railway")
    if value is not None and value in RAILWAY and get("service") not in RAIL_SERVICE_SKIP:
        found.append((C_RAIL, 1, b""))

    if get("natural") == "coastline":
        found.append((C_SHORE, 1, b""))
    if get("route") == "ferry":
        found.append((C_FERRY, 1, b""))
    if get("aerialway") in AERIALWAY:
        found.append((C_AERIAL, 2, b""))
    # National borders at sea (territorial waters) are left out: only land borders.
    if (get("boundary") == "administrative" and get("admin_level") == "2"
            and get("maritime") != "yes"):
        found.append((C_BORDER, 1, b""))
    return found


def classify_node(tags):
    """What a node is drawn as: (class, first level, value, name bytes) or None."""
    get = tags.get
    name = get("name")
    name = cut_name(name) if name else b""

    entry = PLACE.get(get("place"))
    if entry:
        return (entry[0], entry[1], 0, name) if name else None

    natural = get("natural")
    if natural == "peak":
        ele = parse_ele(get("ele"))
        if not name and ele is None:
            return None
        ele = ele or 0
        return (P_PEAK, 2 if name or ele >= 1000 else 3, ele, name)
    if natural == "saddle" or get("mountain_pass") == "yes":
        return (P_PASS, 2, 0, name) if name else None
    if not name:
        return None
    if get("tourism") in HUT:
        return (P_HUT, 3, 0, name)
    if (get("railway") == "station" and get("station") != "subway"
            and get("subway") != "yes"):
        return (P_STATION, 3, 0, name)
    return None


def is_lake(tags):
    get = tags.get
    if get("natural") == "water":
        return get("water") in LAKE_WATER
    return get("landuse") == "reservoir" or get("water") in ("lake", "reservoir")


def way_coordinates(way, wkb_factory):
    """Coordinates of a way as a list of (lons, lats) runs. Normally one run, read
    through the C++ WKB encoder; a way with nodes missing from the extract is split
    at the gaps."""
    try:
        raw = bytes.fromhex(wkb_factory.create_linestring(way))
    except RuntimeError:
        runs = []
        lons = []
        lats = []
        for node in way.nodes:
            if node.location.valid():
                lons.append(node.lon)
                lats.append(node.lat)
            else:
                if len(lons) > 1:
                    runs.append((lons, lats))
                lons = []
                lats = []
        if len(lons) > 1:
            runs.append((lons, lats))
        return runs
    # WKB linestring: byte order (1), type (4), point count (4), then x, y doubles.
    coords = array.array("d")
    coords.frombytes(raw[9:])
    if sys.byteorder != "little":
        coords.byteswap()
    return [(coords[0::2], coords[1::2])]


def ring_coordinates(ring):
    lons = []
    lats = []
    for node in ring:
        if node.location.valid():
            lons.append(node.lon)
            lats.append(node.lat)
    return lons, lats


def convert_osm(args):
    import osmium

    started = time.time()
    progress = Progress(started)
    os.makedirs(args.out, exist_ok=True)
    tmpdir = tempfile.mkdtemp(prefix=".mkmaps-", dir=args.out)
    try:
        index = args.index
        if index == "auto":
            if os.path.getsize(args.input) > BIG_INPUT_BYTES:
                index = "sparse_file_array," + os.path.join(tmpdir, "nodes.idx")
            else:
                index = "flex_mem"
        processor = (osmium.FileProcessor(args.input)
                     .with_locations(index)
                     .with_areas(osmium.filter.TagFilter(*OSM_AREA_TAGS))
                     .with_filter(osmium.filter.TagFilter(*OSM_TAGS)))

        bbox = args.bbox
        if bbox is None:
            box = processor.header.box()
            if box.valid():
                bbox = (box.bottom_left.lon, box.bottom_left.lat,
                        box.top_right.lon, box.top_right.lat)
        print("input %s (%.0f MiB), node index: %s" % (
            args.input, os.path.getsize(args.input) / 1048576.0, index.split(",")[0]))
        print("bounding box: %s" % (
            "%.4f,%.4f,%.4f,%.4f" % tuple(bbox) if bbox else "none (whole file)"))

        levels = [Level(n, tmpdir, bbox) for n in args.levels]
        wkb = osmium.geom.WKBFactory()
        counts = {"nodes": 0, "ways": 0, "lakes": 0, "broken": 0}

        def status():
            return "%d places, %d ways, %d lakes" % (
                counts["nodes"], counts["ways"], counts["lakes"])

        print("reading (the relations are scanned first, this is silent for a while) ...",
              flush=True)
        seen = 0
        for obj in processor:
            seen += 1
            if seen & 0x3FF == 0:
                progress.tick(status)
            if obj.is_way():
                kinds = classify_way(obj.tags)
                if not kinds:
                    continue
                runs = way_coordinates(obj, wkb)
                if not runs:
                    counts["broken"] += 1
                    continue
                counts["ways"] += 1
                for cls, first, name in kinds:
                    for lv in levels:
                        if lv.level >= first:
                            # Street names are only stored at level 3.
                            label = name if lv.level == 3 else b""
                            for lons, lats in runs:
                                lv.add_line(cls, lons, lats, label)
            elif obj.is_node():
                kind = classify_node(obj.tags)
                if kind and obj.location.valid():
                    cls, first, value, name = kind
                    counts["nodes"] += 1
                    for lv in levels:
                        if lv.level >= first:
                            lv.add_point(cls, obj.lon, obj.lat, value, name)
            elif obj.is_area():
                if not is_lake(obj.tags):
                    continue
                rings = []
                area = 0.0
                for outer in obj.outer_rings():
                    lons, lats = ring_coordinates(outer)
                    area += ring_area_m2(lons, lats)
                    rings.append((lons, lats))
                    for inner in obj.inner_rings(outer):
                        lons, lats = ring_coordinates(inner)
                        area -= ring_area_m2(lons, lats)
                        rings.append((lons, lats))
                counts["lakes"] += 1
                for lv in levels:
                    if area >= MIN_LAKE_M2[lv.level]:
                        for lons, lats in rings:
                            if len(lons) > 1:
                                lv.add_line(C_SHORE, lons, lats)
        progress.tick(status, force=True)
        if counts["broken"]:
            print("%d ways skipped: no usable node locations in the extract"
                  % counts["broken"])
        write_packs(levels, args.out, args.name, progress)
    finally:
        shutil.rmtree(tmpdir, ignore_errors=True)


# ----------------------------------------------------------------------------------
# Natural Earth (level 0)
# ----------------------------------------------------------------------------------

NE_MAX_RAIL_SCALERANK = 8       # railways: leave out the minor lines
NE_MAX_ROAD_SCALERANK = 7       # plain "Road" features: only the main ones
NE_CITY_SCALERANK = 2           # populated places up to this rank are cities ...
NE_TOWN_SCALERANK = 8           # ... and up to this rank towns; the rest is left out


def ne_road_class(props):
    kind = props.get("type") or ""
    if props.get("featurecla") == "Ferry" or kind.startswith("Ferry"):
        return C_FERRY
    if kind in ("Major Highway", "Beltway", "Bypass"):
        return C_MOTORWAY
    if kind == "Secondary Highway":
        return C_PRIMARY
    if kind == "Road" and (props.get("scalerank") or 99) <= NE_MAX_ROAD_SCALERANK:
        return C_PRIMARY
    return None                 # "Unknown", "Track" and the minor roads


def ne_rail_class(props):
    if props.get("featurecla") == "Railroad ferry":
        return C_FERRY
    return C_RAIL if (props.get("scalerank") or 99) <= NE_MAX_RAIL_SCALERANK else None


def ne_river_class(props):
    # Lake centerlines only join rivers across lakes, whose shores are drawn anyway.
    return C_RIVER if props.get("featurecla") == "River" else None


# file name (without .geojson) -> function(properties) -> class or None
NE_LINE_LAYERS = [
    ("ne_10m_coastline", lambda props: C_SHORE),
    ("ne_10m_lakes", lambda props: C_SHORE),
    ("ne_10m_rivers_lake_centerlines", ne_river_class),
    ("ne_10m_admin_0_boundary_lines_land", lambda props: C_BORDER),
    ("ne_10m_railroads", ne_rail_class),
    ("ne_10m_roads", ne_road_class),
]
NE_PLACES = "ne_10m_populated_places_simple"


def geojson_lines(geometry):
    """All polylines of a GeoJSON geometry (polygons give their rings)."""
    kind = geometry["type"]
    coords = geometry["coordinates"]
    if kind == "LineString":
        return [coords]
    if kind in ("MultiLineString", "Polygon"):
        return coords
    if kind == "MultiPolygon":
        return [ring for polygon in coords for ring in polygon]
    return []


def load_geojson(directory, layer):
    path = os.path.join(directory, layer + ".geojson")
    if not os.path.exists(path):
        print("  %s: file not found, layer skipped" % path)
        return []
    with open(path, encoding="utf-8") as f:
        return json.load(f)["features"]


def convert_ne(args):
    started = time.time()
    progress = Progress(started)
    os.makedirs(args.out, exist_ok=True)
    tmpdir = tempfile.mkdtemp(prefix=".mkmaps-", dir=args.out)
    try:
        level = Level(0, tmpdir, args.bbox)
        print("bounding box: %.4f,%.4f,%.4f,%.4f" % tuple(args.bbox))
        for layer, class_of in NE_LINE_LAYERS:
            used = 0
            for feature in load_geojson(args.input, layer):
                cls = class_of(feature["properties"])
                if cls is None or not feature["geometry"]:
                    continue
                used += 1
                for line in geojson_lines(feature["geometry"]):
                    if len(line) > 1:
                        level.add_line(cls, [p[0] for p in line], [p[1] for p in line])
            progress.tick(lambda: "%s: %d features" % (layer, used), force=True)

        used = 0
        for feature in load_geojson(args.input, NE_PLACES):
            props = feature["properties"]
            rank = props.get("scalerank")
            name = props.get("name")
            if rank is None or rank > NE_TOWN_SCALERANK or not name or not feature["geometry"]:
                continue
            lon, lat = feature["geometry"]["coordinates"][:2]
            level.add_point(P_CITY if rank <= NE_CITY_SCALERANK else P_TOWN,
                            lon, lat, 0, cut_name(name))
            used += 1
        progress.tick(lambda: "%s: %d features" % (NE_PLACES, used), force=True)
        write_packs([level], args.out, args.name, progress)
    finally:
        shutil.rmtree(tmpdir, ignore_errors=True)


# ----------------------------------------------------------------------------------
# Command line
# ----------------------------------------------------------------------------------

def parse_bbox(text):
    try:
        west, south, east, north = (float(v) for v in text.split(","))
    except ValueError:
        raise argparse.ArgumentTypeError("expected W,S,E,N in degrees")
    if not (-180 <= west < east <= 180 and -90 <= south < north <= 90):
        raise argparse.ArgumentTypeError("bounding box is empty or out of range")
    return west, south, east, north


def parse_levels(text):
    try:
        levels = sorted(set(int(v) for v in text.split(",")))
    except ValueError:
        raise argparse.ArgumentTypeError("expected a list such as 1,2,3")
    if not levels or any(v not in (1, 2, 3) for v in levels):
        raise argparse.ArgumentTypeError("OSM levels are 1, 2 and 3")
    return levels


def pack_name(text):
    if not text or len(text.encode("utf-8")) > 8:
        raise argparse.ArgumentTypeError("the pack name must be 1 to 8 bytes long")
    return text


def main():
    parser = argparse.ArgumentParser(
        description="Build BlackDeck map packs (.bdm, see docs/MAPS.md).")
    sub = parser.add_subparsers(dest="command", required=True)

    osm = sub.add_parser("osm", help="levels 1-3 from an OpenStreetMap .osm.pbf extract")
    osm.add_argument("input", metavar="FILE.osm.pbf")
    osm.add_argument("--name", required=True, type=pack_name)
    osm.add_argument("--out", required=True, metavar="DIR")
    osm.add_argument("--levels", type=parse_levels, default=[1, 2, 3], metavar="1,2,3")
    osm.add_argument("--bbox", type=parse_bbox, metavar="W,S,E,N",
                     help="default: the bounding box in the file header")
    osm.add_argument("--index", default="auto", metavar="TYPE",
                     help="pyosmium node location index (default: flex_mem for small "
                          "files, sparse_file_array in a temporary file for large ones)")
    osm.set_defaults(run=convert_osm)

    ne = sub.add_parser("ne", help="level 0 from Natural Earth 10m GeoJSON files")
    ne.add_argument("input", metavar="DIR")
    ne.add_argument("--name", required=True, type=pack_name)
    ne.add_argument("--bbox", required=True, type=parse_bbox, metavar="W,S,E,N")
    ne.add_argument("--out", required=True, metavar="DIR")
    ne.set_defaults(run=convert_ne)

    args = parser.parse_args()
    args.run(args)


if __name__ == "__main__":
    main()
