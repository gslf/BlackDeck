/* BlackDeck - map engine: map packs on the SD card (/sd/maps/NAME-LEVEL.bdm,
 * format in docs/MAPS.md). This file keeps the list of the packs found and a
 * small cache of tiles, read from the card on demand; map_tile.c draws them.
 *
 * A pack file is a 32 byte header, then a directory of nx * ny entries
 * {u32 offset, u32 length} (row by row, little endian), then the tiles.
 * Everything read from the card is bounds-checked: a damaged file draws
 * nothing, it does not crash. */
#include "modules/map/map_i.h"

#define MAPS_DIR        "/sd/maps"
#define NAME_LEN_MAX    60                   /* longest file name accepted (it must fit map_pack_t.path) */
#define CACHE_BYTES     (4000u * 1024u)      /* memory the cached tiles may take in all */
#define TILE_MAX        (900u * 1024u)       /* a tile larger than this is taken as damaged */
#define LEVEL_MAX       3
#define TILE_SIZE_MAX   1024                 /* largest tile side, in 1/64 degree */

/* pack file layout */
#define HDR_SIZE        32
#define HDR_MAGIC       "BDM1"               /* bytes 0..3 */
#define HDR_LEVEL       4                    /* u8 */
#define HDR_TILE_SIZE   6                    /* u16 */
#define HDR_X0          8                    /* i32 column of the first tile */
#define HDR_Y0          12                   /* i32 row of the first tile */
#define HDR_NX          16                   /* u16 */
#define HDR_NY          18                   /* u16 */
#define HDR_NAME        24                   /* 8 characters */
#define DIR_ENTRY       8                    /* u32 offset, u32 length */

map_pack_t map_packs[MAP_PACKS_MAX];
int map_n_packs = -1;

static map_tile_t cache[MAP_CACHE_N];
static uint32_t cache_bytes;                 /* sum of the len of the cached tiles */
static uint32_t stamp;                       /* use counter: grows at every tile request */
static uint32_t frame_stamp;                 /* tiles stamped from here on belong to the frame being drawn */

/* Little-endian unsigned 32 bit value at p. */
static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Little-endian unsigned 16 bit value at p. */
static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

/* Frees the tile cache and closes the pack files. The list of packs stays. */
void map_release(void)
{
    for (int i = 0; i < MAP_CACHE_N; i++) {
        free(cache[i].data);
        memset(&cache[i], 0, sizeof cache[i]);
    }
    cache_bytes = 0;
    for (int i = 0; i < map_n_packs; i++) {
        if (map_packs[i].f) {
            fclose(map_packs[i].f);
            map_packs[i].f = NULL;
        }
    }
}

/* Reads the header of the pack at p->path into *p. False if it is not a usable pack. */
static bool pack_read_header(map_pack_t *p)
{
    uint8_t h[HDR_SIZE];
    FILE *f = fs_open(p->path, "rb");
    if (!f)
        return false;
    bool ok = fread(h, 1, HDR_SIZE, f) == HDR_SIZE && !memcmp(h, HDR_MAGIC, 4);
    fclose(f);
    if (!ok)
        return false;
    p->level = h[HDR_LEVEL];
    p->size = rd16(h + HDR_TILE_SIZE);
    p->x0 = (int32_t)rd32(h + HDR_X0);
    p->y0 = (int32_t)rd32(h + HDR_Y0);
    p->nx = rd16(h + HDR_NX);
    p->ny = rd16(h + HDR_NY);
    memcpy(p->name, h + HDR_NAME, 8);
    p->name[8] = 0;
    p->f = NULL;
    return p->level <= LEVEL_MAX && p->size && p->size <= TILE_SIZE_MAX && p->nx && p->ny;
}

