# Offline maps on the SD card

BlackDeck always carries a small world map in the firmware (coastlines, borders, big
lakes, 1,153 cities). For street-level detail it reads **map packs** from the SD card:
files named `*.bdm` in `/sd/maps`. If there is no pack for the place and zoom you are
looking at, the built-in map is drawn instead.

Packs are made on a PC with `tools/mkmaps.py` from OpenStreetMap extracts
(© OpenStreetMap contributors, ODbL) and from Natural Earth (public domain).

## Levels

A pack holds one **level**: a regular grid of square tiles in plain latitude/longitude.
The firmware picks the level from the zoom (pixels per degree of latitude, `ppd`).

| Level | Tile size | Used for ppd | Typical content |
|---|---|---|---|
| 0 | 8° | 12 – 250 | motorways and main roads, main railways, big rivers, cities (Natural Earth 10m) |
| 1 | 1° | 250 – 1500 | motorway, trunk, primary, railways, rivers, lakes, cities and towns |
| 2 | 1/8° | 1500 – 8000 | + secondary, tertiary, streams, villages, peaks |
| 3 | 1/32° | from 8000 | everything: streets, tracks, paths, hamlets, street names |

Every level is self-contained (level 3 tiles also hold the motorways that cross them),
so the firmware never has to mix levels.

## File format (`.bdm`, all integers little-endian)

```
header, 32 bytes
  0   char[4]  "BDM1"
  4   u8       level (0..3)
  5   u8       flags (0)
  6   u16      tile size in 1/64 degree units (512, 64, 8, 2)
  8   i32      x0: index of the first tile column; column = floor((lon + 180) * 64 / size)
  12  i32      y0: index of the first tile row;    row    = floor((lat + 90) * 64 / size)
  16  u16      nx: columns
  18  u16      ny: rows
  20  u32      number of non-empty tiles (informational)
  24  char[8]  short name of the pack, zero padded (e.g. "italy")
index, nx * ny entries of 8 bytes, row by row from y0 (south) upward, x0 (west) eastward
  u32 offset from the start of the file (0 = empty tile)
  u32 length in bytes
tile data
```

A tile is a sequence of records until its length is used up. Coordinates inside a tile
are in units of 1/4096 of the tile size: `x` grows eastward from the tile's west edge,
`y` grows northward from its south edge. Lines may start or run a little outside 0..4095
(a segment that crosses the edge is stored in both tiles).

```
line record
  u8   class (1..31)          bit 7 set: a name follows the points
  u16  n                      number of points, >= 2
  i16  x, i16 y               first point
  (n - 1) * { i8 dx, i8 dy }  steps to the following points
  [u8 len, len bytes]         UTF-8 name, only if bit 7 of class was set

point record
  u8   class (32..63)
  i16  x, i16 y
  i16  value                  peaks: elevation in metres; others: 0
  u8   len, len bytes         UTF-8 name (len may be 0)
```

Records are sorted by class inside a tile, so a reader that only wants the important
classes can stop early. A step that does not fit a signed byte is split into several.

### Classes

| Line | | Point | |
|---|---|---|---|
| 1 | coastline, lake and reservoir shores | 32 | city |
| 2 | river, canal | 33 | town |
| 3 | stream, ditch | 34 | village |
| 4 | national border | 35 | hamlet, suburb, neighbourhood |
| 5 | railway | 36 | peak (value = elevation) |
| 6 | motorway (and links) | 37 | mountain pass, saddle |
| 7 | trunk | 38 | alpine hut, shelter |
| 8 | primary | 39 | railway station |
| 9 | secondary | | |
| 10 | tertiary | | |
| 11 | residential, unclassified, living street, pedestrian | | |
| 12 | service | | |
| 13 | track | | |
| 14 | path, footway, cycleway, steps, bridleway | | |
| 15 | ferry route | | |
| 16 | cable car, chair lift, gondola | | |

## Making packs

```bash
uv run --no-project --with osmium python tools/mkmaps.py osm italy-latest.osm.pbf --name italy --out sdcard/maps
```

```bash
python3 tools/mkmaps.py ne NATURAL_EARTH_DIR --name europe --bbox -25,34,45,72 --out sdcard/maps
```

Copy the resulting `sdcard/maps/*.bdm` to `/sd/maps` on the card.

`--name` is at most 8 characters. Italy (a 2.3 GB extract from download.geofabrik.de) takes about
six minutes and makes three packs: 2.4 MB, 21 MB and 222 MB. The converter needs about 5 GB of
free disk in the output folder for a temporary node index. Measured accuracy against the OSM
geometry: within 1.8 m at level 3, 6 m at level 2, 43 m at level 1.

`tools/mapview.py --check PACK.bdm` validates a pack and prints what is in it;
`tools/mapview.py PACK.bdm... --lat 45.46 --lon 9.19 --ppd 8000 --out view.png` renders a view on the PC.

Not in the packs: buildings, land use, river banks (rivers are centre lines), trams and subways.
There is no routing and no address search.
