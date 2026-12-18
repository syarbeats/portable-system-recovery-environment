/*
 * M075 - FAT32 writer (see psre/m075/fatw.h for the safety rules).
 *
 * Layout: boot sector (BPB) | reserved sectors incl. FSInfo | FAT copies | data clusters (from cluster 2).
 * A FAT32 entry is 28 bits; the top 4 bits are kept as they are. FAT[1] bit 27 is the "clean shutdown" bit.
 */
#include <psre/m075/fatw.h>

#define SECTOR            512u
#define EOC               0x0FFFFFFFu
#define BAD               0x0FFFFFF7u
#define CLEAN_BIT         0x08000000u
#define ATTR_RO           0x01u
#define ATTR_HIDDEN       0x02u
#define ATTR_SYSTEM       0x04u
#define ATTR_VOLUME       0x08u
#define ATTR_DIR          0x10u
#define ATTR_ARCHIVE      0x20u
#define ATTR_LFN          0x0Fu
#define MAX_LFN_SLOTS     20u
#define MAX_DEPTH         32u
#define MAX_CLUSTER_BYTES (64u * 1024u)

typedef struct {
    uint32_t cluster; /* 0 = none */
    uint32_t sector;  /* sector inside the cluster */
    uint32_t index;   /* entry inside the sector (0..15) */
} loc_t;

static psre_fatw_status_t st;
static psre_fatw_device_t dev;
static uint32_t reserved, fat_count, fat_size, fsinfo_sector, active_fat;
static bool mirrored;
static uint64_t fat_lba, data_lba;
static bool modified;
static bool fsinfo_ok;
static uint32_t fsinfo_free;
static int64_t free_delta;
static uint32_t next_hint;
static uint16_t stamp_date = (uint16_t)((46u << 9) | (1u << 5) | 1u), stamp_time;

static uint8_t fat_buf[SECTOR];
static uint32_t fat_buf_sector = 0xFFFFFFFFu;
static bool fat_dirty;
static uint8_t sec[SECTOR];      /* directory sector being edited */
static uint8_t iter_buf[SECTOR]; /* directory iteration */
static uint8_t cbuf[MAX_CLUSTER_BYTES];

/* ---- helpers -------------------------------------------------------------- */

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t slen(const char *s) {
    uint32_t n = 0;
    while (s && s[n]) {
        ++n;
    }
    return n;
}

static void scopy(char *d, uint32_t cap, const char *s) {
    uint32_t i = 0;
    for (; s && s[i] && i + 1u < cap; ++i) {
        d[i] = s[i];
    }
    d[i] = 0;
}