/* Drops the cache and builds the list of packs again from the .bdm files in /sd/maps. */
void map_rescan(void)
{
    fs_ent_t *v = NULL;
    map_release();
    map_n_packs = 0;
    int n = fs_list(MAPS_DIR, &v);
    for (int i = 0; i < n && map_n_packs < MAP_PACKS_MAX; i++) {
        map_pack_t *p = &map_packs[map_n_packs];
        if (v[i].dir || strcmp(fs_ext(v[i].name), "bdm") || strlen(v[i].name) > NAME_LEN_MAX)
            continue;
        snprintf(p->path, sizeof p->path, MAPS_DIR "/%s", v[i].name);
        if (pack_read_header(p))
            map_n_packs++;
    }
    free(v);
}

/* Marks the start of a frame: tiles used from now on are not recycled while it is drawn. */
void map_cache_frame(void)
{
    frame_stamp = stamp + 1;
}

/* Looks up the directory entry of a tile. Leaves *off and *len at 0 if it cannot be read. */
static void tile_locate(map_pack_t *p, int32_t col, int32_t row, uint32_t *off, uint32_t *len)
{
    uint8_t e[DIR_ENTRY];
    long index = (long)(row - p->y0) * p->nx + (col - p->x0);
    *off = *len = 0;
    if (!p->f)
        p->f = fs_open(p->path, "rb");
    if (p->f && !fseek(p->f, HDR_SIZE + (long)DIR_ENTRY * index, SEEK_SET)
        && fread(e, 1, DIR_ENTRY, p->f) == DIR_ENTRY) {
        *off = rd32(e);
        *len = rd32(e + 4);
    }
    if (*len > TILE_MAX)
        *len = 0;
}

/* Finds a cache slot for a tile of len bytes, recycling the least recently used entries
 * until it fits in CACHE_BYTES. NULL when only tiles of the current frame are left. */
static map_tile_t *cache_make_room(uint32_t len)
{
    map_tile_t *slot = NULL;
    for (;;) {
        map_tile_t *victim = NULL;                /* the least recently used entry */
        for (int i = 0; i < MAP_CACHE_N; i++) {
            if (!cache[i].used) {
                if (!slot)
                    slot = &cache[i];
                continue;
            }
            if (!victim || cache[i].stamp < victim->stamp)
                victim = &cache[i];
        }
        if ((slot && cache_bytes + len <= CACHE_BYTES) || !victim)
            return slot;
        if (victim->stamp >= frame_stamp)         /* the view itself fills the cache: leave this one out */
            return NULL;
        cache_bytes -= victim->len;
        free(victim->data);
        memset(victim, 0, sizeof *victim);
        slot = victim;
    }
}

/* The tile at (col, row) of pack pi, from the cache or from the card; NULL if the pack has
 * nothing there, or if the cache is full of tiles of the frame being drawn. */
map_tile_t *map_tile_get(int pi, int32_t col, int32_t row)
{
    map_pack_t *p = &map_packs[pi];
    if (col < p->x0 || row < p->y0 || col >= p->x0 + p->nx || row >= p->y0 + p->ny)
        return NULL;
    for (int i = 0; i < MAP_CACHE_N; i++) {
        if (cache[i].used && cache[i].pack == pi && cache[i].col == col && cache[i].row == row) {
            cache[i].stamp = ++stamp;
            return cache[i].data ? &cache[i] : NULL;
        }
    }
    uint32_t off, len;
    tile_locate(p, col, row, &off, &len);
    map_tile_t *t = cache_make_room(len);
    if (!t)
        return NULL;
    memset(t, 0, sizeof *t);
    t->used = true;
    t->pack = (int8_t)pi;
    t->col = col;
    t->row = row;
    t->stamp = ++stamp;
    if (off && len) {
        t->data = malloc(len);
        if (t->data && !fseek(p->f, (long)off, SEEK_SET) && fread(t->data, 1, len, p->f) == len) {
            t->len = len;
            cache_bytes += len;
        } else {
            free(t->data);
            t->data = NULL;
        }
    }
    /* an empty tile is remembered too, so the card is not asked again */
    return t->data ? t : NULL;
}
