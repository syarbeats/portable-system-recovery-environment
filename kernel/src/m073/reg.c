/*
 * M073 - Read-only registry hive reader (see psre/m073/reg.h).
 *
 * regf layout used here: a 4096-byte base block ("regf", root key cell at 0x24, hive-bins size at 0x28),
 * then hive bins holding cells. A cell starts with a signed 32-bit size (negative = in use); offsets inside
 * the hive are relative to the first bin (file offset 4096).
 *   nk (key):   +0x14 subkey count, +0x1C subkey list, +0x24 value count, +0x28 value list,
 *               +0x48 name length, +0x02 flags (0x20 = ASCII name), +0x4C name
 *   lf/lh/li/ri subkey lists, vk (value): +0x02 name length, +0x04 data size (bit 31 = data inline),
 *               +0x08 data offset, +0x0C type, +0x10 flags (1 = ASCII name), +0x14 name
 */
#include <psre/m073/reg.h>

#define BIN_START    4096u
#define MAX_LIST     65536u
#define MAX_DEPTH    4u
#define REG_SZ       1u
#define REG_EXPAND   2u
#define REG_MULTI    7u
#define BIG_DATA_MIN 16345u

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static char lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

/* Reads len bytes at hive offset off (relative to the first bin). */
static bool hread(const psre_reg_hive_t *h, uint32_t off, void *buf, uint32_t len) {
    uint64_t abs = (uint64_t)BIN_START + off;
    if (off == 0xFFFFFFFFu || (uint64_t)off + len > h->data_size || abs + len > h->file_size) {
        return false;
    }
    return h->read(h->ctx, abs, buf, len);
}

/* Size of the data of the allocated cell at off (without the 4-byte size field). */
static bool cell_size(const psre_reg_hive_t *h, uint32_t off, uint32_t *size) {
    uint8_t b[4];
    if (!hread(h, off, b, 4)) {
        return false;
    }
    int32_t s = (int32_t)rd32(b);
    if (s >= 0 || s == INT32_MIN || (uint32_t)(-s) < 8u) {
        return false; /* free or broken cell */
    }
    *size = (uint32_t)(-s) - 4u;
    return true;
}

bool psre_reg_open(psre_reg_hive_t *h, psre_reg_read_fn read, void *ctx, uint64_t file_size) {
    if (!h || !read || file_size < BIN_START + 32u) {
        return false;
    }
    h->read = read;
    h->ctx = ctx;
    h->file_size = file_size;
    uint8_t base[64];
    if (!read(ctx, 0, base, sizeof(base)) || base[0] != 'r' || base[1] != 'e' || base[2] != 'g' ||
        base[3] != 'f') {
        return false;
    }
    h->root = rd32(base + 0x24);
    h->data_size = rd32(base + 0x28);
    if ((uint64_t)BIN_START + h->data_size > file_size) {
        h->data_size = (uint32_t)(file_size - BIN_START); /* trust the file over a truncated header */
    }
    uint8_t sig[2];
    return hread(h, h->root + 4u, sig, 2) && sig[0] == 'n' && sig[1] == 'k';
}

/* Reads a key node; name receives the key name (ASCII, lower-cased if fold). */
typedef struct {
    uint32_t subkeys, subkey_list, values, value_list;
    char name[PSRE_REG_NAME_MAX];
} nk_t;

static bool read_name(const uint8_t *raw, uint32_t len, bool ascii, char *out, uint32_t cap) {
    uint32_t n = 0;
    if (ascii) {
        for (uint32_t i = 0; i < len && n + 1u < cap; ++i) {
            out[n++] = (raw[i] >= 0x20 && raw[i] < 0x7F) ? (char)raw[i] : '?';
        }
    } else {
        for (uint32_t i = 0; i + 1u < len && n + 1u < cap; i += 2) {
            uint16_t ch = rd16(raw + i);
            out[n++] = (ch >= 0x20 && ch < 0x7F) ? (char)ch : '?';
        }
    }
    out[n] = 0;
    return true;
}

