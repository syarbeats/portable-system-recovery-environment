/*
 * M073 - Malware signature database (formats: see psre/m073/sigdb.h).
 *
 * Building is done in two passes over all sources: the first pass validates every line and counts what it
 * needs, one block of memory is allocated, the second pass fills it in. Hash tables are then sorted for
 * binary search; byte patterns are compiled to tokens and indexed by two bytes of their longest literal.
 */
#include <psre/m073/sigdb.h>

#define NO_NAME       0xFFFFFFFFu /* allow-list entry */
#define ANY_SIZE      0xFFFFFFFFu
#define FILTER_BITS   20u
#define FILTER_BYTES  ((1u << FILTER_BITS) / 8u)
#define MAX_TOKENS    256u  /* per pattern */
#define MAX_DATA      4096u /* literal bytes per pattern */
#define MATCH_BUDGET  200000u
#define MAX_POSITIONS 65536u /* starts tried for a pattern with a fixed offset range */
#define SLOW_MAX      64u    /* patterns without a two-byte literal */

enum {
    TOK_LIT = 1,
    TOK_SKIP,
    TOK_NIB,
    TOK_GAP,
    TOK_ALT
};

enum {
    OFF_ANY = 0,
    OFF_ABS,
    OFF_EOF,
    OFF_EP
};

typedef struct {
    uint8_t type;
    uint8_t alt_count; /* TOK_ALT: number of options */
    uint16_t len;      /* LIT/ALT: bytes per option */
    uint32_t a, b;     /* SKIP: a = count; NIB: a = value, b = mask; GAP: a = min, b = max */
    uint32_t data;     /* LIT/ALT: offset in the data pool */
} token_t;

typedef struct {
    uint32_t name;
    uint32_t first_token;
    uint16_t token_count;
    uint16_t anchor;  /* index of the anchor literal token (relative) */
    uint16_t key_off; /* offset of the two key bytes inside the anchor literal */
    uint8_t target;
    uint8_t offset_kind;
    int64_t offset;
    uint32_t range;
    int32_t next; /* next pattern in the same bucket */
} pattern_t;

typedef struct {
    uint8_t *base;
    uint32_t count;
    uint32_t stride; /* hash bytes + 4 (size) + 4 (name) */
    uint32_t hash_len;
    uint32_t wildcard; /* entries with size '*' */
} table_t;

static psre_sigdb_source_t sources[PSRE_SIGDB_MAX_SOURCES];
static uint32_t source_count;
static psre_sigdb_stats_t stats;

/* the database block */
static uint8_t *block;
static uint64_t block_size;
static char *names;
static uint32_t names_used;
static table_t file_tab[PSRE_HASH_KINDS], sect_tab[PSRE_HASH_KINDS];
static uint8_t *file_filter[PSRE_HASH_KINDS], *sect_filter; /* size filters, one per file-hash kind */
static token_t *tokens;
static uint32_t tokens_used;
static uint8_t *data_pool;
static uint32_t data_used;
static pattern_t *patterns;
static uint32_t pattern_count;
static int32_t *heads; /* 65536 buckets */
static uint32_t *slow; /* patterns matched at every position (no usable literal) */
static uint32_t slow_count;
static uint32_t *fixed; /* patterns with an offset other than '*' */
static uint32_t fixed_count;
static uint64_t *ignore;
static uint32_t ignore_count;

/* pass-1 counters */
typedef struct {
    uint64_t name_bytes;
    uint32_t file[PSRE_HASH_KINDS], sect[PSRE_HASH_KINDS];
    uint32_t patterns, tokens, data, slow, fixed, ignore;
} counts_t;

static const uint32_t hash_lengths[PSRE_HASH_KINDS] = {16u, 20u, 32u};

/* ---- built-in signatures -------------------------------------------------- */

/* The EICAR anti-virus test file (https://www.eicar.org): harmless, recognised by every scanner. */
static const char builtin_hdb[] = "# PSRE built-in signatures\n"
                                  "44d88612fea8a8f36de82e1278abb02f:68:Eicar-Test-Signature\n";
static const char builtin_hsb[] =
    "3395856ce81f2b7382dee72602f798b642f14140:68:Eicar-Test-Signature\n"
    "275a021bbfb6489e54d471899f7db9d1663fc695ec2fe2a2c4538aabf651fd0f:68:Eicar-Test-Signature\n";
static const char builtin_ndb[] =
    "Eicar-Test-Signature.Body:0:0,256:"
    "58354f2150254041505b345c505a58353428505e2937434329377d2445494341522d5354414e444152442d414e544956495255"
    "532d544553542d46494c45\n";

/* ---- small helpers -------------------------------------------------------- */

static uint64_t slen(const char *s) {
    uint64_t n = 0;
    while (s && s[n]) {
        ++n;
    }
    return n;
}

static void zero(void *p, uint64_t n) {
    uint8_t *b = (uint8_t *)p;
    for (uint64_t i = 0; i < n; ++i) {
        b[i] = 0;
    }
}

static bool ends_with(const char *s, const char *suffix) {
    uint64_t a = slen(s), b = slen(suffix);
    if (b > a) {
        return false;
    }
    for (uint64_t i = 0; i < b; ++i) {
        char x = s[a - b + i];
        if (x >= 'A' && x <= 'Z') {
            x = (char)(x + 32);
        }
        if (x != suffix[i]) {
            return false;
        }
    }
    return true;
}

static uint64_t fnv(const char *s, uint64_t n) {
    uint64_t h = 1469598103934665603ull;
    for (uint64_t i = 0; i < n; ++i) {
        h ^= (uint8_t)s[i];
        h *= 1099511628211ull;
    }
    return h;
}