static char upper(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

static bool iequal(const char *a, const char *b) {
    while (*a && *b) {
        if (upper(*a++) != upper(*b++)) {
            return false;
        }
    }
    return *a == *b;
}

static void zero(void *p, uint32_t n) {
    uint8_t *b = (uint8_t *)p;
    for (uint32_t i = 0; i < n; ++i) {
        b[i] = 0;
    }
}

static bool fail(const char *why) {
    scopy(st.error, sizeof(st.error), why);
    return false;
}

/* Write-through cache of single sectors (directory and FAT sectors): pasting thousands of files into one
   folder reads the folder again for every new name, which over USB was the slow part. Only this writer
   changes the stick while it is open; the cache is emptied by open and close. */
#define CACHE_SECTORS 2048u
static uint8_t cache_data[CACHE_SECTORS][SECTOR];
static uint64_t cache_tag[CACHE_SECTORS]; /* relative sector + 1; 0 = empty */

static void cache_clear(void) {
    for (uint32_t i = 0; i < CACHE_SECTORS; ++i) {
        cache_tag[i] = 0;
    }
}

static void cache_store(uint64_t rel, const uint8_t *data) {
    uint32_t i = (uint32_t)(rel % CACHE_SECTORS);
    for (uint32_t k = 0; k < SECTOR; ++k) {
        cache_data[i][k] = data[k];
    }
    cache_tag[i] = rel + 1u;
}

static bool dread(uint64_t rel, uint32_t count, void *buf) {
    if (rel + count > st.partition_sectors) {
        return fail("read outside the volume");
    }
    if (count == 1u) {
        uint32_t i = (uint32_t)(rel % CACHE_SECTORS);
        if (cache_tag[i] == rel + 1u) {
            for (uint32_t k = 0; k < SECTOR; ++k) {
                ((uint8_t *)buf)[k] = cache_data[i][k];
            }
            return true;
        }
    }
    if (!dev.read(dev.ctx, st.partition_lba + rel, count, buf)) {
        return fail("disk read error");
    }
    if (count == 1u) {
        cache_store(rel, (const uint8_t *)buf);
    }
    return true;
}

static bool dwrite(uint64_t rel, uint32_t count, const void *buf) {
    /* never the boot sector or other reserved sectors, except FSInfo */
    if (rel + count > st.partition_sectors ||
        (rel < reserved && !(fsinfo_ok && rel == fsinfo_sector && count == 1u))) {
        return fail("write outside the FAT and data area");
    }
    bool ok = dev.write(dev.ctx, st.partition_lba + rel, count, buf);
    for (uint32_t s = 0; s < count; ++s) { /* keep the cache equal to the disk (or forget what is unknown) */
        uint32_t i = (uint32_t)((rel + s) % CACHE_SECTORS);
        if (ok && (count == 1u || cache_tag[i] == rel + s + 1u)) {
            cache_store(rel + s, (const uint8_t *)buf + (uint64_t)s * SECTOR);
        } else if (cache_tag[i] == rel + s + 1u) {
            cache_tag[i] = 0;
        }
    }
    if (!ok) {
        return fail("disk write error (is the stick write-protected?)");
    }
    st.written_sectors += count;
    return true;
}

static uint64_t cluster_sector(uint32_t c) {
    return data_lba + (uint64_t)(c - 2u) * st.sectors_per_cluster;
}

static bool valid_cluster(uint32_t c) {
    return c >= 2u && c < st.clusters + 2u;
}

/* ---- FAT ------------------------------------------------------------------ */

static bool fat_flush(void) {
    if (!fat_dirty) {
        return true;
    }
    for (uint32_t i = 0; i < fat_count; ++i) {
        if (!mirrored && i != active_fat) {
            continue;
        }
        if (!dwrite(fat_lba + (uint64_t)i * fat_size + fat_buf_sector, 1, fat_buf)) {
            return false;
        }
    }
    fat_dirty = false;
    return true;
}

static bool fat_load(uint32_t sector) {
    if (sector == fat_buf_sector) {
        return true;
    }
    if (!fat_flush()) {
        return false;
    }
    if (sector >= fat_size || !dread(fat_lba + (uint64_t)active_fat * fat_size + sector, 1, fat_buf)) {
        fat_buf_sector = 0xFFFFFFFFu;
        return fail("FAT read error");
    }
    fat_buf_sector = sector;
    return true;
}

static bool fat_raw(uint32_t c, uint32_t *out) {
    if (!fat_load(c / 128u)) {
        return false;
    }
    *out = rd32(fat_buf + (c % 128u) * 4u);
    return true;
}

static bool fat_get(uint32_t c, uint32_t *out) {
    uint32_t v;
    if (!fat_raw(c, &v)) {
        return false;
    }
    *out = v & 0x0FFFFFFFu;
    return true;
}

static bool fat_put_raw(uint32_t c, uint32_t v) {
    if (!fat_load(c / 128u)) {
        return false;
    }
    wr32(fat_buf + (c % 128u) * 4u, v);
    fat_dirty = true;
    return true;
}

static bool fat_put(uint32_t c, uint32_t v) {
    uint32_t old;
    if (!fat_raw(c, &old)) {
        return false;
    }
    return fat_put_raw(c, (old & 0xF0000000u) | (v & 0x0FFFFFFFu));
}

static bool write_fsinfo(uint32_t free_count, uint32_t hint) {
    if (!fsinfo_ok) {
        return true;
    }
    uint8_t b[SECTOR];
    if (!dread(fsinfo_sector, 1, b)) {
        return false;
    }
    wr32(b + 488, free_count);
    wr32(b + 492, hint);
    return dwrite(fsinfo_sector, 1, b);
}

/* First change: mark the volume dirty and the free count unknown. */
static bool begin_change(void) {
    if (modified) {
        return true;
    }
    uint32_t v;
    if (!fat_raw(1, &v) || !fat_put_raw(1, v & ~CLEAN_BIT) || !fat_flush() ||
        !write_fsinfo(0xFFFFFFFFu, next_hint)) {
        return false;
    }
    modified = true;
    return true;
}

static bool alloc_cluster(uint32_t prev, uint32_t *out) {
    if (!begin_change()) {
        return false;
    }
    uint32_t first = valid_cluster(next_hint) ? next_hint : 2u;
    uint32_t c = first;
    for (uint32_t n = 0; n < st.clusters; ++n) {
        uint32_t v;
        if (!fat_get(c, &v)) {
            return false;
        }
        if (v == 0u) {
            if (!fat_put(c, EOC) || (prev && !fat_put(prev, c))) {
                return false;
            }
            next_hint = c + 1u;
            --free_delta;
            if (st.free_known && st.free_clusters) {
                --st.free_clusters;
            }
            *out = c;
            return true;
        }
        c = valid_cluster(c + 1u) ? c + 1u : 2u;
    }
    return fail("the USB stick is full");
}

static bool free_chain(uint32_t c) {
    if (!c) {
        return true;
    }
    if (!begin_change()) {
        return false;
    }
    for (uint32_t n = 0; n < st.clusters && valid_cluster(c); ++n) {
        uint32_t next;
        if (!fat_get(c, &next) || !fat_put(c, 0)) {
            return false;
        }
        ++free_delta;
        if (st.free_known) {
            ++st.free_clusters;
        }
        if (c < next_hint) {
            next_hint = c;
        }
        if (next >= BAD || next < 2u) {
            return true;
        }
        c = next;
    }
    return true;
}

/* ---- open / close --------------------------------------------------------- */

bool psre_fatw_open(const psre_fatw_device_t *device, uint64_t partition_lba, uint64_t partition_sectors) {
    if (st.open) {
        (void)psre_fatw_close();
    }
    zero(&st, sizeof(st));
    if (!device || !device->read || !device->write) {
        return fail("no device");
    }
    dev = *device;
    cache_clear();
    st.partition_lba = partition_lba;
    st.partition_sectors = partition_sectors;
    modified = false;
    fat_dirty = false;
    fat_buf_sector = 0xFFFFFFFFu;
    free_delta = 0;
    uint8_t b[SECTOR];
    if (!dread(0, 1, b)) {
        return false;
    }
    uint32_t bps = rd16(b + 11), spc = b[13];
    reserved = rd16(b + 14);
    fat_count = b[16];
    uint32_t total = rd16(b + 19) ? rd16(b + 19) : rd32(b + 32);
    fat_size = rd32(b + 36);
    uint32_t ext = rd16(b + 40);
    st.root_cluster = rd32(b + 44);
    fsinfo_sector = rd16(b + 48);
    if (b[510] != 0x55 || b[511] != 0xAA || bps != SECTOR || !spc || (spc & (spc - 1u)) || spc > 128u ||
        !reserved || !fat_count || fat_count > 4u || rd16(b + 22) != 0u || !fat_size || !total ||
        total > partition_sectors) {
        return fail("not a FAT32 volume");
    }
    st.sectors_per_cluster = spc;
    st.cluster_bytes = spc * SECTOR;
    if (st.cluster_bytes > MAX_CLUSTER_BYTES) {
        return fail("clusters larger than 64 KiB are not supported");
    }
    fat_lba = reserved;
    data_lba = reserved + (uint64_t)fat_count * fat_size;
    if (data_lba >= total) {
        return fail("not a FAT32 volume");
    }
    uint64_t clusters = (total - data_lba) / spc;
    /* FAT32 layout (16-bit FAT size 0, 32-bit FAT size set). Small FAT32 volumes made by Linux mkfs.fat may
       have fewer than 65525 clusters; PSRE's reader mounts them as FAT32, so the writer accepts them too. */
    if (clusters < 16u || clusters > 0x0FFFFFF5u || (clusters + 2u) * 4u > (uint64_t)fat_size * SECTOR) {
        return fail("not a FAT32 volume (damaged)");
    }
    st.clusters = (uint32_t)clusters;
    if (!valid_cluster(st.root_cluster)) {
        return fail("bad root folder cluster");
    }
    mirrored = (ext & 0x80u) == 0u;
    active_fat = mirrored ? 0u : (ext & 0x0Fu);
    if (active_fat >= fat_count) {
        return fail("bad active FAT");
    }
    for (uint32_t i = 0; i < 11u; ++i) {
        st.label[i] = (char)b[71 + i];
    }
    st.label[11] = 0;
    next_hint = 2u;
    fsinfo_ok = false;
    if (fsinfo_sector && fsinfo_sector < reserved && dread(fsinfo_sector, 1, b) && rd32(b) == 0x41615252u &&
        rd32(b + 484) == 0x61417272u) {
        fsinfo_ok = true;
        fsinfo_free = rd32(b + 488);
        uint32_t hint = rd32(b + 492);
        if (valid_cluster(hint)) {
            next_hint = hint;
        }
        if (fsinfo_free <= st.clusters) {
            st.free_known = 1u;
            st.free_clusters = fsinfo_free;
        }
    }
    st.open = true;
    return true;
}

bool psre_fatw_close(void) {
    if (!st.open) {
        return true;
    }
    bool ok = fat_flush();
    if (modified && ok) {
        uint32_t v;
        ok = fat_raw(1, &v) && fat_put_raw(1, v | CLEAN_BIT) && fat_flush();
        uint32_t free_count = 0xFFFFFFFFu;
        if (fsinfo_free <= st.clusters && (int64_t)fsinfo_free + free_delta >= 0) {
            free_count = (uint32_t)((int64_t)fsinfo_free + free_delta);
        }
        ok = write_fsinfo(free_count, next_hint) && ok;
    }
    if (modified && dev.flush) {
        (void)dev.flush(dev.ctx);
    }
    st.open = false;
    modified = false;
    return ok;
}

const psre_fatw_status_t *psre_fatw_get_status(void) {
    return &st;
}

void psre_fatw_set_time(uint16_t year, uint8_t month, uint8_t day, uint8_t hour, uint8_t minute,
                        uint8_t second) {
    if (year < 1980u || year > 2107u || !month || month > 12u || !day || day > 31u) {
        return;
    }
    stamp_date = (uint16_t)(((year - 1980u) << 9) | ((uint32_t)month << 5) | day);
    stamp_time = (uint16_t)(((uint32_t)hour << 11) | ((uint32_t)minute << 5) | (second / 2u));
}

uint32_t psre_fatw_root(void) {
    return st.root_cluster;
}

/* ---- directory iteration -------------------------------------------------- */

typedef struct {
    const uint8_t *raw; /* 32-byte short entry */
    loc_t loc;
    loc_t lfn[MAX_LFN_SLOTS];
    uint32_t lfn_count;
    char long_name[PSRE_FATW_NAME_MAX];
} found_t;

typedef bool (*iter_fn)(void *ctx, const found_t *f); /* false = stop */

static uint8_t lfn_checksum(const uint8_t *short_name) {
    uint8_t sum = 0;
    for (uint32_t i = 0; i < 11u; ++i) {
        sum = (uint8_t)(((sum & 1u) << 7) + (sum >> 1) + short_name[i]);
    }
    return sum;
}

static void format_short(const uint8_t *e, char out[13]) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < 8u && e[i] != ' '; ++i) {
        out[n++] = (char)(i == 0 && e[0] == 0x05 ? 0xE5 : e[i]);
    }
    if (e[8] != ' ') {
        out[n++] = '.';
        for (uint32_t i = 8; i < 11u && e[i] != ' '; ++i) {
            out[n++] = (char)e[i];
        }
    }
    out[n] = 0;
}