static bool read_nk(const psre_reg_hive_t *h, uint32_t off, nk_t *k) {
    uint8_t b[0x4C + 512];
    uint32_t size;
    if (!cell_size(h, off, &size) || size < 0x4Cu) {
        return false;
    }
    uint32_t take = size < sizeof(b) ? size : (uint32_t)sizeof(b);
    if (!hread(h, off + 4u, b, take) || b[0] != 'n' || b[1] != 'k') {
        return false;
    }
    k->subkeys = rd32(b + 0x14);
    k->subkey_list = rd32(b + 0x1C);
    k->values = rd32(b + 0x24);
    k->value_list = rd32(b + 0x28);
    uint32_t name_len = rd16(b + 0x48);
    bool ascii = (rd16(b + 0x02) & 0x20u) != 0;
    if (0x4Cu + name_len > take) {
        name_len = take - 0x4Cu;
    }
    return read_name(b + 0x4C, name_len, ascii, k->name, sizeof(k->name));
}

static bool name_equal(const char *a, const char *b) {
    while (*a && *b) {
        if (lower(*a) != lower(*b)) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == *b;
}

/* Walks a subkey list (lf/lh/li/ri), calling cb with each key node offset. */
typedef bool (*node_fn)(const psre_reg_hive_t *h, uint32_t key, void *ctx); /* false = stop */

static bool walk_list(const psre_reg_hive_t *h, uint32_t list, node_fn fn, void *ctx, uint32_t depth,
                      bool *stopped) {
    uint8_t head[4];
    if (depth > MAX_DEPTH || !hread(h, list + 4u, head, 4)) {
        return false;
    }
    uint32_t count = rd16(head + 2);
    if (count > MAX_LIST) {
        return false;
    }
    bool pairs = (head[0] == 'l' && (head[1] == 'f' || head[1] == 'h'));
    bool single = (head[0] == 'l' && head[1] == 'i') || (head[0] == 'r' && head[1] == 'i');
    if (!pairs && !single) {
        return false;
    }
    uint32_t stride = pairs ? 8u : 4u;
    uint8_t chunk[512];
    uint32_t per = sizeof(chunk) / stride;
    for (uint32_t i = 0; i < count; i += per) {
        uint32_t n = count - i < per ? count - i : per;
        if (!hread(h, list + 8u + i * stride, chunk, n * stride)) {
            return false;
        }
        for (uint32_t j = 0; j < n; ++j) {
            uint32_t target = rd32(chunk + j * stride);
            if (head[0] == 'r') {
                if (!walk_list(h, target, fn, ctx, depth + 1u, stopped)) {
                    return false;
                }
                if (*stopped) {
                    return true;
                }
            } else if (!fn(h, target, ctx)) {
                *stopped = true;
                return true;
            }
        }
    }
    return true;
}

typedef struct {
    const char *want;
    uint32_t found;
    bool ok;
} find_t;

static bool find_fn(const psre_reg_hive_t *h, uint32_t key, void *ctx) {
    find_t *f = (find_t *)ctx;
    nk_t k;
    if (read_nk(h, key, &k) && name_equal(k.name, f->want)) {
        f->found = key;
        f->ok = true;
        return false;
    }
    return true;
}

bool psre_reg_find_subkey(const psre_reg_hive_t *h, uint32_t parent, const char *name, uint32_t *key) {
    nk_t k;
    if (!h || !name || !key || !read_nk(h, parent, &k) || !k.subkeys) {
        return false;
    }
    find_t f = {name, 0, false};
    bool stopped = false;
    if (!walk_list(h, k.subkey_list, find_fn, &f, 0, &stopped)) {
        return false;
    }
    if (f.ok) {
        *key = f.found;
    }
    return f.ok;
}

bool psre_reg_find_key(const psre_reg_hive_t *h, const char *path, uint32_t *key) {
    if (!h || !path || !key) {
        return false;
    }
    uint32_t cur = h->root;
    while (*path) {
        char part[PSRE_REG_NAME_MAX];
        uint32_t n = 0;
        while (*path && *path != '\\' && n + 1u < sizeof(part)) {
            part[n++] = *path++;
        }
        part[n] = 0;
        while (*path == '\\') {
            ++path;
        }
        if (!n) {
            continue;
        }
        if (!psre_reg_find_subkey(h, cur, part, &cur)) {
            return false;
        }
    }
    *key = cur;
    return true;
}

typedef struct {
    psre_reg_key_cb cb;
    void *ctx;
} subkeys_t;

static bool subkeys_fn(const psre_reg_hive_t *h, uint32_t key, void *ctx) {
    subkeys_t *s = (subkeys_t *)ctx;
    nk_t k;
    if (!read_nk(h, key, &k)) {
        return true; /* skip a broken key */
    }
    return s->cb(s->ctx, k.name, key);
}

bool psre_reg_subkeys(const psre_reg_hive_t *h, uint32_t key, psre_reg_key_cb cb, void *ctx) {
    nk_t k;
    if (!h || !cb || !read_nk(h, key, &k)) {
        return false;
    }
    if (!k.subkeys) {
        return true;
    }
    subkeys_t s = {cb, ctx};
    bool stopped = false;
    return walk_list(h, k.subkey_list, subkeys_fn, &s, 0, &stopped);
}

/* Converts value data to text (strings only). */
static void value_text(const psre_reg_hive_t *h, uint32_t type, uint32_t size_field, uint32_t data_off,
                       char *out, uint32_t cap) {
    out[0] = 0;
    if (type != REG_SZ && type != REG_EXPAND && type != REG_MULTI) {
        return;
    }
    uint8_t raw[PSRE_REG_TEXT_MAX * 2u];
    uint32_t len;
    if (size_field & 0x80000000u) {
        len = size_field & 0x7FFFFFFFu;
        if (len > 4u) {
            len = 4u;
        }
        for (uint32_t i = 0; i < len; ++i) {
            raw[i] = (uint8_t)(data_off >> (8u * i));
        }
    } else {
        len = size_field;
        uint32_t csize;
        if (len >= BIG_DATA_MIN || !cell_size(h, data_off, &csize)) {
            return;
        }
        if (len > csize) {
            len = csize;
        }
        if (len > sizeof(raw)) {
            len = sizeof(raw);
        }
        if (!hread(h, data_off + 4u, raw, len)) {
            return;
        }
    }
    uint32_t n = 0;
    for (uint32_t i = 0; i + 1u < len && n + 1u < cap; i += 2) {
        uint16_t ch = rd16(raw + i);
        if (!ch) {
            if (type != REG_MULTI || (i + 3u < len && !rd16(raw + i + 2u))) {
                break;
            }
            out[n++] = ' ';
            continue;
        }
        out[n++] = (ch >= 0x20 && ch < 0x7F) ? (char)ch : '?';
    }
    while (n && out[n - 1u] == ' ') {
        --n;
    }
    out[n] = 0;
}

bool psre_reg_values(const psre_reg_hive_t *h, uint32_t key, psre_reg_value_cb cb, void *ctx) {
    nk_t k;
    if (!h || !cb || !read_nk(h, key, &k)) {
        return false;
    }
    if (!k.values) {
        return true;
    }
    if (k.values > MAX_LIST) {
        return false;
    }
    for (uint32_t i = 0; i < k.values; ++i) {
        uint8_t off[4];
        if (!hread(h, k.value_list + 4u + i * 4u, off, 4)) {
            return false;
        }
        uint32_t vk = rd32(off);
        uint8_t b[0x14 + 256];
        uint32_t size;
        if (!cell_size(h, vk, &size) || size < 0x14u) {
            continue;
        }
        uint32_t take = size < sizeof(b) ? size : (uint32_t)sizeof(b);
        if (!hread(h, vk + 4u, b, take) || b[0] != 'v' || b[1] != 'k') {
            continue;
        }
        uint32_t name_len = rd16(b + 0x02);
        if (0x14u + name_len > take) {
            name_len = take - 0x14u;
        }
        char name[PSRE_REG_NAME_MAX];
        read_name(b + 0x14, name_len, (rd16(b + 0x10) & 1u) != 0, name, sizeof(name));
        char text[PSRE_REG_TEXT_MAX];
        uint32_t type = rd32(b + 0x0C);
        value_text(h, type, rd32(b + 0x04), rd32(b + 0x08), text, sizeof(text));
        if (!cb(ctx, name, type, text)) {
            return true;
        }
    }
    return true;
}

typedef struct {
    const char *want;
    char *out;
    uint32_t cap;
    bool found;
} get_t;

static bool get_fn(void *ctx, const char *name, uint32_t type, const char *text) {
    get_t *g = (get_t *)ctx;
    (void)type;
    if (!name_equal(name, g->want)) {
        return true;
    }
    uint32_t i = 0;
    for (; text[i] && i + 1u < g->cap; ++i) {
        g->out[i] = text[i];
    }
    g->out[i] = 0;
    g->found = true;
    return false;
}

bool psre_reg_get_string(const psre_reg_hive_t *h, uint32_t key, const char *name, char *out, uint32_t cap) {
    if (!out || !cap) {
        return false;
    }
    out[0] = 0;
    get_t g = {name ? name : "", out, cap, false};
    return psre_reg_values(h, key, get_fn, &g) && g.found;
}