static int hexv(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

typedef struct {
    const char *p;
    uint32_t n;
} slice_t;

/* Splits a line at ':' into at most max fields; returns the number of fields. */
static uint32_t split(const char *line, uint32_t len, slice_t *f, uint32_t max) {
    uint32_t count = 0, start = 0;
    for (uint32_t i = 0; i <= len && count < max; ++i) {
        if (i == len || line[i] == ':') {
            f[count].p = line + start;
            f[count].n = i - start;
            ++count;
            start = i + 1;
        }
    }
    return count;
}

static bool parse_u64(slice_t s, uint64_t *out) {
    if (!s.n || s.n > 19u) {
        return false;
    }
    uint64_t v = 0;
    for (uint32_t i = 0; i < s.n; ++i) {
        if (s.p[i] < '0' || s.p[i] > '9') {
            return false;
        }
        v = v * 10u + (uint64_t)(s.p[i] - '0');
    }
    *out = v;
    return true;
}

/* "*" or a decimal size; sizes that do not fit 32 bits never match. */
static bool parse_size(slice_t s, uint32_t *out) {
    if (s.n == 1 && s.p[0] == '*') {
        *out = ANY_SIZE;
        return true;
    }
    uint64_t v;
    if (!parse_u64(s, &v)) {
        return false;
    }
    *out = v >= ANY_SIZE ? ANY_SIZE - 1u : (uint32_t)v;
    return true;
}

static bool hash_kind(uint32_t hex_len, psre_hash_kind_t *kind) {
    for (uint32_t k = 0; k < PSRE_HASH_KINDS; ++k) {
        if (hex_len == hash_lengths[k] * 2u) {
            *kind = (psre_hash_kind_t)k;
            return true;
        }
    }
    return false;
}

static bool parse_hash(slice_t s, uint8_t *out, uint32_t n) {
    if (s.n != n * 2u) {
        return false;
    }
    for (uint32_t i = 0; i < n; ++i) {
        int hi = hexv(s.p[2u * i]), lo = hexv(s.p[2u * i + 1u]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

static uint32_t add_name(slice_t s, bool write) {
    uint32_t n = s.n < PSRE_SIGDB_NAME_MAX - 1u ? s.n : PSRE_SIGDB_NAME_MAX - 1u;
    uint32_t at = names_used;
    if (write) {
        for (uint32_t i = 0; i < n; ++i) {
            names[at + i] = s.p[i];
        }
        names[at + n] = 0;
    }
    names_used += n + 1u;
    return at;
}

static uint32_t filter_index(uint64_t size) {
    return (uint32_t)((size * 0x9E3779B97F4A7C15ull) >> (64u - FILTER_BITS));
}

static void filter_set(uint8_t *f, uint64_t size) {
    uint32_t i = filter_index(size);
    f[i >> 3] |= (uint8_t)(1u << (i & 7u));
}

static bool filter_get(const uint8_t *f, uint64_t size) {
    uint32_t i = filter_index(size);
    return (f[i >> 3] & (1u << (i & 7u))) != 0;
}

/* ---- hash lines ----------------------------------------------------------- */

static void put_hash(table_t *t, uint8_t *filter, const uint8_t *hash, uint32_t size, uint32_t name) {
    uint8_t *e = t->base + (uint64_t)t->count * t->stride;
    for (uint32_t i = 0; i < t->hash_len; ++i) {
        e[i] = hash[i];
    }
    uint8_t *p = e + t->hash_len;
    for (uint32_t i = 0; i < 4u; ++i) {
        p[i] = (uint8_t)(size >> (8u * i));
        p[4u + i] = (uint8_t)(name >> (8u * i));
    }
    if (size == ANY_SIZE) {
        ++t->wildcard;
    } else {
        filter_set(filter, size);
    }
    ++t->count;
}

/* hash:size:name (file) or size:hash:name (section). allow: .fp/.sfp. */
static bool parse_hash_line(const char *line, uint32_t len, bool section, bool allow, counts_t *c,
                            bool write) {
    slice_t f[4];
    uint32_t nf = split(line, len, f, 4);
    if (nf < 3u) {
        return false;
    }
    slice_t hs = section ? f[1] : f[0];
    slice_t ss = section ? f[0] : f[1];
    psre_hash_kind_t kind;
    uint32_t size;
    uint8_t hash[32];
    if (!hash_kind(hs.n, &kind) || !parse_hash(hs, hash, hash_lengths[kind]) || !parse_size(ss, &size) ||
        !f[2].n) {
        return false;
    }
    if (!write) {
        if (section) {
            ++c->sect[kind];
        } else {
            ++c->file[kind];
        }
        if (!allow) {
            c->name_bytes += (f[2].n < PSRE_SIGDB_NAME_MAX ? f[2].n : PSRE_SIGDB_NAME_MAX) + 1u;
        }
        return true;
    }
    uint32_t name = allow ? NO_NAME : add_name(f[2], true);
    if (section) {
        put_hash(&sect_tab[kind], sect_filter, hash, size, name);
        ++stats.section_hashes[kind];
    } else {
        put_hash(&file_tab[kind], file_filter[kind], hash, size, name);
        if (allow) {
            ++stats.allow_hashes;
        } else {
            ++stats.file_hashes[kind];
        }
    }
    return true;
}

/* ---- byte patterns -------------------------------------------------------- */

typedef struct {
    token_t tok[MAX_TOKENS];
    uint32_t count;
    uint8_t data[MAX_DATA];
    uint32_t data_len;
} compiled_t;

static compiled_t scratch;

static bool emit(compiled_t *c, uint8_t type, uint32_t a, uint32_t b) {
    if (c->count >= MAX_TOKENS) {
        return false;
    }
    token_t *t = &c->tok[c->count++];
    t->type = type;
    t->alt_count = 0;
    t->len = 0;
    t->a = a;
    t->b = b;
    t->data = c->data_len;
    return true;
}

static bool emit_byte(compiled_t *c, uint8_t v) {
    if (c->data_len >= MAX_DATA) {
        return false;
    }
    token_t *last = c->count ? &c->tok[c->count - 1u] : 0;
    if (!last || last->type != TOK_LIT || last->data + last->len != c->data_len) {
        if (!emit(c, TOK_LIT, 0, 0)) {
            return false;
        }
        last = &c->tok[c->count - 1u];
    }
    c->data[c->data_len++] = v;
    ++last->len;
    return true;
}

static bool emit_skip(compiled_t *c, uint32_t n) {
    token_t *last = c->count ? &c->tok[c->count - 1u] : 0;
    if (last && last->type == TOK_SKIP) {
        last->a += n;
        return true;
    }
    return emit(c, TOK_SKIP, n, 0);
}

static bool parse_dec(const char *s, uint32_t n, uint32_t *i, uint32_t *out) {
    uint32_t v = 0, digits = 0;
    while (*i < n && s[*i] >= '0' && s[*i] <= '9' && digits < 9u) {
        v = v * 10u + (uint32_t)(s[*i] - '0');
        ++*i;
        ++digits;
    }
    *out = v;
    return digits > 0u;
}

/* Compiles a hex signature into c. Returns false if malformed or unsupported. */
static bool compile_hex(const char *s, uint32_t n, compiled_t *c) {
    c->count = 0;
    c->data_len = 0;
    uint32_t i = 0;
    while (i < n) {
        char ch = s[i];
        if (ch == '*') {
            if (!emit(c, TOK_GAP, 0, 0xFFFFFFFFu)) {
                return false;
            }
            ++i;
        } else if (ch == '{' || ch == '[') {
            char close = ch == '{' ? '}' : ']';
            ++i;
            uint32_t lo = 0, hi = 0xFFFFFFFFu;
            bool have_lo = parse_dec(s, n, &i, &lo);
            if (i < n && s[i] == '-') {
                ++i;
                uint32_t v;
                if (parse_dec(s, n, &i, &v)) {
                    hi = v;
                } else if (!have_lo) {
                    return false;
                }
            } else if (have_lo) {
                hi = lo;
            } else {
                return false;
            }
            if (i >= n || s[i] != close || hi < lo) {
                return false;
            }
            ++i;
            if (lo == hi) {
                if (lo && !emit_skip(c, lo)) {
                    return false;
                }
            } else if (!emit(c, TOK_GAP, lo, hi)) {
                return false;
            }
        } else if (ch == '(') {
            /* (aa|bb|cc): alternatives of equal length, plain hex only */
            ++i;
            uint32_t start = c->data_len, option_len = 0, options = 0, cur = 0;
            for (;;) {
                if (i + 1u < n && hexv(s[i]) >= 0 && hexv(s[i + 1u]) >= 0) {
                    if (c->data_len >= MAX_DATA) {
                        return false;
                    }
                    c->data[c->data_len++] = (uint8_t)((hexv(s[i]) << 4) | hexv(s[i + 1u]));
                    ++cur;
                    i += 2;
                } else if (i < n && (s[i] == '|' || s[i] == ')')) {
                    if (!cur || (options && cur != option_len)) {
                        return false;
                    }
                    option_len = cur;
                    cur = 0;
                    ++options;
                    if (s[i++] == ')') {
                        break;
                    }
                } else {
                    return false; /* nested, negated or wildcard alternatives */
                }
            }
            if (options > 255u || option_len > 0xFFFFu || !emit(c, TOK_ALT, 0, 0)) {
                return false;
            }
            token_t *t = &c->tok[c->count - 1u];
            t->alt_count = (uint8_t)options;
            t->len = (uint16_t)option_len;
            t->data = start;
        } else if (i + 1u < n) {
            char a = s[i], b = s[i + 1u];
            if (a == '?' && b == '?') {
                if (!emit_skip(c, 1)) {
                    return false;
                }
            } else if (a == '?' && hexv(b) >= 0) {
                if (!emit(c, TOK_NIB, (uint32_t)hexv(b), 0x0Fu)) {
                    return false;
                }
            } else if (hexv(a) >= 0 && b == '?') {
                if (!emit(c, TOK_NIB, (uint32_t)hexv(a) << 4, 0xF0u)) {
                    return false;
                }
            } else if (hexv(a) >= 0 && hexv(b) >= 0) {
                if (!emit_byte(c, (uint8_t)((hexv(a) << 4) | hexv(b)))) {
                    return false;
                }
            } else {
                return false; /* '!', 'B', 'L', ... */
            }
            i += 2;
        } else {
            return false;
        }
    }
    if (!c->count) {
        return false;
    }
    /* a pattern may not start or end with a gap */
    uint8_t first = c->tok[0].type, last = c->tok[c->count - 1u].type;
    return first != TOK_GAP && first != TOK_SKIP && last != TOK_GAP && last != TOK_SKIP;
}

bool psre_sigdb_pattern_ok(const char *hexsig) {
    return compile_hex(hexsig, (uint32_t)slen(hexsig), &scratch);
}

static uint32_t byte_score(uint8_t v) {
    return (v == 0x00 || v == 0xFF || v == 0x20 || v == 0x90 || v == 0xCC) ? 0u : 1u;
}

/* Picks the anchor: the longest literal (ties: more "unusual" bytes); key = best two-byte window in it. */
static bool pick_anchor(const compiled_t *c, uint16_t *anchor, uint16_t *key_off) {
    int64_t best = -1;
    for (uint32_t t = 0; t < c->count; ++t) {
        const token_t *k = &c->tok[t];
        if (k->type != TOK_LIT || k->len < 2u) {
            continue;
        }
        int64_t score = (int64_t)k->len * 4;
        uint32_t best_window = 0, best_win_score = 0;
        for (uint32_t w = 0; w + 1u < k->len; ++w) {
            uint32_t ws = byte_score(c->data[k->data + w]) + byte_score(c->data[k->data + w + 1u]);
            if (ws > best_win_score) {
                best_win_score = ws;
                best_window = w;
            }
        }
        score += best_win_score;
        if (score > best) {
            best = score;
            *anchor = (uint16_t)t;
            *key_off = (uint16_t)best_window;
        }
    }
    return best >= 0;
}

/* Name:Target:Offset:HexSignature[:MinFL[:MaxFL]] */
static int parse_ndb_line(const char *line, uint32_t len, counts_t *c, bool write) {
    slice_t f[6];
    uint32_t nf = split(line, len, f, 6);
    if (nf < 4u || !f[0].n) {
        return -1;
    }
    uint64_t target;
    if (!parse_u64(f[1], &target)) {
        return -1;
    }
    if (target != 0u && target != 1u && target != 6u && target != 9u) {
        return 0; /* unsupported target type */
    }
    /* offset */
    uint8_t kind = OFF_ANY;
    int64_t off = 0;
    uint64_t range = 0;
    slice_t o = f[2];
    if (!(o.n == 1 && o.p[0] == '*')) {
        uint32_t i = 0;
        if (o.n > 4u && o.p[0] == 'E' && o.p[1] == 'O' && o.p[2] == 'F' && o.p[3] == '-') {
            kind = OFF_EOF;
            i = 4;
        } else if (o.n > 3u && o.p[0] == 'E' && o.p[1] == 'P' && (o.p[2] == '+' || o.p[2] == '-')) {
            kind = OFF_EP;
            i = 3;
        } else if (o.n && o.p[0] >= '0' && o.p[0] <= '9') {
            kind = OFF_ABS;
        } else {
            return 0; /* Sx+n, SL+n, SE..., VI, ... */
        }
        uint32_t start = i;
        while (i < o.n && o.p[i] >= '0' && o.p[i] <= '9') {
            ++i;
        }
        uint64_t v;
        slice_t num = {o.p + start, i - start};
        if (!parse_u64(num, &v) || v > 0x7FFFFFFFull) {
            return -1;
        }
        off = (int64_t)v;
        if (kind == OFF_EP && o.p[2] == '-') {
            off = -off;
        }
        if (i < o.n) {
            if (o.p[i] != ',') {
                return -1;
            }
            slice_t r = {o.p + i + 1u, o.n - i - 1u};
            if (!parse_u64(r, &range) || range > 0x7FFFFFFFull) {
                return -1;
            }
        }
    }
    if (!compile_hex(f[3].p, f[3].n, &scratch)) {
        /* tell malformed from unsupported roughly: only hex-ish characters means malformed */
        return 0;
    }
    uint16_t anchor = 0, key_off = 0;
    bool anchored = pick_anchor(&scratch, &anchor, &key_off);
    if (kind == OFF_ANY && !anchored) {
        bool room = write ? slow_count < SLOW_MAX : c->slow < SLOW_MAX;
        if (!room) {
            return 0;
        }
    }
    if (!write) {
        ++c->patterns;
        c->tokens += scratch.count;
        c->data += scratch.data_len;
        c->name_bytes += (f[0].n < PSRE_SIGDB_NAME_MAX ? f[0].n : PSRE_SIGDB_NAME_MAX) + 1u;
        if (kind != OFF_ANY) {
            ++c->fixed;
        } else if (!anchored) {
            ++c->slow;
        }
        return 1;
    }
    pattern_t *p = &patterns[pattern_count];
    p->name = add_name(f[0], true);
    p->first_token = tokens_used;
    p->token_count = (uint16_t)scratch.count;
    p->anchor = anchor;
    p->key_off = key_off;
    p->target = (uint8_t)target;
    p->offset_kind = kind;
    p->offset = off;
    p->range = (uint32_t)range;
    p->next = -1;
    for (uint32_t t = 0; t < scratch.count; ++t) {
        token_t k = scratch.tok[t];
        k.data += data_used;
        tokens[tokens_used + t] = k;
    }
    for (uint32_t d = 0; d < scratch.data_len; ++d) {
        data_pool[data_used + d] = scratch.data[d];
    }
    tokens_used += scratch.count;
    data_used += scratch.data_len;
    if (kind != OFF_ANY) {
        fixed[fixed_count++] = pattern_count;
    } else if (!anchored) {
        slow[slow_count++] = pattern_count;
    } else {
        const token_t *a = &tokens[p->first_token + anchor];
        const uint8_t *lit = data_pool + a->data + key_off;
        uint32_t key = (uint32_t)lit[0] | ((uint32_t)lit[1] << 8);
        p->next = heads[key];
        heads[key] = (int32_t)pattern_count;
    }
    ++pattern_count;
    ++stats.patterns;
    return 1;
}

/* ---- sources -------------------------------------------------------------- */

typedef enum {
    SRC_UNKNOWN,
    SRC_HDB,
    SRC_HSB,
    SRC_MDB,
    SRC_MSB,
    SRC_NDB,
    SRC_FP,
    SRC_SFP,
    SRC_IGN
} src_kind_t;

static src_kind_t source_kind(const char *name) {
    if (ends_with(name, ".hdb") || ends_with(name, ".hdu")) {
        return SRC_HDB;
    }
    if (ends_with(name, ".hsb") || ends_with(name, ".hsu")) {
        return SRC_HSB;
    }
    if (ends_with(name, ".mdb") || ends_with(name, ".mdu")) {
        return SRC_MDB;
    }
    if (ends_with(name, ".msb") || ends_with(name, ".msu")) {
        return SRC_MSB;
    }
    if (ends_with(name, ".ndb") || ends_with(name, ".ndu")) {
        return SRC_NDB;
    }
    if (ends_with(name, ".sfp")) {
        return SRC_SFP;
    }
    if (ends_with(name, ".fp")) {
        return SRC_FP;
    }
    if (ends_with(name, ".ign2") || ends_with(name, ".ign")) {
        return SRC_IGN;
    }
    return SRC_UNKNOWN;
}

/* Runs one pass over a source. Returns accepted lines. */
static uint32_t process_source(psre_sigdb_source_t *src, counts_t *c, bool write) {
    src_kind_t kind = source_kind(src->name);
    uint32_t accepted = 0, rejected = 0;
    if (kind == SRC_UNKNOWN) {
        if (write) {
            ++stats.unknown_sources;
        }
        return 0;
    }
    uint64_t pos = 0;
    while (pos < src->size) {
        uint64_t end = pos;
        while (end < src->size && src->data[end] != '\n') {
            ++end;
        }
        uint64_t stop = end;
        while (stop > pos && (src->data[stop - 1u] == '\r' || src->data[stop - 1u] == ' ' ||
                              src->data[stop - 1u] == '\t')) {
            --stop;
        }
        const char *line = src->data + pos;
        uint64_t len64 = stop - pos;
        pos = end + 1u;
        if (!len64 || line[0] == '#' || len64 > 0xFFFFFu) {
            continue;
        }
        uint32_t len = (uint32_t)len64;
        int r;
        switch (kind) {
            case SRC_HDB:
            case SRC_HSB:
                r = parse_hash_line(line, len, false, false, c, write) ? 1 : -1;
                break;
            case SRC_FP:
            case SRC_SFP:
                r = parse_hash_line(line, len, false, true, c, write) ? 1 : -1;
                break;
            case SRC_MDB:
            case SRC_MSB:
                r = parse_hash_line(line, len, true, false, c, write) ? 1 : -1;
                break;
            case SRC_NDB:
                r = parse_ndb_line(line, len, c, write);
                break;
            case SRC_IGN: {
                /* .ign2: "Name"; old .ign: "db:line:Name" (take the last field) */
                uint32_t s = 0;
                for (uint32_t i = 0; i < len; ++i) {
                    if (line[i] == ':') {
                        s = i + 1u;
                    }
                }
                if (s >= len) {
                    r = -1;
                } else if (!write) {
                    ++c->ignore;
                    r = 1;
                } else {
                    ignore[ignore_count++] = fnv(line + s, len - s);
                    ++stats.ignored_names;
                    r = 1;
                }
                break;
            }
            default:
                r = -1;
        }
        if (r > 0) {
            ++accepted;
        } else {
            ++rejected;
            if (write) {
                if (r == 0) {
                    ++stats.unsupported;
                } else {
                    ++stats.malformed;
                }
            }
        }
    }
    if (write) {
        src->lines = accepted;
        src->rejected = rejected;
    }
    return accepted;
}

static void copy_name(char *dst, const char *src) {
    uint32_t i = 0;
    for (; src[i] && i < PSRE_SIGDB_NAME_MAX - 1u; ++i) {
        dst[i] = src[i];
    }
    dst[i] = 0;
}

static void add_builtin(void) {
    static const struct {
        const char *name, *text;
    } b[] = {{"psre-builtin.hdb", builtin_hdb},
             {"psre-builtin.hsb", builtin_hsb},
             {"psre-builtin.ndb", builtin_ndb}};

    for (uint32_t i = 0; i < 3u; ++i) {
        psre_sigdb_source_t *s = &sources[source_count++];
        zero(s, sizeof(*s));
        copy_name(s->name, b[i].name);
        s->data = b[i].text;
        s->size = slen(b[i].text);
        s->builtin = true;
    }
}

static void free_block(void) {
    if (block) {
        psre_m073_free(block, block_size);
    }
    block = 0;
    block_size = 0;
    stats.built = false;
    pattern_count = 0;
    slow_count = fixed_count = ignore_count = 0;
    for (uint32_t k = 0; k < PSRE_HASH_KINDS; ++k) {
        file_tab[k].count = sect_tab[k].count = 0;
        file_tab[k].wildcard = sect_tab[k].wildcard = 0;
    }
}

void psre_sigdb_reset(void) {
    free_block();
    source_count = 0;
    zero(&stats, sizeof(stats));
    add_builtin();
}

bool psre_sigdb_add_source(const char *name, const char *data, uint64_t size, bool module) {
    if (!source_count) {
        add_builtin();
    }
    if (!name || !data || source_count >= PSRE_SIGDB_MAX_SOURCES) {
        return false;
    }
    psre_sigdb_source_t *s = &sources[source_count++];
    zero(s, sizeof(*s));
    copy_name(s->name, name);
    s->data = data;
    s->size = size;
    s->module = module;
    stats.built = false;
    return true;
}

uint32_t psre_sigdb_source_count(void) {
    if (!source_count) {
        add_builtin();
    }
    return source_count;
}

const psre_sigdb_source_t *psre_sigdb_get_source(uint32_t index) {
    return index < source_count ? &sources[index] : 0;
}

/* ---- sorting -------------------------------------------------------------- */

static int compare_entry(const table_t *t, const uint8_t *a, const uint8_t *b) {
    for (uint32_t i = 0; i < t->hash_len + 4u; ++i) {
        /* hash bytes first, then the little-endian size compared from the top byte */
        uint32_t idx = i < t->hash_len ? i : t->hash_len + 3u - (i - t->hash_len);
        if (a[idx] != b[idx]) {
            return a[idx] < b[idx] ? -1 : 1;
        }
    }
    return 0;
}

static void swap_entry(uint8_t *a, uint8_t *b, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) {
        uint8_t t = a[i];
        a[i] = b[i];
        b[i] = t;
    }
}

static void sift(table_t *t, uint64_t root, uint64_t end) {
    for (;;) {
        uint64_t child = root * 2u + 1u;
        if (child >= end) {
            return;
        }
        uint8_t *c = t->base + child * t->stride;
        if (child + 1u < end && compare_entry(t, c, c + t->stride) < 0) {
            ++child;
            c += t->stride;
        }
        uint8_t *r = t->base + root * t->stride;
        if (compare_entry(t, r, c) >= 0) {
            return;
        }
        swap_entry(r, c, t->stride);
        root = child;
    }
}

static void sort_table(table_t *t) {
    if (t->count < 2u) {
        return;
    }
    for (uint64_t i = t->count / 2u; i-- > 0;) {
        sift(t, i, t->count);
    }
    for (uint64_t end = t->count - 1u; end > 0; --end) {
        swap_entry(t->base, t->base + end * t->stride, t->stride);
        sift(t, 0, end);
    }
}

static void sort_u64(uint64_t *a, uint32_t n) {
    /* insertion sort is fine for .ign2 lists (small); heap sort for big ones */
    if (n < 64u) {
        for (uint32_t i = 1; i < n; ++i) {
            uint64_t v = a[i];
            uint32_t j = i;
            while (j && a[j - 1u] > v) {
                a[j] = a[j - 1u];
                --j;
            }
            a[j] = v;
        }
        return;
    }
    for (uint32_t i = n / 2u; i-- > 0;) {
        uint32_t root = i;
        for (;;) {
            uint32_t ch = root * 2u + 1u;
            if (ch >= n) {
                break;
            }
            if (ch + 1u < n && a[ch] < a[ch + 1u]) {
                ++ch;
            }
            if (a[root] >= a[ch]) {
                break;
            }
            uint64_t t = a[root];
            a[root] = a[ch];
            a[ch] = t;
            root = ch;
        }
    }
    for (uint32_t end = n - 1u; end > 0; --end) {
        uint64_t t = a[0];
        a[0] = a[end];
        a[end] = t;
        uint32_t root = 0;
        for (;;) {
            uint32_t ch = root * 2u + 1u;
            if (ch >= end) {
                break;
            }
            if (ch + 1u < end && a[ch] < a[ch + 1u]) {
                ++ch;
            }
            if (a[root] >= a[ch]) {
                break;
            }
            uint64_t tmp = a[root];
            a[root] = a[ch];
            a[ch] = tmp;
            root = ch;
        }
    }
}

/* ---- build ---------------------------------------------------------------- */

static uint64_t align8(uint64_t v) {
    return (v + 7u) & ~7ull;
}

bool psre_sigdb_rebuild(void) {
    if (!source_count) {
        add_builtin();
    }
    free_block();
    uint32_t keep_sources = source_count;
    zero(&stats, sizeof(stats));
    stats.sources = keep_sources;
    counts_t c;
    zero(&c, sizeof(c));
    names_used = 0;
    for (uint32_t i = 0; i < source_count; ++i) {
        process_source(&sources[i], &c, false);
    }
    /* layout */
    uint64_t size = 0;
    uint64_t at_names = size;
    size = align8(size + c.name_bytes + 1u);
    uint64_t at_tab[2][PSRE_HASH_KINDS];
    for (uint32_t k = 0; k < PSRE_HASH_KINDS; ++k) {
        at_tab[0][k] = size;
        size = align8(size + (uint64_t)c.file[k] * (hash_lengths[k] + 8u));
        at_tab[1][k] = size;
        size = align8(size + (uint64_t)c.sect[k] * (hash_lengths[k] + 8u));
    }
    uint64_t at_ffilter = size;
    size += (uint64_t)FILTER_BYTES * PSRE_HASH_KINDS;
    uint64_t at_sfilter = size; /* directly after the file filters (zeroed together) */
    size += FILTER_BYTES;
    uint64_t at_tokens = size;
    size = align8(size + (uint64_t)c.tokens * sizeof(token_t));
    uint64_t at_data = size;
    size = align8(size + c.data + 1u);
    uint64_t at_patterns = size;
    size = align8(size + (uint64_t)c.patterns * sizeof(pattern_t));
    uint64_t at_heads = size;
    size += 65536u * sizeof(int32_t);
    uint64_t at_slow = size;
    size = align8(size + (uint64_t)(c.slow + 1u) * sizeof(uint32_t));
    uint64_t at_fixed = size;
    size = align8(size + (uint64_t)(c.fixed + 1u) * sizeof(uint32_t));
    uint64_t at_ignore = size;
    size = align8(size + (uint64_t)(c.ignore + 1u) * sizeof(uint64_t));

    block = (uint8_t *)psre_m073_alloc(size);
    if (!block) {
        return false;
    }
    block_size = size;
    zero(block + at_ffilter, (uint64_t)FILTER_BYTES * (PSRE_HASH_KINDS + 1u));
    names = (char *)(block + at_names);
    names_used = 0;
    for (uint32_t k = 0; k < PSRE_HASH_KINDS; ++k) {
        table_t *t = &file_tab[k];
        t->base = block + at_tab[0][k];
        t->hash_len = hash_lengths[k];
        t->stride = hash_lengths[k] + 8u;
        t->count = t->wildcard = 0;
        table_t *s = &sect_tab[k];
        s->base = block + at_tab[1][k];
        s->hash_len = hash_lengths[k];
        s->stride = hash_lengths[k] + 8u;
        s->count = s->wildcard = 0;
    }
    for (uint32_t k = 0; k < PSRE_HASH_KINDS; ++k) {
        file_filter[k] = block + at_ffilter + (uint64_t)k * FILTER_BYTES;
    }
    sect_filter = block + at_sfilter;
    tokens = (token_t *)(block + at_tokens);
    tokens_used = 0;
    data_pool = block + at_data;
    data_used = 0;
    patterns = (pattern_t *)(block + at_patterns);
    pattern_count = 0;
    heads = (int32_t *)(block + at_heads);
    for (uint32_t i = 0; i < 65536u; ++i) {
        heads[i] = -1;
    }
    slow = (uint32_t *)(block + at_slow);
    fixed = (uint32_t *)(block + at_fixed);
    ignore = (uint64_t *)(block + at_ignore);
    slow_count = fixed_count = ignore_count = 0;

    for (uint32_t i = 0; i < source_count; ++i) {
        process_source(&sources[i], &c, true);
    }
    for (uint32_t k = 0; k < PSRE_HASH_KINDS; ++k) {
        sort_table(&file_tab[k]);
        sort_table(&sect_tab[k]);
    }
    sort_u64(ignore, ignore_count);
    stats.memory_bytes = size;
    stats.built = true;
    return true;
}

const psre_sigdb_stats_t *psre_sigdb_get_stats(void) {
    return &stats;
}

/* ---- lookups -------------------------------------------------------------- */

bool psre_sigdb_ignored(const char *name) {
    if (!ignore_count || !name) {
        return false;
    }
    uint64_t h = fnv(name, slen(name));
    uint32_t lo = 0, hi = ignore_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (ignore[mid] < h) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return lo < ignore_count && ignore[lo] == h;
}

static uint32_t entry_u32(const table_t *t, const uint8_t *e, uint32_t at) {
    const uint8_t *p = e + t->hash_len + at;
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int compare_hash(const table_t *t, const uint8_t *e, const uint8_t *hash) {
    for (uint32_t i = 0; i < t->hash_len; ++i) {
        if (e[i] != hash[i]) {
            return e[i] < hash[i] ? -1 : 1;
        }
    }
    return 0;
}

/* Returns the name offset of a matching entry, NO_NAME for an allow entry, or -1. Allow entries win. */
static int64_t table_lookup(const table_t *t, const uint8_t *hash, uint64_t size) {
    if (!t->count) {
        return -1;
    }
    uint32_t lo = 0, hi = t->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (compare_hash(t, t->base + (uint64_t)mid * t->stride, hash) < 0) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    int64_t found = -1;
    for (uint32_t i = lo; i < t->count; ++i) {
        const uint8_t *e = t->base + (uint64_t)i * t->stride;
        if (compare_hash(t, e, hash) != 0) {
            break;
        }
        uint32_t s = entry_u32(t, e, 0);
        if (s != ANY_SIZE && (uint64_t)s != size) {
            continue;
        }
        uint32_t name = entry_u32(t, e, 4);
        if (name == NO_NAME) {
            return NO_NAME;
        }
        /* several signatures for the same file: the one loaded first wins (deterministic) */
        if ((found < 0 || name < (uint32_t)found) && !psre_sigdb_ignored(names + name)) {
            found = name;
        }
    }
    return found;
}

void psre_sigdb_hashes_needed(uint64_t size, bool need[PSRE_HASH_KINDS]) {
    for (uint32_t k = 0; k < PSRE_HASH_KINDS; ++k) {
        bool hit = stats.built && size < ANY_SIZE && filter_get(file_filter[k], size);
        need[k] = stats.built && file_tab[k].count && (file_tab[k].wildcard || hit);
    }
}

void psre_sigdb_hashes_needed_exact(uint64_t size, bool need[PSRE_HASH_KINDS]) {
    for (uint32_t k = 0; k < PSRE_HASH_KINDS; ++k) {
        bool hit = stats.built && size < ANY_SIZE && filter_get(file_filter[k], size);
        need[k] = hit && file_tab[k].count > file_tab[k].wildcard;
    }
}

const char *psre_sigdb_lookup(psre_hash_kind_t kind, const uint8_t *hash, uint64_t size, bool *allowed) {
    if (allowed) {
        *allowed = false;
    }
    if (!stats.built || kind >= PSRE_HASH_KINDS || !hash) {
        return 0;
    }
    int64_t r = table_lookup(&file_tab[kind], hash, size);
    if (r == (int64_t)NO_NAME) {
        if (allowed) {
            *allowed = true;
        }
        return 0;
    }
    return r < 0 ? 0 : names + r;
}

bool psre_sigdb_has_section_hashes(void) {
    return stats.built && (sect_tab[0].count || sect_tab[1].count || sect_tab[2].count);
}

void psre_sigdb_section_hashes_needed(uint64_t section_size, bool need[PSRE_HASH_KINDS]) {
    bool hit = stats.built && section_size < ANY_SIZE && filter_get(sect_filter, section_size);
    for (uint32_t k = 0; k < PSRE_HASH_KINDS; ++k) {
        need[k] = stats.built && sect_tab[k].count && (sect_tab[k].wildcard || hit);
    }
}

const char *psre_sigdb_lookup_section(psre_hash_kind_t kind, const uint8_t *hash, uint64_t section_size) {
    if (!stats.built || kind >= PSRE_HASH_KINDS || !hash) {
        return 0;
    }
    int64_t r = table_lookup(&sect_tab[kind], hash, section_size);
    return (r < 0 || r == (int64_t)NO_NAME) ? 0 : names + r;
}

/* ---- pattern matching ----------------------------------------------------- */

typedef struct {
    const uint8_t *buf;
    uint64_t size;
    uint64_t ep; /* entry point file offset, or UINT64_MAX */
    const pattern_t *p;
    const token_t *t;
    uint32_t budget;
} match_t;

static bool token_at(const match_t *m, const token_t *k, uint64_t pos) {
    switch (k->type) {
        case TOK_LIT: {
            const uint8_t *lit = data_pool + k->data;
            for (uint32_t i = 0; i < k->len; ++i) {
                if (m->buf[pos + i] != lit[i]) {
                    return false;
                }
            }
            return true;
        }
        case TOK_NIB:
            return (m->buf[pos] & k->b) == k->a;
        case TOK_ALT: {
            const uint8_t *opt = data_pool + k->data;
            for (uint32_t o = 0; o < k->alt_count; ++o, opt += k->len) {
                uint32_t i = 0;
                while (i < k->len && m->buf[pos + i] == opt[i]) {
                    ++i;
                }
                if (i == k->len) {
                    return true;
                }
            }
            return false;
        }
        default:
            return true;
    }
}

static uint32_t token_len(const token_t *k) {
    switch (k->type) {
        case TOK_LIT:
        case TOK_ALT:
            return k->len;
        case TOK_NIB:
            return 1;
        case TOK_SKIP:
            return k->a;
        default:
            return 0;
    }
}

/* Matches tokens [i, n) starting at pos. */
static bool fwd(match_t *m, uint32_t i, uint32_t n, uint64_t pos) {
    while (i < n) {
        const token_t *k = &m->t[i];
        if (k->type == TOK_GAP) {
            uint64_t room = m->size - pos;
            uint64_t hi = k->b == 0xFFFFFFFFu ? room : (k->b < room ? k->b : room);
            const token_t *next = i + 1u < n ? &m->t[i + 1u] : 0;
            uint8_t first = (next && next->type == TOK_LIT) ? data_pool[next->data] : 0;
            for (uint64_t g = k->a; g <= hi; ++g) {
                if (!m->budget || !--m->budget) {
                    return false;
                }
                if (next && next->type == TOK_LIT && (pos + g >= m->size || m->buf[pos + g] != first)) {
                    continue;
                }
                if (fwd(m, i + 1u, n, pos + g)) {
                    return true;
                }
            }
            return false;
        }
        uint32_t len = token_len(k);
        if (pos + len > m->size || !token_at(m, k, pos)) {
            return false;
        }
        pos += len;
        ++i;
    }
    return true;
}

static bool offset_ok(const match_t *m, uint64_t start) {
    const pattern_t *p = m->p;
    int64_t lo;
    switch (p->offset_kind) {
        case OFF_ANY:
            return true;
        case OFF_ABS:
            lo = p->offset;
            break;
        case OFF_EOF:
            if ((uint64_t)p->offset > m->size) {
                return false;
            }
            lo = (int64_t)(m->size - (uint64_t)p->offset);
            break;
        case OFF_EP:
            if (m->ep == UINT64_MAX) {
                return false;
            }
            lo = (int64_t)m->ep + p->offset;
            break;
        default:
            return false;
    }
    return (int64_t)start >= lo && (int64_t)start <= lo + (int64_t)p->range;
}

/* Matches tokens [0, i) backwards so that token i-1 ends at end; checks the offset at the start. */
static bool bwd(match_t *m, uint32_t i, uint64_t end) {
    while (i > 0) {
        const token_t *k = &m->t[i - 1u];
        if (k->type == TOK_GAP) {
            uint64_t hi = k->b == 0xFFFFFFFFu ? end : (k->b < end ? k->b : end);
            for (uint64_t g = k->a; g <= hi; ++g) {
                if (!m->budget || !--m->budget) {
                    return false;
                }
                if (bwd(m, i - 1u, end - g)) {
                    return true;
                }
            }
            return false;
        }
        uint32_t len = token_len(k);
        if (end < len || !token_at(m, k, end - len)) {
            return false;
        }
        end -= len;
        --i;
    }
    return offset_ok(m, end);
}

static bool target_ok(const pattern_t *p, const uint8_t *buf, uint64_t size, const psre_pe_info_t *pe) {
    switch (p->target) {
        case 0:
            return true;
        case 1:
            return pe && pe->is_pe;
        case 6:
            return psre_is_elf(buf, size);
        case 9:
            return psre_is_macho(buf, size);
        default:
            return false;
    }
}

static const char *report(const pattern_t *p) {
    const char *n = names + p->name;
    return psre_sigdb_ignored(n) ? 0 : n;
}

bool psre_sigdb_has_patterns(void) {
    return stats.built && pattern_count;
}

const char *psre_sigdb_match(const uint8_t *buf, uint64_t size, const psre_pe_info_t *pe) {
    if (!stats.built || !pattern_count || !buf || !size) {
        return 0;
    }
    match_t m = {buf, size, (pe && pe->is_pe && pe->entry_in_section) ? pe->entry_offset : UINT64_MAX,
                 0,   0,    0};
    /* patterns with a fixed offset: try the allowed start positions */
    for (uint32_t f = 0; f < fixed_count; ++f) {
        const pattern_t *p = &patterns[fixed[f]];
        if (!target_ok(p, buf, size, pe)) {
            continue;
        }
        m.p = p;
        m.t = tokens + p->first_token;
        int64_t lo;
        if (p->offset_kind == OFF_ABS) {
            lo = p->offset;
        } else if (p->offset_kind == OFF_EOF) {
            if ((uint64_t)p->offset > size) {
                continue;
            }
            lo = (int64_t)(size - (uint64_t)p->offset);
        } else {
            if (m.ep == UINT64_MAX) {
                continue;
            }
            lo = (int64_t)m.ep + p->offset;
        }
        uint64_t count = (uint64_t)p->range + 1u;
        if (count > MAX_POSITIONS) {
            count = MAX_POSITIONS;
        }
        for (uint64_t k = 0; k < count; ++k) {
            int64_t start = lo + (int64_t)k;
            if (start < 0 || (uint64_t)start >= size) {
                continue;
            }
            m.budget = MATCH_BUDGET;
            if (fwd(&m, 0, p->token_count, (uint64_t)start)) {
                const char *n = report(p);
                if (n) {
                    return n;
                }
                break;
            }
        }
    }
    /* anchored patterns: one table lookup per position */
    for (uint64_t pos = 0; pos + 1u < size; ++pos) {
        uint32_t key = (uint32_t)buf[pos] | ((uint32_t)buf[pos + 1u] << 8);
        for (int32_t h = heads[key]; h >= 0; h = patterns[h].next) {
            const pattern_t *p = &patterns[h];
            const token_t *a = &tokens[p->first_token + p->anchor];
            if (pos < p->key_off) {
                continue;
            }
            uint64_t start = pos - p->key_off;
            if (start + a->len > size) {
                continue;
            }
            m.p = p;
            m.t = tokens + p->first_token;
            if (!token_at(&m, a, start) || !target_ok(p, buf, size, pe)) {
                continue;
            }
            m.budget = MATCH_BUDGET;
            if (bwd(&m, p->anchor, start) && fwd(&m, p->anchor + 1u, p->token_count, start + a->len)) {
                const char *n = report(p);
                if (n) {
                    return n;
                }
            }
        }
    }
    /* patterns without a usable literal */
    for (uint32_t s = 0; s < slow_count; ++s) {
        const pattern_t *p = &patterns[slow[s]];
        if (!target_ok(p, buf, size, pe)) {
            continue;
        }
        m.p = p;
        m.t = tokens + p->first_token;
        for (uint64_t pos = 0; pos < size; ++pos) {
            m.budget = MATCH_BUDGET;
            if (fwd(&m, 0, p->token_count, pos)) {
                const char *n = report(p);
                if (n) {
                    return n;
                }
                break;
            }
        }
    }
    return 0;
}