/* Calls fn for every used short entry of dir (with its long name and LFN slots). */
static bool iterate(uint32_t dir, iter_fn fn, void *ctx) {
    found_t f;
    uint8_t lfn_sum = 0;
    uint16_t name16[MAX_LFN_SLOTS * 13u + 1u];
    f.lfn_count = 0;
    uint32_t expect_seq = 0;
    uint32_t c = dir;
    for (uint32_t guard = 0; guard < st.clusters && valid_cluster(c); ++guard) {
        for (uint32_t s = 0; s < st.sectors_per_cluster; ++s) {
            if (!dread(cluster_sector(c) + s, 1, iter_buf)) {
                return false;
            }
            for (uint32_t i = 0; i < SECTOR / 32u; ++i) {
                const uint8_t *e = iter_buf + i * 32u;
                if (e[0] == 0x00) {
                    return true;
                }
                if (e[0] == 0xE5) {
                    f.lfn_count = 0;
                    continue;
                }
                if ((e[11] & 0x3Fu) == ATTR_LFN) {
                    uint32_t seq = e[0] & 0x1Fu;
                    if (e[0] & 0x40u) {
                        f.lfn_count = 0;
                        expect_seq = seq;
                        lfn_sum = e[13];
                        for (uint32_t k = 0; k < sizeof(name16) / 2u; ++k) {
                            name16[k] = 0xFFFFu;
                        }
                    }
                    if (!seq || seq > MAX_LFN_SLOTS || seq != expect_seq || e[13] != lfn_sum ||
                        f.lfn_count >= MAX_LFN_SLOTS) {
                        f.lfn_count = 0;
                        expect_seq = 0;
                        continue;
                    }
                    static const uint8_t pos[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
                    for (uint32_t k = 0; k < 13u; ++k) {
                        name16[(seq - 1u) * 13u + k] = rd16(e + pos[k]);
                    }
                    f.lfn[f.lfn_count++] = (loc_t){c, s, i};
                    --expect_seq;
                    continue;
                }
                if (e[11] & ATTR_VOLUME) {
                    f.lfn_count = 0;
                    continue;
                }
                f.long_name[0] = 0;
                if (f.lfn_count && expect_seq == 0 && lfn_checksum(e) == lfn_sum) {
                    uint32_t n = 0;
                    for (uint32_t k = 0; k < f.lfn_count * 13u && n + 1u < sizeof(f.long_name); ++k) {
                        uint16_t ch = name16[k];
                        if (ch == 0u || ch == 0xFFFFu) {
                            break;
                        }
                        f.long_name[n++] = (ch >= 0x20u && ch < 0x7Fu) ? (char)ch : '?';
                    }
                    f.long_name[n] = 0;
                } else {
                    f.lfn_count = 0;
                }
                f.raw = e;
                f.loc = (loc_t){c, s, i};
                if (!fn(ctx, &f)) {
                    return true;
                }
                f.lfn_count = 0;
            }
        }
        uint32_t next;
        if (!fat_get(c, &next)) {
            return false;
        }
        if (next >= BAD || next < 2u) {
            return true;
        }
        c = next;
    }
    return true;
}

static void to_entry(const found_t *f, psre_fatw_entry_t *out) {
    format_short(f->raw, out->short_name);
    scopy(out->name, sizeof(out->name), f->long_name[0] ? f->long_name : out->short_name);
    out->attributes = f->raw[11];
    out->directory = (f->raw[11] & ATTR_DIR) != 0;
    out->first_cluster = ((uint32_t)rd16(f->raw + 20) << 16) | rd16(f->raw + 26);
    out->size = rd32(f->raw + 28);
}

typedef struct {
    const char *want;
    psre_fatw_entry_t entry;
    found_t where;
    bool ok;
} lookup_t;

static bool lookup_fn(void *ctx, const found_t *f) {
    lookup_t *l = (lookup_t *)ctx;
    psre_fatw_entry_t e;
    to_entry(f, &e);
    if (iequal(e.name, l->want) || iequal(e.short_name, l->want)) {
        l->entry = e;
        l->where = *f;
        l->ok = true;
        return false;
    }
    return true;
}

static bool find(uint32_t dir, const char *name, lookup_t *l) {
    l->want = name;
    l->ok = false;
    return iterate(dir, lookup_fn, l) && l->ok;
}

bool psre_fatw_lookup(uint32_t dir, const char *name, psre_fatw_entry_t *out) {
    lookup_t l;
    if (!st.open || !name || !find(dir, name, &l)) {
        return false;
    }
    if (out) {
        *out = l.entry;
    }
    return true;
}

typedef struct {
    psre_fatw_entry_cb cb;
    void *ctx;
} list_t;

static bool list_fn(void *ctx, const found_t *f) {
    list_t *l = (list_t *)ctx;
    if (f->raw[0] == '.') {
        return true;
    }
    psre_fatw_entry_t e;
    to_entry(f, &e);
    return l->cb(l->ctx, &e);
}

bool psre_fatw_list(uint32_t dir, psre_fatw_entry_cb cb, void *ctx) {
    if (!st.open || !cb) {
        return false;
    }
    list_t l = {cb, ctx};
    return iterate(dir, list_fn, &l);
}

bool psre_fatw_resolve_dir(const char *path, uint32_t *dir) {
    if (!st.open || !path || !dir) {
        return false;
    }
    uint32_t cur = st.root_cluster;
    const char *p = path;
    while (*p) {
        while (*p == '\\' || *p == '/') {
            ++p;
        }
        if (!*p) {
            break;
        }
        char part[PSRE_FATW_NAME_MAX];
        uint32_t n = 0;
        while (*p && *p != '\\' && *p != '/' && n + 1u < sizeof(part)) {
            part[n++] = *p++;
        }
        part[n] = 0;
        psre_fatw_entry_t e;
        if (!psre_fatw_lookup(cur, part, &e) || !e.directory) {
            return fail("folder not found on the stick");
        }
        cur = e.first_cluster ? e.first_cluster : st.root_cluster;
    }
    *dir = cur;
    return true;
}

/* ---- names ---------------------------------------------------------------- */

void psre_fatw_clean_name(const char *name, char out[PSRE_FATW_NAME_MAX]) {
    uint32_t n = 0;
    for (uint32_t i = 0; name && name[i] && n + 1u < PSRE_FATW_NAME_MAX; ++i) {
        char c = name[i];
        bool bad = (uint8_t)c < 0x20u || (uint8_t)c >= 0x7Fu || c == '"' || c == '*' || c == '/' ||
                   c == ':' || c == '<' || c == '>' || c == '?' || c == '\\' || c == '|';
        out[n++] = bad ? '_' : c;
    }
    while (n && (out[n - 1u] == ' ' || out[n - 1u] == '.')) {
        --n;
    }
    out[n] = 0;
    uint32_t lead = 0;
    while (out[lead] == ' ') {
        ++lead;
    }
    if (lead) {
        for (uint32_t i = 0; i + lead <= n; ++i) {
            out[i] = out[i + lead];
        }
    }
    if (!out[0]) {
        scopy(out, PSRE_FATW_NAME_MAX, "_");
    }
}

static bool exists(uint32_t dir, const char *name) {
    lookup_t l;
    return find(dir, name, &l);
}

bool psre_fatw_unique_name(uint32_t dir, const char *name, char out[PSRE_FATW_NAME_MAX]) {
    char clean[PSRE_FATW_NAME_MAX];
    psre_fatw_clean_name(name, clean);
    st.error[0] = 0;
    if (!exists(dir, clean)) {
        scopy(out, PSRE_FATW_NAME_MAX, clean);
        return st.error[0] == 0; /* a read error is not "free" */
    }
    uint32_t len = slen(clean), dot = len;
    for (uint32_t i = len; i > 1u; --i) {
        if (clean[i - 1u] == '.') {
            dot = i - 1u;
            break;
        }
    }
    for (uint32_t k = 2; k < 10000u; ++k) {
        char suffix[12] = " (";
        uint32_t s = 2, v = k, digits[6], d = 0;
        while (v) {
            digits[d++] = v % 10u;
            v /= 10u;
        }
        while (d) {
            suffix[s++] = (char)('0' + digits[--d]);
        }
        suffix[s++] = ')';
        suffix[s] = 0;
        uint32_t base = dot;
        if (base + s + (len - dot) + 1u > PSRE_FATW_NAME_MAX) {
            base = PSRE_FATW_NAME_MAX - 1u - s - (len - dot);
        }
        uint32_t n = 0;
        for (uint32_t i = 0; i < base; ++i) {
            out[n++] = clean[i];
        }
        for (uint32_t i = 0; i < s; ++i) {
            out[n++] = suffix[i];
        }
        for (uint32_t i = dot; i < len; ++i) {
            out[n++] = clean[i];
        }
        out[n] = 0;
        if (!exists(dir, out)) {
            return st.error[0] == 0;
        }
    }
    return fail("too many files with the same name");
}

static bool short_char_ok(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '!' || c == '#' || c == '$' || c == '%' ||
           c == '&' || c == '\'' || c == '(' || c == ')' || c == '-' || c == '@' || c == '^' || c == '_' ||
           c == '`' || c == '{' || c == '}' || c == '~';
}

/* True if name is already a valid upper-case 8.3 name (then no long name entry is needed). */
static bool as_short(const char *name, uint8_t out[11]) {
    uint32_t n = slen(name), dot = n;
    for (uint32_t i = 0; i < n; ++i) {
        if (name[i] == '.') {
            if (dot != n) {
                return false;
            }
            dot = i;
        }
    }
    uint32_t base = dot, ext = dot < n ? n - dot - 1u : 0u;
    if (!base || base > 8u || ext > 3u || (dot < n && !ext)) {
        return false;
    }
    for (uint32_t i = 0; i < 11u; ++i) {
        out[i] = ' ';
    }
    for (uint32_t i = 0; i < base; ++i) {
        if (!short_char_ok(name[i])) {
            return false;
        }
        out[i] = (uint8_t)name[i];
    }
    for (uint32_t i = 0; i < ext; ++i) {
        if (!short_char_ok(name[dot + 1u + i])) {
            return false;
        }
        out[8 + i] = (uint8_t)name[dot + 1u + i];
    }
    return out[0] != 0xE5;
}

/* 8.3 names already used in the folder (collected once per new entry; FAT32 folders hold <= 65536). */
#define MAX_SHORT_NAMES 65536u
static uint8_t used_short[MAX_SHORT_NAMES][11];
static uint32_t used_count;

static bool collect_short(void *ctx, const found_t *f) {
    (void)ctx;
    if (used_count < MAX_SHORT_NAMES) {
        for (uint32_t i = 0; i < 11u; ++i) {
            used_short[used_count][i] = f->raw[i];
        }
        ++used_count;
    }
    return true;
}

static bool short_taken(const uint8_t name11[11]) {
    for (uint32_t k = 0; k < used_count; ++k) {
        uint32_t i = 0;
        while (i < 11u && used_short[k][i] == name11[i]) {
            ++i;
        }
        if (i == 11u) {
            return true;
        }
    }
    return false;
}

/* Puts base + "~N" (base cut so the whole fits 8 characters) and ext into out. */
static void alias_candidate(const char *base, uint32_t b, const char *ext, uint32_t e, uint32_t number,
                            uint8_t out[11]) {
    char tail[8];
    uint32_t t = 0, v = number, d = 0, digits[7];
    while (v) {
        digits[d++] = v % 10u;
        v /= 10u;
    }
    tail[t++] = '~';
    while (d) {
        tail[t++] = (char)('0' + digits[--d]);
    }
    uint32_t keep = b + t > 8u ? 8u - t : b;
    for (uint32_t i = 0; i < 11u; ++i) {
        out[i] = ' ';
    }
    for (uint32_t i = 0; i < keep; ++i) {
        out[i] = (uint8_t)base[i];
    }
    for (uint32_t i = 0; i < t; ++i) {
        out[keep + i] = (uint8_t)tail[i];
    }
    for (uint32_t i = 0; i < e; ++i) {
        out[8 + i] = (uint8_t)ext[i];
    }
}

/* NAME~N.EXT not used in dir. Like Windows: ~1..~4 from the name, then two letters + 4 hex digits of a
   hash of the long name ("IM3F2A~1.JPG"), so thousands of similar names stay fast. */
static bool make_alias(uint32_t dir, const char *name, uint8_t out[11]) {
    char base[9] = {0}, ext[4] = {0};
    uint32_t n = slen(name), dot = n;
    for (uint32_t i = n; i > 1u; --i) {
        if (name[i - 1u] == '.') {
            dot = i - 1u;
            break;
        }
    }
    uint32_t b = 0, e = 0;
    for (uint32_t i = 0; i < dot && b < 8u; ++i) {
        char c = upper(name[i]);
        if (c == ' ' || c == '.') {
            continue;
        }
        base[b++] = short_char_ok(c) ? c : '_';
    }
    for (uint32_t i = dot + 1u; i < n && e < 3u; ++i) {
        char c = upper(name[i]);
        if (c == ' ' || c == '.') {
            continue;
        }
        ext[e++] = short_char_ok(c) ? c : '_';
    }
    if (!b) {
        base[b++] = '_';
    }
    used_count = 0;
    if (!iterate(dir, collect_short, 0)) {
        return false;
    }
    for (uint32_t k = 1; k <= 4u; ++k) {
        alias_candidate(base, b, ext, e, k, out);
        if (!short_taken(out)) {
            return true;
        }
    }
    static const char hex[] = "0123456789ABCDEF";
    for (uint32_t salt = 0; salt < 4096u; ++salt) {
        uint32_t h = 2166136261u ^ salt;
        for (uint32_t i = 0; i < n; ++i) {
            h = (h ^ (uint8_t)name[i]) * 16777619u;
        }
        char hb[8];
        uint32_t hl = 0;
        for (uint32_t i = 0; i < 2u && i < b; ++i) {
            hb[hl++] = base[i];
        }
        for (uint32_t i = 0; i < 4u; ++i) {
            hb[hl++] = hex[(h >> (12u - 4u * i)) & 15u];
        }
        for (uint32_t k = 1; k <= 9u; ++k) {
            alias_candidate(hb, hl, ext, e, k, out);
            if (!short_taken(out)) {
                return true;
            }
        }
    }
    return fail("no free 8.3 name");
}

/* ---- entry slots ---------------------------------------------------------- */

static bool zero_cluster(uint32_t c) {
    zero(cbuf, st.cluster_bytes);
    return dwrite(cluster_sector(c), st.sectors_per_cluster, cbuf);
}

/* Finds count consecutive free slots in dir (extending it when needed). */
static bool find_slots(uint32_t dir, uint32_t count, loc_t *slots) {
    uint32_t run = 0, c = dir, last = dir;
    for (uint32_t guard = 0; guard < st.clusters; ++guard) {
        for (uint32_t s = 0; s < st.sectors_per_cluster; ++s) {
            if (!dread(cluster_sector(c) + s, 1, iter_buf)) {
                return false;
            }
            for (uint32_t i = 0; i < SECTOR / 32u; ++i) {
                uint8_t b0 = iter_buf[i * 32u];
                if (b0 == 0x00 || b0 == 0xE5) {
                    slots[run++] = (loc_t){c, s, i};
                    if (run == count) {
                        return true;
                    }
                } else {
                    run = 0;
                }
            }
        }
        last = c;
        uint32_t next;
        if (!fat_get(c, &next)) {
            return false;
        }
        if (next >= BAD || next < 2u) {
            break;
        }
        c = next;
    }
    /* extend the folder by one zeroed cluster (FAT32 folders may be up to 65536 entries) */
    uint32_t added;
    if (!alloc_cluster(last, &added) || !zero_cluster(added)) {
        return false;
    }
    for (uint32_t i = 0; run < count; ++i) {
        slots[run++] = (loc_t){added, i / (SECTOR / 32u), i % (SECTOR / 32u)};
    }
    return true;
}

static bool write_slot(const loc_t *l, const uint8_t *entry) {
    uint64_t at = cluster_sector(l->cluster) + l->sector;
    if (!dread(at, 1, sec)) {
        return false;
    }
    for (uint32_t i = 0; i < 32u; ++i) {
        sec[l->index * 32u + i] = entry[i];
    }
    return dwrite(at, 1, sec);
}

static bool mark_deleted(const loc_t *l) {
    uint64_t at = cluster_sector(l->cluster) + l->sector;
    if (!dread(at, 1, sec)) {
        return false;
    }
    sec[l->index * 32u] = 0xE5;
    return dwrite(at, 1, sec);
}

static void short_entry(uint8_t e[32], const uint8_t name11[11], uint8_t attr, uint32_t cluster,
                        uint32_t size) {
    zero(e, 32);
    for (uint32_t i = 0; i < 11u; ++i) {
        e[i] = name11[i];
    }
    e[11] = attr;
    wr16(e + 14, stamp_time);
    wr16(e + 16, stamp_date);
    wr16(e + 18, stamp_date);
    wr16(e + 20, (uint16_t)(cluster >> 16));
    wr16(e + 22, stamp_time);
    wr16(e + 24, stamp_date);
    wr16(e + 26, (uint16_t)cluster);
    wr32(e + 28, size);
}

/* Writes the long-name entries and the short entry for name in dir. */
static bool create_entry(uint32_t dir, const char *name, uint8_t attr, uint32_t cluster, uint32_t size) {
    if (!begin_change()) {
        return false;
    }
    uint8_t name11[11];
    bool plain = as_short(name, name11);
    if (!plain && !make_alias(dir, name, name11)) {
        return false;
    }
    uint32_t len = slen(name);
    uint32_t lfn = plain ? 0u : (len + 12u) / 13u;
    if (lfn > MAX_LFN_SLOTS) {
        return fail("name too long");
    }
    loc_t slots[MAX_LFN_SLOTS + 1u];
    if (!find_slots(dir, lfn + 1u, slots)) {
        return false;
    }
    uint8_t sum = lfn_checksum(name11);
    static const uint8_t pos[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
    for (uint32_t k = 0; k < lfn; ++k) {
        uint32_t seq = lfn - k; /* stored last part first */
        uint8_t e[32];
        zero(e, 32);
        e[0] = (uint8_t)(seq | (k == 0 ? 0x40u : 0u));
        e[11] = ATTR_LFN;
        e[13] = sum;
        for (uint32_t j = 0; j < 13u; ++j) {
            uint32_t at = (seq - 1u) * 13u + j;
            uint16_t ch = at < len ? (uint16_t)(uint8_t)name[at] : (at == len ? 0u : 0xFFFFu);
            wr16(e + pos[j], ch);
        }
        if (!write_slot(&slots[k], e)) {
            return false;
        }
    }
    uint8_t e[32];
    short_entry(e, name11, attr, cluster, size);
    return write_slot(&slots[lfn], e);
}

/* ---- folders -------------------------------------------------------------- */

bool psre_fatw_mkdir(uint32_t parent, const char *name, bool merge, uint32_t *cluster, bool *existed) {
    if (!st.open) {
        return fail("not open");
    }
    st.error[0] = 0;
    char clean[PSRE_FATW_NAME_MAX];
    psre_fatw_clean_name(name, clean);
    if (existed) {
        *existed = false;
    }
    lookup_t l;
    if (find(parent, clean, &l)) {
        if (merge && l.entry.directory) {
            if (existed) {
                *existed = true;
            }
            if (cluster) {
                *cluster = l.entry.first_cluster ? l.entry.first_cluster : st.root_cluster;
            }
            return true;
        }
        return fail("a file or folder with that name exists");
    }
    if (st.error[0]) {
        return false;
    }
    uint32_t c;
    if (!alloc_cluster(0, &c) || !zero_cluster(c)) {
        return false;
    }
    /* "." and ".." (".." of a folder in the root points to cluster 0) */
    uint8_t dot[11] = {'.', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '};
    uint8_t dotdot[11] = {'.', '.', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '};
    zero(sec, SECTOR);
    short_entry(sec, dot, ATTR_DIR, c, 0);
    short_entry(sec + 32, dotdot, ATTR_DIR, parent == st.root_cluster ? 0u : parent, 0);
    if (!dwrite(cluster_sector(c), 1, sec)) {
        return false;
    }
    if (!create_entry(parent, clean, ATTR_DIR, c, 0)) {
        (void)free_chain(c);
        return false;
    }
    ++st.dirs_created;
    if (cluster) {
        *cluster = c;
    }
    return true;
}

/* ---- files ---------------------------------------------------------------- */

bool psre_fatw_file_begin(psre_fatw_file_t *f, uint32_t parent, const char *name) {
    if (!st.open || !f) {
        return fail("not open");
    }
    st.error[0] = 0;
    zero(f, sizeof(*f));
    psre_fatw_clean_name(name, f->name);
    if (exists(parent, f->name)) {
        return fail("a file or folder with that name exists");
    }
    if (st.error[0]) {
        return false;
    }
    f->parent = parent;
    f->active = true;
    return true;
}

static bool flush_cluster(psre_fatw_file_t *f, const uint8_t *data) {
    uint32_t c;
    if (!alloc_cluster(f->last, &c)) {
        return false;
    }
    if (!f->first) {
        f->first = c;
    }
    f->last = c;
    return dwrite(cluster_sector(c), st.sectors_per_cluster, data);
}

bool psre_fatw_file_write(psre_fatw_file_t *f, const void *data, uint32_t length) {
    if (!st.open || !f || !f->active) {
        return fail("no file being written");
    }
    if ((uint64_t)f->size + length > 0xFFFFFFFFull) {
        return fail("file larger than 4 GiB: FAT32 cannot store it");
    }
    const uint8_t *p = (const uint8_t *)data;
    while (length) {
        if (!f->fill && length >= st.cluster_bytes) { /* whole clusters straight from the caller */
            if (!flush_cluster(f, p)) {
                return false;
            }
            p += st.cluster_bytes;
            length -= st.cluster_bytes;
            f->size += st.cluster_bytes;
            continue;
        }
        uint32_t take = st.cluster_bytes - f->fill;
        if (take > length) {
            take = length;
        }
        for (uint32_t i = 0; i < take; ++i) {
            cbuf[f->fill + i] = p[i];
        }
        f->fill += take;
        f->size += take;
        p += take;
        length -= take;
        if (f->fill == st.cluster_bytes) {
            if (!flush_cluster(f, cbuf)) {
                return false;
            }
            f->fill = 0;
        }
    }
    return true;
}

bool psre_fatw_file_end(psre_fatw_file_t *f) {
    if (!st.open || !f || !f->active) {
        return fail("no file being written");
    }
    if (f->fill) {
        zero(cbuf + f->fill, st.cluster_bytes - f->fill);
        if (!flush_cluster(f, cbuf)) {
            psre_fatw_file_abort(f);
            return false;
        }
        f->fill = 0;
    }
    if (!fat_flush() || !create_entry(f->parent, f->name, ATTR_ARCHIVE, f->first, f->size)) {
        psre_fatw_file_abort(f);
        return false;
    }
    f->active = false;
    ++st.files_written;
    return true;
}

void psre_fatw_file_abort(psre_fatw_file_t *f) {
    if (!f || !f->active) {
        return;
    }
    (void)free_chain(f->first);
    (void)fat_flush();
    f->active = false;
    f->first = f->last = 0;
}

/* ---- delete --------------------------------------------------------------- */

static uint8_t tree_buf[MAX_DEPTH][SECTOR];

/* Frees everything below the folder at dir (not the folder itself). */
static bool free_tree(uint32_t dir, uint32_t depth) {
    if (depth >= MAX_DEPTH) {
        return fail("folders nested too deeply to delete");
    }
    uint32_t c = dir;
    for (uint32_t guard = 0; guard < st.clusters && valid_cluster(c); ++guard) {
        for (uint32_t s = 0; s < st.sectors_per_cluster; ++s) {
            if (!dread(cluster_sector(c) + s, 1, tree_buf[depth])) {
                return false;
            }
            for (uint32_t i = 0; i < SECTOR / 32u; ++i) {
                const uint8_t *e = tree_buf[depth] + i * 32u;
                if (e[0] == 0x00) {
                    return true;
                }
                if (e[0] == 0xE5 || e[0] == '.' || (e[11] & 0x3Fu) == ATTR_LFN || (e[11] & ATTR_VOLUME)) {
                    continue;
                }
                uint32_t first = ((uint32_t)rd16(e + 20) << 16) | rd16(e + 26);
                if ((e[11] & ATTR_DIR) && valid_cluster(first) && first != dir) {
                    if (!free_tree(first, depth + 1u)) {
                        return false;
                    }
                }
                if (valid_cluster(first) && first != dir && !free_chain(first)) {
                    return false;
                }
                ++st.entries_deleted;
            }
        }
        uint32_t next;
        if (!fat_get(c, &next)) {
            return false;
        }
        if (next >= BAD || next < 2u) {
            return true;
        }
        c = next;
    }
    return true;
}

bool psre_fatw_delete(uint32_t parent, const char *name) {
    if (!st.open) {
        return fail("not open");
    }
    st.error[0] = 0;
    lookup_t l;
    if (!find(parent, name, &l)) {
        return st.error[0] ? false : fail("not found");
    }
    if (l.where.raw[0] == '.') {
        return fail("cannot delete . or ..");
    }
    if (l.entry.attributes & (ATTR_SYSTEM | ATTR_VOLUME)) {
        return fail("system files are not deleted");
    }
    if (!begin_change()) {
        return false;
    }
    found_t where = l.where;
    uint32_t first = l.entry.first_cluster;
    /* the entry goes first: if PSRE stops halfway, the rest are only unreferenced clusters */
    for (uint32_t k = 0; k < where.lfn_count; ++k) {
        if (!mark_deleted(&where.lfn[k])) {
            return false;
        }
    }
    if (!mark_deleted(&where.loc)) {
        return false;
    }
    ++st.entries_deleted;
    if (l.entry.directory && valid_cluster(first) && !free_tree(first, 0)) {
        return false;
    }
    if (valid_cluster(first) && first != st.root_cluster && !free_chain(first)) {
        return false;
    }
    return fat_flush();
}
