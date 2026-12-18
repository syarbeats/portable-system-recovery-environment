/*
 * M073 - Offline malware scanner engine (see psre/m073/scan.h).
 *
 * Work is split into small steps: one directory listing, or one chunk (256 KiB) of one file. A scan walks a
 * list of "roots" per drive (the whole drive, a folder, or the quick-scan locations) depth first, with an
 * explicit stack of pending folders, so neither deep trees nor long paths need recursion.
 *
 * Every file gets: name/location heuristics; whole-file hashes when a hash signature of that size exists;
 * and, if it is not larger than the content limit (16 MiB by default), PE parsing, section hashes, byte
 * patterns and content heuristics. Registry autostart entries are checked once per Windows drive.
 */
#include <psre/m073/scan.h>
#include <psre/m073/hash.h>
#include <psre/m073/pe.h>
#include <psre/m073/reg.h>
#include <psre/m073/sigdb.h>
#include <psre/m006/fs.h>
#include <psre/m003/pit.h>
#include <psre/serial.h>

#define MAX_ENTRIES   16384u
#define STACK_BYTES   (4u * 1024u * 1024u)
#define VISITED_SLOTS 65536u
#define CHUNK         (256u * 1024u)
#define HEAD_BYTES    (64u * 1024u)
#define MAX_ROOTS     96u
#define MAX_DEPTH     64u
#define MIN_CONTENT   (1u * 1024u * 1024u)
#define MAX_CONTENT   (256u * 1024u * 1024u)
#define ATTR_REPARSE  0x400u
#define MAX_DRIVES    16u

/* Scheduling hook (kernel: M050 task; host tests: stub). */
void psre_scan_schedule(void);

/* ---- state ---------------------------------------------------------------- */

typedef struct {
    char path[PSRE_SCAN_PATH_MAX]; /* relative to the drive root, starting with '\' */
    uint16_t max_depth;
} root_t;

typedef struct {
    uint64_t ref;
    uint16_t depth, max_depth;
    uint32_t record; /* bytes of this record (header + path), stored again after the path */
    uint32_t path_len;
} frame_t;

typedef enum {
    PH_IDLE,
    PH_LOAD,
    PH_NEXT_DRIVE,
    PH_REGISTRY,
    PH_WALK,
    PH_FINISH
} phase_t;

static psre_scan_status_t st;
static phase_t phase;

static psre_scan_finding_t *findings; /* PSRE_SCAN_MAX_FINDINGS */
static uint8_t *content;              /* max_content (+ HEAD_BYTES + CHUNK for streaming) */
static uint64_t content_cap;
static psre_fs_node_t *entries;
static uint32_t entry_count, entry_index;
static uint8_t *stack;
static uint32_t stack_used;
static uint64_t *visited;

static root_t roots[MAX_ROOTS];
static uint32_t root_count, root_index;
static char dir_path[PSRE_SCAN_PATH_MAX]; /* folder whose entries are being processed (relative) */
static uint16_t dir_depth, dir_max_depth;

/* drives */
static uint32_t drives[MAX_DRIVES], drive_count, drive_index;
static int32_t restore_index; /* volume to mount again at the end, -1 = none */
static uint32_t generation;
static char folder_arg[PSRE_SCAN_PATH_MAX];

/* the file being read */
typedef struct {
    bool active;
    psre_fs_node_t node;
    char path[PSRE_SCAN_PATH_MAX]; /* display path */
    psre_fs_file_t f;
    bool want_content;
    uint64_t stored; /* bytes of the file in content[] */
    bool need[PSRE_HASH_KINDS];
    bool sha256_on;
    psre_md5_t md5;
    psre_sha1_t sha1;
    psre_sha256_t sha256;
    bool name_hit_valid;
    psre_heur_hit_t name_hit;
} job_t;

static job_t job;

/* ---- small helpers -------------------------------------------------------- */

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

static void sappend(char *d, uint32_t cap, const char *s) {
    uint32_t n = slen(d);
    for (uint32_t i = 0; s && s[i] && n + 1u < cap; ++i) {
        d[n++] = s[i];
    }
    d[n] = 0;
}

static void sappend_u64(char *d, uint32_t cap, uint64_t v) {
    char b[21];
    uint32_t n = 0;
    do {
        b[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v && n < sizeof(b));
    char r[22];
    uint32_t k = 0;
    while (n) {
        r[k++] = b[--n];
    }
    r[k] = 0;
    sappend(d, cap, r);
}

static char lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static bool iequal(const char *a, const char *b) {
    while (*a && *b) {
        if (lower(*a++) != lower(*b++)) {
            return false;
        }
    }
    return *a == *b;
}

static void zero(void *p, uint64_t n) {
    uint8_t *b = (uint8_t *)p;
    for (uint64_t i = 0; i < n; ++i) {
        b[i] = 0;
    }
}

static void bcopy8(void *d, const void *s, uint64_t n) {
    uint8_t *o = (uint8_t *)d;
    const uint8_t *i = (const uint8_t *)s;
    for (uint64_t k = 0; k < n; ++k) {
        o[k] = i[k];
    }
}

static void write_u64(uint64_t v) {
    char b[24] = {0};
    sappend_u64(b, sizeof(b), v);
    serial_write(b);
}

/* "C:" + relative path ("\Users\bob") */
static void display_path(const char *rel, char *out, uint32_t cap) {
    char drive[4] = {st.drive ? st.drive : '?', ':', 0, 0};
    scopy(out, cap, drive);
    sappend(out, cap, rel[0] ? rel : "\\");
}

static void join(char *out, uint32_t cap, const char *dir, const char *name) {
    scopy(out, cap, dir);
    uint32_t n = slen(out);
    if (!n || out[n - 1u] != '\\') {
        sappend(out, cap, "\\");
    }
    sappend(out, cap, name);
}

/* ---- findings ------------------------------------------------------------- */

static void add_finding(psre_severity_t sev, psre_find_kind_t kind, const char *name, const char *path,
                        const char *detail, uint64_t size, const uint8_t *sha256) {
    ++st.findings;
    if (sev < 5) {
        ++st.by_severity[sev];
    }
    serial_write("[SCAN] ");
    serial_write(psre_severity_name(sev));
    serial_write("  ");
    serial_write(name);
    serial_write("  ");
    serial_write(path);
    if (detail && detail[0]) {
        serial_write("  (");
        serial_write(detail);
        serial_write(")");
    }
    serial_write("\n");
    uint32_t stored = st.findings - st.dropped - 1u;
    if (!findings || stored >= PSRE_SCAN_MAX_FINDINGS) {
        ++st.dropped;
        return;
    }
    psre_scan_finding_t *f = &findings[stored];
    f->severity = sev;
    f->kind = kind;
    scopy(f->name, sizeof(f->name), name);
    scopy(f->path, sizeof(f->path), path);
    scopy(f->detail, sizeof(f->detail), detail ? detail : "");
    f->size = size;
    f->has_sha256 = sha256 != 0;
    for (uint32_t i = 0; i < 32u; ++i) {
        f->sha256[i] = sha256 ? sha256[i] : 0;
    }
}

uint32_t psre_scan_finding_count(void) {
    return st.findings - st.dropped;
}

const psre_scan_finding_t *psre_scan_get_finding(uint32_t index) {
    return (findings && index < psre_scan_finding_count()) ? &findings[index] : 0;
}

/* ---- memory --------------------------------------------------------------- */

static bool ensure_memory(void) {
    if (!findings) {
        findings =
            (psre_scan_finding_t *)psre_m073_alloc(sizeof(psre_scan_finding_t) * PSRE_SCAN_MAX_FINDINGS);
        entries = (psre_fs_node_t *)psre_m073_alloc(sizeof(psre_fs_node_t) * MAX_ENTRIES);
        stack = (uint8_t *)psre_m073_alloc(STACK_BYTES);
        visited = (uint64_t *)psre_m073_alloc(sizeof(uint64_t) * VISITED_SLOTS);
    }
    uint64_t want = st.max_content + HEAD_BYTES + CHUNK;
    if (content && content_cap != want) {
        psre_m073_free(content, content_cap);
        content = 0;
    }
    if (!content) {
        content = (uint8_t *)psre_m073_alloc(want);
        content_cap = content ? want : 0;
    }
    return findings && entries && stack && visited && content;
}

void psre_scan_set_max_content(uint64_t bytes) {
    if (bytes < MIN_CONTENT) {
        bytes = MIN_CONTENT;
    }
    if (bytes > MAX_CONTENT) {
        bytes = MAX_CONTENT;
    }
    if (!psre_scan_busy()) {
        st.max_content = bytes;
    }
}

/* ---- folder stack and visited set ----------------------------------------- */

static bool visit(uint64_t ref) {
    uint64_t key = ref + 1u;
    uint32_t slot = (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 48);
    for (uint32_t probe = 0; probe < VISITED_SLOTS; ++probe) {
        uint32_t i = (slot + probe) & (VISITED_SLOTS - 1u);
        if (visited[i] == key) {
            return false; /* seen before */
        }
        if (!visited[i]) {
            if (probe < 64u) {
                visited[i] = key;
            }
            return true;
        }
    }
    return true;
}

static bool push_dir(uint64_t ref, uint16_t depth, uint16_t max_depth, const char *path) {
    uint32_t plen = slen(path);
    uint32_t record = (uint32_t)((sizeof(frame_t) + plen + 1u + 4u + 7u) & ~7u);
    if (stack_used + record > STACK_BYTES) {
        ++st.errors;
        return false;
    }
    frame_t fr = {ref, depth, max_depth, record, plen};
    uint8_t *at = stack + stack_used;
    bcopy8(at, &fr, sizeof(fr));
    bcopy8(at + sizeof(fr), path, plen + 1u);
    bcopy8(at + record - 4u, &record, 4);
    stack_used += record;
    return true;
}

static bool pop_dir(frame_t *fr, char *path) {
    if (!stack_used) {
        return false;
    }
    uint32_t record;
    bcopy8(&record, stack + stack_used - 4u, 4);
    uint8_t *at = stack + stack_used - record;
    bcopy8(fr, at, sizeof(*fr));
    bcopy8(path, at + sizeof(*fr), fr->path_len + 1u);
    stack_used -= record;
    return true;
}

/* ---- path resolution ------------------------------------------------------ */

typedef struct {
    const char *want;
    psre_fs_node_t found;
    bool ok;
} lookup_t;

static bool lookup_cb(void *ctx, const psre_fs_node_t *n) {
    lookup_t *l = (lookup_t *)ctx;
    if (iequal(n->name, l->want)) {
        l->found = *n;
        l->ok = true;
        return false;
    }
    return true;
}

/* Resolves "\a\b\c" (or "/a/b") on the mounted drive. */
static bool resolve(const char *rel, psre_fs_node_t *out) {
    psre_fs_node_t cur;
    zero(&cur, sizeof(cur));
    cur.ref = psre_fs_root_ref();
    cur.directory = true;
    const char *p = rel;
    while (*p) {
        while (*p == '\\' || *p == '/') {
            ++p;
        }
        if (!*p) {
            break;
        }
        char part[PSRE_FS_NAME_MAX];
        uint32_t n = 0;
        while (*p && *p != '\\' && *p != '/' && n + 1u < sizeof(part)) {
            part[n++] = *p++;
        }
        part[n] = 0;
        if (!cur.directory) {
            return false;
        }
        lookup_t l = {part, {{0}, 0, 0, 0, false, false}, false};
        if (!psre_fs_list_ref(cur.ref, lookup_cb, &l) || !l.ok) {
            return false;
        }
        cur = l.found;
    }
    *out = cur;
    return true;
}

/* ---- registry autostart checks -------------------------------------------- */

#define CACHE_PAGES 32u
#define PAGE        4096u

typedef struct {
    psre_fs_file_t f;
    uint64_t tags[CACHE_PAGES]; /* page index + 1 */
    uint8_t pages[CACHE_PAGES][PAGE];
} hive_reader_t;

static hive_reader_t hive_io;

static bool hive_read(void *ctx, uint64_t offset, void *buffer, uint32_t length) {
    hive_reader_t *r = (hive_reader_t *)ctx;
    uint8_t *out = (uint8_t *)buffer;
    while (length) {
        uint64_t page = offset / PAGE;
        uint32_t slot = (uint32_t)(page % CACHE_PAGES);
        if (r->tags[slot] != page + 1u) {
            uint32_t got = 0;
            if (!psre_fs_seek(&r->f, page * PAGE) || !psre_fs_read(&r->f, r->pages[slot], PAGE, &got) ||
                !got) {
                return false;
            }
            for (uint32_t i = got; i < PAGE; ++i) {
                r->pages[slot][i] = 0;
            }
            r->tags[slot] = page + 1u;
        }
        uint32_t in = (uint32_t)(offset % PAGE);
        uint32_t take = PAGE - in < length ? PAGE - in : length;
        bcopy8(out, r->pages[slot] + in, take);
        out += take;
        offset += take;
        length -= take;
    }
    return true;
}

static bool open_hive(const char *rel, psre_reg_hive_t *h) {
    psre_fs_node_t n;
    if (!resolve(rel, &n) || n.directory || !psre_fs_open_ref(n.ref, n.size, &hive_io.f)) {
        return false;
    }
    for (uint32_t i = 0; i < CACHE_PAGES; ++i) {
        hive_io.tags[i] = 0;
    }
    return psre_reg_open(h, hive_read, &hive_io, n.size);
}

typedef struct {
    const char *where; /* "HKLM\Software\...\Run" */
} run_ctx_t;

static bool run_value_cb(void *ctx, const char *name, uint32_t type, const char *text) {
    run_ctx_t *r = (run_ctx_t *)ctx;
    (void)type;
    if (!text[0]) {
        return true;
    }
    char reason[PSRE_HEUR_DETAIL_MAX], path[PSRE_SCAN_PATH_MAX], detail[PSRE_HEUR_DETAIL_MAX];
    psre_severity_t sev = psre_heur_check_command(text, reason);
    join(path, sizeof(path), r->where, name[0] ? name : "(Default)");
    detail[0] = 0;
    if (sev > PSRE_SEV_INFO) {
        scopy(detail, sizeof(detail), reason);
        sappend(detail, sizeof(detail), ": ");
    }
    sappend(detail, sizeof(detail), text);
    add_finding(sev, PSRE_FIND_AUTOSTART,
                sev > PSRE_SEV_INFO ? "PSRE.Autostart.SuspiciousRun" : "PSRE.Autostart.Run", path, detail, 0,
                0);
    return true;
}

static void check_run_keys(const psre_reg_hive_t *h, const char *prefix, const char *hive_name,
                           const char *const *keys) {
    for (uint32_t i = 0; keys[i]; ++i) {
        uint32_t key;
        char full[256], where[PSRE_SCAN_PATH_MAX];
        scopy(full, sizeof(full), prefix);
        sappend(full, sizeof(full), keys[i]);
        if (!psre_reg_find_key(h, full, &key)) {
            continue;
        }
        scopy(where, sizeof(where), hive_name);
        sappend(where, sizeof(where), "\\");
        sappend(where, sizeof(where), full);
        run_ctx_t r = {where};
        (void)psre_reg_values(h, key, run_value_cb, &r);
    }
}

static void trim_lower(const char *s, char *out, uint32_t cap) {
    while (*s == ' ' || *s == '"') {
        ++s;
    }
    uint32_t n = 0;
    for (; s[n] && n + 1u < cap; ++n) {
        out[n] = lower(s[n]);
    }
    while (n && (out[n - 1u] == ' ' || out[n - 1u] == '"')) {
        --n;
    }
    out[n] = 0;
}

static void check_winlogon(const psre_reg_hive_t *h, const char *path, const char *where, bool user) {
    uint32_t key;
    if (!psre_reg_find_key(h, path, &key)) {
        return;
    }
    char value[PSRE_REG_TEXT_MAX], low[PSRE_REG_TEXT_MAX], loc[PSRE_SCAN_PATH_MAX],
        detail[PSRE_HEUR_DETAIL_MAX];
    if (psre_reg_get_string(h, key, "Shell", value, sizeof(value))) {
        trim_lower(value, low, sizeof(low));
        if (user || !(iequal(low, "explorer.exe") || iequal(low, "c:\\windows\\explorer.exe"))) {
            join(loc, sizeof(loc), where, "Shell");
            scopy(detail, sizeof(detail), "Windows shell replaced or extended: ");
            sappend(detail, sizeof(detail), value);
            add_finding(PSRE_SEV_HIGH, PSRE_FIND_AUTOSTART, "PSRE.Autostart.WinlogonShell", loc, detail, 0,
                        0);
        }
    }
    if (!user && psre_reg_get_string(h, key, "Userinit", value, sizeof(value))) {
        trim_lower(value, low, sizeof(low));
        uint32_t n = slen(low);
        if (n && low[n - 1u] == ',') {
            low[n - 1u] = 0;
        }
        if (!(iequal(low, "c:\\windows\\system32\\userinit.exe") || iequal(low, "userinit.exe") ||
              iequal(low, "%systemroot%\\system32\\userinit.exe"))) {
            join(loc, sizeof(loc), where, "Userinit");
            scopy(detail, sizeof(detail), "Extra program started at sign-in: ");
            sappend(detail, sizeof(detail), value);
            add_finding(PSRE_SEV_HIGH, PSRE_FIND_AUTOSTART, "PSRE.Autostart.WinlogonUserinit", loc, detail, 0,
                        0);
        }
    }
}

typedef struct {
    const psre_reg_hive_t *h;
    const char *where;
} ifeo_ctx_t;

static bool ifeo_cb(void *ctx, const char *name, uint32_t key) {
    ifeo_ctx_t *c = (ifeo_ctx_t *)ctx;
    char value[PSRE_REG_TEXT_MAX];
    if (!psre_reg_get_string(c->h, key, "Debugger", value, sizeof(value)) || !value[0]) {
        return true;
    }
    static const char *const backdoor[] = {"sethc.exe",    "utilman.exe",       "osk.exe",      "magnify.exe",
                                           "narrator.exe", "displayswitch.exe", "atbroker.exe", 0};
    bool bad = false;
    for (uint32_t i = 0; backdoor[i]; ++i) {
        if (iequal(name, backdoor[i])) {
            bad = true;
        }
    }
    char loc[PSRE_SCAN_PATH_MAX], detail[PSRE_HEUR_DETAIL_MAX];
    join(loc, sizeof(loc), c->where, name);
    sappend(loc, sizeof(loc), "\\Debugger");
    scopy(detail, sizeof(detail),
          bad ? "Accessibility tool hijacked (sign-in screen backdoor): " : "Program start redirected to: ");
    sappend(detail, sizeof(detail), value);
    add_finding(bad ? PSRE_SEV_HIGH : PSRE_SEV_MEDIUM, PSRE_FIND_AUTOSTART,
                bad ? "PSRE.Autostart.IFEOBackdoor" : "PSRE.Autostart.IFEODebugger", loc, detail, 0, 0);
    return true;
}

typedef struct {
    char names[32][PSRE_FS_NAME_MAX];
    uint32_t count;
} users_t;

static bool users_cb(void *ctx, const psre_fs_node_t *n) {
    users_t *u = (users_t *)ctx;
    if (n->directory && !(n->attributes & ATTR_REPARSE) && u->count < 32u) {
        scopy(u->names[u->count++], PSRE_FS_NAME_MAX, n->name);
    }
    return true;
}

static users_t users;

static void list_users(void) {
    users.count = 0;
    psre_fs_node_t n;
    if (resolve("\\Users", &n) && n.directory) {
        (void)psre_fs_list_ref(n.ref, users_cb, &users);
    }
}

static void check_registry(void) {
    static const char *const machine_keys[] = {"Microsoft\\Windows\\CurrentVersion\\Run",
                                               "Microsoft\\Windows\\CurrentVersion\\RunOnce",
                                               "Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer\\Run",
                                               "WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Run",
                                               "WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\RunOnce",
                                               0};
    static const char *const user_keys[] = {
        "Software\\Microsoft\\Windows\\CurrentVersion\\Run",
        "Software\\Microsoft\\Windows\\CurrentVersion\\RunOnce",
        "Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer\\Run", 0};
    psre_reg_hive_t h;
    scopy(st.current, sizeof(st.current), "Registry: HKLM\\SOFTWARE");
    if (open_hive("\\Windows\\System32\\config\\SOFTWARE", &h)) {
        check_run_keys(&h, "", "HKLM\\SOFTWARE", machine_keys);
        check_winlogon(&h, "Microsoft\\Windows NT\\CurrentVersion\\Winlogon",
                       "HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon", false);
        uint32_t ifeo;
        if (psre_reg_find_key(&h, "Microsoft\\Windows NT\\CurrentVersion\\Image File Execution Options",
                              &ifeo)) {
            ifeo_ctx_t c = {
                &h, "HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Image File Execution Options"};
            (void)psre_reg_subkeys(&h, ifeo, ifeo_cb, &c);
        }
    }
    list_users();
    for (uint32_t i = 0; i < users.count; ++i) {
        char rel[PSRE_SCAN_PATH_MAX], where[PSRE_SCAN_PATH_MAX];
        scopy(rel, sizeof(rel), "\\Users\\");
        sappend(rel, sizeof(rel), users.names[i]);
        sappend(rel, sizeof(rel), "\\NTUSER.DAT");
        if (!open_hive(rel, &h)) {
            continue;
        }
        scopy(st.current, sizeof(st.current), "Registry: ");
        sappend(st.current, sizeof(st.current), rel);
        scopy(where, sizeof(where), "HKU\\");
        sappend(where, sizeof(where), users.names[i]);
        check_run_keys(&h, "", where, user_keys);
        sappend(where, sizeof(where), "\\Software\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon");
        check_winlogon(&h, "Software\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon", where, true);
    }
}

/* ---- roots ---------------------------------------------------------------- */

static void add_root(const char *rel, uint16_t max_depth) {
    if (root_count < MAX_ROOTS) {
        scopy(roots[root_count].path, sizeof(roots[root_count].path), rel);
        roots[root_count].max_depth = max_depth;
        ++root_count;
    }
}

static bool is_windows_drive(void) {
    psre_fs_node_t n;
    return (resolve("\\Windows\\System32", &n) && n.directory) || (resolve("\\Users", &n) && n.directory);
}

static void build_roots(void) {
    root_count = root_index = 0;
    if (st.mode == PSRE_SCAN_FOLDER) {
        add_root(folder_arg, MAX_DEPTH);
        return;
    }
    if (st.mode == PSRE_SCAN_FULL || !is_windows_drive()) {
        add_root("\\", MAX_DEPTH);
        return;
    }
    /* Quick scan: the places malware starts from or hides in. Deep roots first: a folder reached by a
       shallow root later is skipped as already visited. */
    add_root("\\ProgramData\\Microsoft\\Windows\\Start Menu\\Programs\\Startup", MAX_DEPTH);
    add_root("\\Windows\\System32\\Tasks", MAX_DEPTH);
    add_root("\\Windows\\Temp", MAX_DEPTH);
    add_root("\\Windows\\System32\\drivers\\etc", 0);
    list_users();
    for (uint32_t i = 0; i < users.count; ++i) {
        if (iequal(users.names[i], "Public")) {
            continue; /* its own root below, scanned deeper */
        }

        static const struct {
            const char *sub;
            uint16_t depth;
        } user_roots[] = {
            {"\\AppData\\Roaming\\Microsoft\\Windows\\Start Menu\\Programs\\Startup", MAX_DEPTH},
            {"\\AppData\\Local\\Temp", 6},
            {"\\Downloads", 4},
            {"\\Desktop", 3},
            {"\\AppData\\Roaming", 2},
            {"\\AppData\\Local", 1},
            {"", 0}};

        for (uint32_t r = 0; r < sizeof(user_roots) / sizeof(user_roots[0]); ++r) {
            char rel[PSRE_SCAN_PATH_MAX];
            scopy(rel, sizeof(rel), "\\Users\\");
            sappend(rel, sizeof(rel), users.names[i]);
            sappend(rel, sizeof(rel), user_roots[r].sub);
            add_root(rel, user_roots[r].depth);
        }
    }
    add_root("\\Users\\Public", 4);
    add_root("\\ProgramData", 1);
    add_root("\\$Recycle.Bin", 4);
    add_root("\\", 0); /* files in the drive root (autorun.inf, loose programs) */
}

/* ---- walking -------------------------------------------------------------- */

typedef struct {
    uint16_t depth, max_depth;
    const char *path;
    uint32_t files;
} list_ctx_t;

static bool list_cb(void *ctx, const psre_fs_node_t *n) {
    list_ctx_t *l = (list_ctx_t *)ctx;
    if (n->directory) {
        if ((n->attributes & ATTR_REPARSE) || l->depth >= l->max_depth ||
            iequal(n->name, "System Volume Information")) {
            return true;
        }
        char child[PSRE_SCAN_PATH_MAX];
        join(child, sizeof(child), l->path, n->name);
        if (slen(child) + 1u >= sizeof(child)) {
            ++st.errors; /* path too long to display */
            return true;
        }
        (void)push_dir(n->ref, (uint16_t)(l->depth + 1u), l->max_depth, child);
        return true;
    }
    if (entry_count < MAX_ENTRIES) {
        entries[entry_count++] = *n;
    } else {
        ++st.errors;
    }
    return true;
}

static void open_dir(const frame_t *fr, const char *path) {
    entry_count = entry_index = 0;
    if (!visit(fr->ref)) {
        return;
    }
    ++st.folders;
    scopy(dir_path, sizeof(dir_path), path);
    dir_depth = fr->depth;
    dir_max_depth = fr->max_depth;
    display_path(path, st.current, sizeof(st.current));
    list_ctx_t l = {fr->depth, fr->max_depth, path, 0};
    if (!psre_fs_list_ref(fr->ref, list_cb, &l)) {
        ++st.errors;
    }
}

/* ---- files ---------------------------------------------------------------- */

static void start_file(const psre_fs_node_t *n) {
    zero(&job, sizeof(job));
    job.node = *n;
    char rel[PSRE_SCAN_PATH_MAX];
    join(rel, sizeof(rel), dir_path, n->name);
    display_path(rel, job.path, sizeof(job.path));
    scopy(st.current, sizeof(st.current), job.path);
    ++st.files;
    job.name_hit_valid = psre_heur_check_name(job.path, n->size, &job.name_hit);
    if (n->size && n->size <= st.max_content) {
        job.want_content = true;
        psre_sigdb_hashes_needed(n->size, job.need);
    } else {
        if (n->size) {
            ++st.skipped_large;
        }
        psre_sigdb_hashes_needed_exact(n->size, job.need);
    }
    bool any_hash = job.need[0] || job.need[1] || job.need[2];
    if (!n->size || (!job.want_content && !any_hash)) {
        job.active = false;
        if (job.name_hit_valid) {
            add_finding(job.name_hit.severity, PSRE_FIND_HEURISTIC, job.name_hit.name, job.path,
                        job.name_hit.detail, n->size, 0);
        }
        return;
    }
    if (!psre_fs_open_ref(n->ref, n->size, &job.f)) {
        ++st.unreadable;
        if (job.name_hit_valid) {
            add_finding(job.name_hit.severity, PSRE_FIND_HEURISTIC, job.name_hit.name, job.path,
                        job.name_hit.detail, n->size, 0);
        }
        return;
    }
    if (job.need[PSRE_HASH_MD5]) {
        psre_md5_init(&job.md5);
    }
    if (job.need[PSRE_HASH_SHA1]) {
        psre_sha1_init(&job.sha1);
    }
    /* SHA-256 is also kept for the report whenever the whole file is read */
    job.sha256_on = job.need[PSRE_HASH_SHA256] || job.want_content;
    if (job.sha256_on) {
        psre_sha256_init(&job.sha256);
    }
    job.active = true;
}

static void section_hashes(const psre_pe_info_t *pe, char *hit, uint32_t cap) {
    hit[0] = 0;
    if (!psre_sigdb_has_section_hashes()) {
        return;
    }
    for (uint32_t i = 0; i < pe->sections_kept; ++i) {
        const psre_pe_section_t *s = &pe->sections[i];
        if (!s->raw_size || (uint64_t)s->raw_offset + s->raw_size > job.stored) {
            continue;
        }
        bool need[PSRE_HASH_KINDS];
        psre_sigdb_section_hashes_needed(s->raw_size, need);
        const uint8_t *d = content + s->raw_offset;
        uint8_t h[32];
        const char *name = 0;
        if (need[PSRE_HASH_MD5]) {
            psre_md5_t c;
            psre_md5_init(&c);
            psre_md5_update(&c, d, s->raw_size);
            psre_md5_final(&c, h);
            name = psre_sigdb_lookup_section(PSRE_HASH_MD5, h, s->raw_size);
        }
        if (!name && need[PSRE_HASH_SHA1]) {
            psre_sha1_t c;
            psre_sha1_init(&c);
            psre_sha1_update(&c, d, s->raw_size);
            psre_sha1_final(&c, h);
            name = psre_sigdb_lookup_section(PSRE_HASH_SHA1, h, s->raw_size);
        }
        if (!name && need[PSRE_HASH_SHA256]) {
            psre_sha256_t c;
            psre_sha256_init(&c);
            psre_sha256_update(&c, d, s->raw_size);
            psre_sha256_final(&c, h);
            name = psre_sigdb_lookup_section(PSRE_HASH_SHA256, h, s->raw_size);
        }
        if (name) {
            scopy(hit, cap, name);
            return;
        }
    }
}

static void finish_file(void) {
    job.active = false;
    uint8_t md5[16], sha1[20], sha256[32];
    bool have256 = false;
    const char *sig = 0;
    bool allowed = false;
    char detail[PSRE_HEUR_DETAIL_MAX];
    detail[0] = 0;
    bool complete = job.f.pos == job.node.size;
    if (complete && job.need[PSRE_HASH_MD5]) {
        psre_md5_final(&job.md5, md5);
        sig = psre_sigdb_lookup(PSRE_HASH_MD5, md5, job.node.size, &allowed);
    }
    if (complete && !allowed && job.need[PSRE_HASH_SHA1]) {
        psre_sha1_final(&job.sha1, sha1);
        bool a = false;
        const char *s = psre_sigdb_lookup(PSRE_HASH_SHA1, sha1, job.node.size, &a);
        allowed = allowed || a;
        sig = sig ? sig : s;
    }
    if (complete && job.sha256_on) {
        psre_sha256_final(&job.sha256, sha256);
        have256 = true;
        if (!allowed && job.need[PSRE_HASH_SHA256]) {
            bool a = false;
            const char *s = psre_sigdb_lookup(PSRE_HASH_SHA256, sha256, job.node.size, &a);
            allowed = allowed || a;
            sig = sig ? sig : s;
        }
    }
    if (allowed) {
        return; /* on an allow list: never reported */
    }
    if (sig) {
        scopy(detail, sizeof(detail), "Known malware (hash signature)");
        add_finding(PSRE_SEV_HIGH, PSRE_FIND_SIGNATURE, sig, job.path, detail, job.node.size,
                    have256 ? sha256 : 0);
    }
    psre_pe_info_t pe;
    bool is_pe = psre_pe_parse(content, job.stored, &pe);
    if (!sig && job.want_content && complete) {
        char name[PSRE_SIGDB_NAME_MAX];
        if (is_pe) {
            section_hashes(&pe, name, sizeof(name));
            if (name[0]) {
                add_finding(PSRE_SEV_HIGH, PSRE_FIND_SIGNATURE, name, job.path,
                            "Known malware (PE section hash)", job.node.size, have256 ? sha256 : 0);
                sig = "section";
            }
        }
        if (!sig) {
            const char *p = psre_sigdb_match(content, job.stored, is_pe ? &pe : 0);
            if (p) {
                add_finding(PSRE_SEV_HIGH, PSRE_FIND_SIGNATURE, p, job.path, "Known malware (byte pattern)",
                            job.node.size, have256 ? sha256 : 0);
                sig = p;
            }
        }
    }
    /* heuristics: report the most severe one, unless a signature already named the file */
    psre_heur_hit_t best = {PSRE_SEV_NONE, {0}, {0}}, h;
    if (job.name_hit_valid) {
        best = job.name_hit;
    }
    if (job.stored &&
        psre_heur_check_content(job.path, content, job.stored, job.node.size, is_pe ? &pe : 0, &h) &&
        h.severity > best.severity) {
        best = h;
    }
    if (complete && job.want_content && psre_heur_is_task_file(job.path) &&
        psre_heur_check_task(job.path, content, job.stored, &h) && h.severity > best.severity) {
        best = h;
    }
    if (complete && job.want_content && psre_heur_is_hosts_file(job.path) &&
        psre_heur_check_hosts(content, job.stored, &h) && h.severity > best.severity) {
        best = h;
    }
    if (!sig && best.severity != PSRE_SEV_NONE) {
        psre_find_kind_t kind = (best.name[5] == 'A') ? PSRE_FIND_AUTOSTART : PSRE_FIND_HEURISTIC;
        add_finding(best.severity, kind, best.name, job.path, best.detail, job.node.size,
                    have256 ? sha256 : 0);
    }
}

/* Reads one chunk of the current file. */
static void file_step(void) {
    uint64_t pos = job.f.pos;
    uint8_t *dst;
    uint32_t want;
    if (job.want_content) {
        dst = content + pos;
        uint64_t left = job.node.size - pos;
        want = left < CHUNK ? (uint32_t)left : CHUNK;
    } else {
        /* streaming a big file for its hash: keep the first HEAD_BYTES for the header checks */
        uint64_t at = pos < HEAD_BYTES ? pos : HEAD_BYTES;
        dst = content + at;
        uint64_t room = (pos < HEAD_BYTES ? HEAD_BYTES - pos : CHUNK);
        uint64_t left = job.node.size - pos;
        want = (uint32_t)(left < room ? left : room);
    }
    uint32_t got = 0;
    if (!psre_fs_read(&job.f, dst, want, &got)) {
        ++st.unreadable;
        job.active = false;
        if (job.name_hit_valid) {
            add_finding(job.name_hit.severity, PSRE_FIND_HEURISTIC, job.name_hit.name, job.path,
                        job.name_hit.detail, job.node.size, 0);
        }
        return;
    }
    if (!got) {
        finish_file(); /* shorter than its recorded size */
        return;
    }
    if (job.need[PSRE_HASH_MD5]) {
        psre_md5_update(&job.md5, dst, got);
    }
    if (job.need[PSRE_HASH_SHA1]) {
        psre_sha1_update(&job.sha1, dst, got);
    }
    if (job.sha256_on) {
        psre_sha256_update(&job.sha256, dst, got);
    }
    st.bytes += got;
    uint64_t end = pos + got;
    if (job.want_content) {
        job.stored = end;
    } else if (end <= HEAD_BYTES) {
        job.stored = end;
    }
    if (job.f.pos >= job.node.size) {
        finish_file();
    }
}

/* ---- drive handling ------------------------------------------------------- */

static void finish_scan(psre_scan_state_t final_state) {
    psre_fs_release("scan");
    if (restore_index >= 0) {
        (void)psre_fs_mount_scanned((uint32_t)restore_index);
    }
    restore_index = -1;
    st.state = final_state;
    st.end_ticks = psre_pit_ticks();
    phase = PH_IDLE;
    job.active = false;
    st.current[0] = 0;
    psre_scan_report_status();
}

static bool begin_drive(void) {
    if (st.all_drives) {
        while (drive_index < drive_count) {
            uint32_t v = drives[drive_index++];
            if (psre_fs_mount_scanned(v)) {
                st.drive = psre_fs_mounted_letter();
                generation = psre_fs_mount_generation();
                return true;
            }
            ++st.errors;
            ++st.drives_done;
        }
        return false;
    }
    if (drive_index++ > 0) {
        return false;
    }
    st.drive = psre_fs_mounted_letter();
    generation = psre_fs_mount_generation();
    return true;
}

static void start_walk_of_drive(void) {
    stack_used = 0;
    entry_count = entry_index = 0;
    zero(visited, sizeof(uint64_t) * VISITED_SLOTS);
    build_roots();
}

/* Pushes the next root; false when the drive is done. */
static bool next_root(void) {
    while (root_index < root_count) {
        const root_t *r = &roots[root_index++];
        psre_fs_node_t n;
        if (!resolve(r->path, &n)) {
            if (st.mode == PSRE_SCAN_FOLDER) {
                scopy(st.message, sizeof(st.message), "Folder not found: ");
                sappend(st.message, sizeof(st.message), r->path);
                ++st.errors;
            }
            continue;
        }
        if (!n.directory) {
            /* a single file (folder scan of a file path) */
            entry_count = 0;
            entry_index = 0;
            entries[entry_count++] = n;
            scopy(dir_path, sizeof(dir_path), r->path);
            uint32_t len = slen(dir_path);
            while (len && dir_path[len - 1u] != '\\' && dir_path[len - 1u] != '/') {
                --len;
            }
            dir_path[len ? len - 1u : 0] = 0;
            return true;
        }
        char rel[PSRE_SCAN_PATH_MAX];
        scopy(rel, sizeof(rel), (r->path[0] == '\\' && r->path[1] == 0) ? "" : r->path);
        for (char *c = rel; *c; ++c) {
            if (*c == '/') {
                *c = '\\';
            }
        }
        if (push_dir(n.ref, 0, r->max_depth, rel)) {
            return true;
        }
    }
    return false;
}

/* One unit of work. Returns false when the scan ended. */
static bool work(void) {
    switch (phase) {
        case PH_LOAD:
            if (!psre_sigdb_get_stats()->built && !psre_sigdb_rebuild()) {
                scopy(st.message, sizeof(st.message), "Not enough memory for the signature database");
                finish_scan(PSRE_SCAN_FAILED);
                return false;
            }
            st.state = PSRE_SCAN_RUNNING;
            phase = PH_NEXT_DRIVE;
            return true;
        case PH_NEXT_DRIVE:
            if (!begin_drive()) {
                phase = PH_FINISH;
                return true;
            }
            start_walk_of_drive();
            phase = (st.mode == PSRE_SCAN_FOLDER) ? PH_WALK : PH_REGISTRY;
            return true;
        case PH_REGISTRY:
            if (is_windows_drive()) {
                check_registry();
            }
            phase = PH_WALK;
            return true;
        case PH_WALK:
            if (psre_fs_mount_generation() != generation) {
                scopy(st.message, sizeof(st.message), "Scan stopped: the drive was changed during the scan");
                finish_scan(PSRE_SCAN_CANCELLED);
                return false;
            }
            if (job.active) {
                file_step();
                return true;
            }
            if (entry_index < entry_count) {
                start_file(&entries[entry_index++]);
                return true;
            }
            {
                frame_t fr;
                static char path[PSRE_SCAN_PATH_MAX];
                if (pop_dir(&fr, path)) {
                    open_dir(&fr, path);
                    return true;
                }
            }
            if (next_root()) {
                return true;
            }
            ++st.drives_done;
            phase = PH_NEXT_DRIVE;
            return true;
        case PH_FINISH:
            finish_scan(PSRE_SCAN_DONE);
            return false;
        default:
            return false;
    }
}

bool psre_scan_step(uint32_t budget_ticks) {
    if (phase == PH_IDLE) {
        return false;
    }
    uint64_t start = psre_pit_ticks();
    for (uint32_t units = 0; units < 100000u; ++units) {
        if (!work()) {
            return false;
        }
        if (psre_pit_ticks() - start >= budget_ticks) {
            break;
        }
    }
    return phase != PH_IDLE;
}

bool psre_scan_busy(void) {
    return phase != PH_IDLE;
}

const psre_scan_status_t *psre_scan_get_status(void) {
    if (!st.max_content) {
        st.max_content = PSRE_SCAN_DEFAULT_MAX_CONTENT;
    }
    return &st;
}

void psre_scan_cancel(void) {
    if (phase != PH_IDLE) {
        scopy(st.message, sizeof(st.message), "Scan cancelled");
        finish_scan(PSRE_SCAN_CANCELLED);
    }
}

/* ---- start ---------------------------------------------------------------- */

static bool parse_folder(const char *folder, char *letter, char *rel) {
    *letter = 0;
    const char *p = folder ? folder : "";
    while (*p == ' ') {
        ++p;
    }
    if (((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) && p[1] == ':') {
        *letter = (char)(p[0] & ~0x20);
        p += 2;
    }
    rel[0] = 0;
    if (*p != '\\' && *p != '/') {
        scopy(rel, PSRE_SCAN_PATH_MAX, "\\");
    }
    sappend(rel, PSRE_SCAN_PATH_MAX, p);
    for (char *c = rel; *c; ++c) {
        if (*c == '/') {
            *c = '\\';
        }
    }
    uint32_t n = slen(rel);
    while (n > 1u && rel[n - 1u] == '\\') {
        rel[--n] = 0;
    }
    return true;
}

bool psre_scan_start(psre_scan_mode_t mode, const char *folder, bool all_drives) {
    if (phase != PH_IDLE) {
        return false;
    }
    if (!psre_fs_claim("scan")) {
        scopy(st.message, sizeof(st.message), "Wait until the paste is finished");
        st.state = PSRE_SCAN_FAILED;
        return false;
    }
    uint64_t max_content = st.max_content ? st.max_content : PSRE_SCAN_DEFAULT_MAX_CONTENT;
    zero(&st, sizeof(st));
    st.max_content = max_content;
    st.mode = mode;
    st.all_drives = all_drives && mode != PSRE_SCAN_FOLDER;
    st.start_ticks = psre_pit_ticks();
    restore_index = -1;
    drive_count = drive_index = 0;
    job.active = false;
    if (!ensure_memory()) {
        scopy(st.message, sizeof(st.message), "Not enough memory to scan");
        st.state = PSRE_SCAN_FAILED;
        psre_fs_release("scan");
        return false;
    }
    psre_fs_volume_info_t vols[PSRE_FS_MAX_VOLUMES];
    char want_letter = 0;
    if (mode == PSRE_SCAN_FOLDER) {
        parse_folder(folder, &want_letter, folder_arg);
    }
    if (st.all_drives || want_letter) {
        uint32_t n = psre_fs_scan_volumes(vols, PSRE_FS_MAX_VOLUMES);
        if (n > PSRE_FS_MAX_VOLUMES) {
            n = PSRE_FS_MAX_VOLUMES;
        }
        for (uint32_t i = 0; i < n; ++i) {
            if (vols[i].mounted) {
                restore_index = (int32_t)i;
            }
            if (st.all_drives && vols[i].letter && !vols[i].usb && drive_count < MAX_DRIVES) {
                drives[drive_count++] = i;
            }
            if (want_letter && vols[i].letter == want_letter) {
                drives[0] = i;
                drive_count = 1;
            }
        }
        if (want_letter && !drive_count) {
            scopy(st.message, sizeof(st.message), "No drive with that letter");
            st.state = PSRE_SCAN_FAILED;
            psre_fs_release("scan");
            return false;
        }
        if (want_letter) {
            st.all_drives = true; /* mount that drive, restore afterwards */
            if (restore_index >= 0 && vols[restore_index].letter == want_letter) {
                st.all_drives = false;
                restore_index = -1;
            }
        }
        if (st.all_drives && !drive_count) {
            scopy(st.message, sizeof(st.message), "No internal drive found");
            st.state = PSRE_SCAN_FAILED;
            psre_fs_release("scan");
            return false;
        }
    }
    if (!st.all_drives) {
        restore_index = -1;
        if (!psre_fs_mounted_type() && !psre_fat32_mount_first()) {
            scopy(st.message, sizeof(st.message), "No drive is mounted");
            st.state = PSRE_SCAN_FAILED;
            psre_fs_release("scan");
            return false;
        }
        if (!psre_fs_mounted_letter()) {
            (void)psre_fs_scan_volumes(0, 0); /* refresh the letters */
        }
    }
    st.drives_total = st.all_drives ? drive_count : 1u;
    st.state = PSRE_SCAN_LOADING;
    phase = PH_LOAD;
    scopy(st.message, sizeof(st.message),
          mode == PSRE_SCAN_QUICK ? "Quick scan" : (mode == PSRE_SCAN_FULL ? "Full scan" : "Folder scan"));
    psre_scan_schedule();
    return true;
}

/* ---- loading signature files ---------------------------------------------- */

static bool load_file(const psre_fs_node_t *n, const char *display) {
    if (n->size > 0x7FFFFFFFull) {
        return false;
    }
    char *data = (char *)psre_m073_alloc(n->size + 1u);
    if (!data) {
        serial_write("[M073] Not enough memory for ");
        serial_write(display);
        serial_write("\n");
        return false;
    }
    psre_fs_file_t f;
    uint64_t done = 0;
    if (!psre_fs_open_ref(n->ref, n->size, &f)) {
        psre_m073_free(data, n->size + 1u);
        return false;
    }
    while (done < n->size) {
        uint32_t got = 0;
        uint64_t left = n->size - done;
        uint32_t want = left > (1u << 20) ? (1u << 20) : (uint32_t)left;
        if (!psre_fs_read(&f, data + done, want, &got) || !got) {
            psre_m073_free(data, n->size + 1u);
            serial_write("[M073] Read error: ");
            serial_write(display);
            serial_write("\n");
            return false;
        }
        done += got;
    }
    data[n->size] = 0;
    if (!psre_sigdb_add_source(n->name, data, n->size, false)) {
        psre_m073_free(data, n->size + 1u);
        serial_write("[M073] Too many signature files.\n");
        return false;
    }
    serial_write("[M073] Loaded ");
    serial_write(display);
    serial_write(" (");
    write_u64(n->size);
    serial_write(" bytes)\n");
    return true;
}

typedef struct {
    psre_fs_node_t files[PSRE_SIGDB_MAX_SOURCES];
    uint32_t count;
} sigdir_t;

static sigdir_t sigdir;

static bool sig_ext(const char *name) {
    static const char *const ext[] = {".hdb", ".hdu", ".hsb", ".hsu", ".mdb",  ".mdu", ".msb", ".msu",
                                      ".ndb", ".ndu", ".fp",  ".sfp", ".ign2", ".ign", 0};
    uint32_t n = slen(name);
    for (uint32_t i = 0; ext[i]; ++i) {
        uint32_t e = slen(ext[i]);
        if (n > e && iequal(name + n - e, ext[i])) {
            return true;
        }
    }
    return false;
}

static bool sigdir_cb(void *ctx, const psre_fs_node_t *n) {
    sigdir_t *s = (sigdir_t *)ctx;
    if (!n->directory && sig_ext(n->name) && s->count < PSRE_SIGDB_MAX_SOURCES) {
        s->files[s->count++] = *n;
    }
    return true;
}

bool psre_scan_load_signatures(const char *path) {
    if (phase != PH_IDLE) {
        serial_write("[M073] Wait for the scan to finish first.\n");
        return false;
    }
    if (!psre_fs_mounted_type()) {
        serial_write("[M073] No drive is mounted.\n");
        return false;
    }
    char letter, rel[PSRE_SCAN_PATH_MAX];
    parse_folder(path, &letter, rel);
    psre_fs_node_t n;
    if (!resolve(rel, &n)) {
        serial_write("[M073] Not found on the mounted drive: ");
        serial_write(rel);
        serial_write("\n");
        return false;
    }
    bool ok = false;
    if (n.directory) {
        sigdir.count = 0;
        (void)psre_fs_list_ref(n.ref, sigdir_cb, &sigdir);
        for (uint32_t i = 0; i < sigdir.count; ++i) {
            char shown[PSRE_SCAN_PATH_MAX];
            join(shown, sizeof(shown), rel, sigdir.files[i].name);
            ok = load_file(&sigdir.files[i], shown) || ok;
        }
        if (!sigdir.count) {
            serial_write(
                "[M073] No signature files (.hdb .hsb .mdb .msb .ndb .fp .sfp .ign2) in that folder.\n");
        }
    } else if (sig_ext(n.name)) {
        ok = load_file(&n, rel);
    } else {
        serial_write("[M073] Unknown signature file type (use .hdb .hsb .mdb .msb .ndb .fp .sfp .ign2).\n");
    }
    if (ok) {
        if (psre_sigdb_rebuild()) {
            psre_scan_report_database();
        } else {
            serial_write("[M073] Not enough memory for the signature database.\n");
        }
    }
    return ok;
}

/* ---- reports -------------------------------------------------------------- */

static const char *state_name(psre_scan_state_t s) {
    switch (s) {
        case PSRE_SCAN_LOADING:
            return "loading signatures";
        case PSRE_SCAN_RUNNING:
            return "running";
        case PSRE_SCAN_DONE:
            return "finished";
        case PSRE_SCAN_CANCELLED:
            return "cancelled";
        case PSRE_SCAN_FAILED:
            return "failed";
        default:
            return "idle";
    }
}

void psre_scan_report_status(void) {
    const psre_scan_status_t *s = psre_scan_get_status();
    serial_write("[M073] Scan ");
    serial_write(state_name(s->state));
    if (s->message[0]) {
        serial_write(" - ");
        serial_write(s->message);
    }
    serial_write("\n  files ");
    write_u64(s->files);
    serial_write(", folders ");
    write_u64(s->folders);
    serial_write(", read ");
    write_u64(s->bytes / (1024u * 1024u));
    serial_write(" MiB, drives ");
    write_u64(s->drives_done);
    serial_write("/");
    write_u64(s->drives_total);
    serial_write(", time ");
    uint64_t end =
        (s->state == PSRE_SCAN_RUNNING || s->state == PSRE_SCAN_LOADING) ? psre_pit_ticks() : s->end_ticks;
    write_u64(s->start_ticks && end >= s->start_ticks ? (end - s->start_ticks) / 100u : 0u);
    serial_write(" s\n  findings ");
    write_u64(s->findings);
    serial_write(" (high ");
    write_u64(s->by_severity[PSRE_SEV_HIGH]);
    serial_write(", medium ");
    write_u64(s->by_severity[PSRE_SEV_MEDIUM]);
    serial_write(", low ");
    write_u64(s->by_severity[PSRE_SEV_LOW]);
    serial_write(", info ");
    write_u64(s->by_severity[PSRE_SEV_INFO]);
    serial_write(")\n  only name/hash checked (over ");
    write_u64(s->max_content / (1024u * 1024u));
    serial_write(" MiB) ");
    write_u64(s->skipped_large);
    serial_write(", unreadable ");
    write_u64(s->unreadable);
    serial_write(", folder errors ");
    write_u64(s->errors);
    serial_write("\n");
    if (s->state == PSRE_SCAN_RUNNING && s->current[0]) {
        serial_write("  now: ");
        serial_write(s->current);
        serial_write("\n");
    }
}

void psre_scan_report_findings(psre_severity_t minimum) {
    uint32_t n = psre_scan_finding_count(), shown = 0;
    for (uint32_t i = 0; i < n; ++i) {
        const psre_scan_finding_t *f = &findings[i];
        if (f->severity < minimum) {
            continue;
        }
        ++shown;
        serial_write(psre_severity_name(f->severity));
        serial_write("  ");
        serial_write(f->name);
        serial_write("\n    ");
        serial_write(f->path);
        serial_write("\n");
        if (f->detail[0]) {
            serial_write("    ");
            serial_write(f->detail);
            serial_write("\n");
        }
        if (f->has_sha256) {
            char hex[65];
            psre_hash_hex(f->sha256, 32, hex);
            serial_write("    SHA-256 ");
            serial_write(hex);
            serial_write("\n");
        }
    }
    if (!shown) {
        serial_write("[M073] No findings");
        serial_write(minimum > PSRE_SEV_INFO ? " at this level (try: scan results all).\n" : ".\n");
    }
    if (st.dropped) {
        serial_write("[M073] ");
        write_u64(st.dropped);
        serial_write(" more findings were not kept (list full).\n");
    }
}

void psre_scan_report_database(void) {
    if (!psre_sigdb_get_stats()->built) {
        (void)psre_sigdb_rebuild();
    }
    const psre_sigdb_stats_t *s = psre_sigdb_get_stats();
    serial_write("[M073] Signature database: ");
    write_u64(s->file_hashes[0]);
    serial_write(" MD5, ");
    write_u64(s->file_hashes[1]);
    serial_write(" SHA-1, ");
    write_u64(s->file_hashes[2]);
    serial_write(" SHA-256 file hashes; ");
    write_u64(s->section_hashes[0] + s->section_hashes[1] + s->section_hashes[2]);
    serial_write(" PE section hashes; ");
    write_u64(s->patterns);
    serial_write(" byte patterns; ");
    write_u64(s->allow_hashes);
    serial_write(" allow-list; ");
    write_u64(s->ignored_names);
    serial_write(" ignored names\n  skipped: ");
    write_u64(s->unsupported);
    serial_write(" unsupported, ");
    write_u64(s->malformed);
    serial_write(" malformed lines; memory ");
    write_u64(s->memory_bytes / 1024u);
    serial_write(" KiB\n  sources:\n");
    for (uint32_t i = 0; i < psre_sigdb_source_count(); ++i) {
        const psre_sigdb_source_t *src = psre_sigdb_get_source(i);
        serial_write("    ");
        serial_write(src->name);
        serial_write(src->builtin ? " (built in)" : (src->module ? " (boot module)" : " (loaded)"));
        serial_write(": ");
        write_u64(src->lines);
        serial_write(" signatures");
        if (src->rejected) {
            serial_write(", ");
            write_u64(src->rejected);
            serial_write(" skipped");
        }
        serial_write("\n");
    }
}

/* ---- commands ------------------------------------------------------------- */

static bool word(const char **p, char *out, uint32_t cap) {
    while (**p == ' ') {
        ++*p;
    }
    uint32_t n = 0;
    while (**p && **p != ' ' && n + 1u < cap) {
        out[n++] = *(*p)++;
    }
    out[n] = 0;
    return n > 0;
}

static void help(void) {
    serial_write(
        "scan quick [all]       quick scan of the mounted drive (all: every internal drive)\n"
        "scan full [all]        scan every file\n"
        "scan folder PATH       scan one folder or file, e.g. scan folder C:\\Users\\bob\\Downloads\n"
        "scan status            progress of the running scan\n"
        "scan stop              stop the scan\n"
        "scan results [LEVEL]   findings: all, info, low, medium (default), high\n"
        "scan db                signature database and its sources\n"
        "scan load PATH         load a ClamAV signature file or folder from the mounted drive\n"
        "scan maxsize MB        content limit per file (1-256, default 16)\n");
}

bool psre_scan_command(const char *args) {
    const char *p = args ? args : "";
    char w[32], w2[PSRE_SCAN_PATH_MAX];
    if (!word(&p, w, sizeof(w)) || iequal(w, "help")) {
        help();
        return true;
    }
    if (iequal(w, "quick") || iequal(w, "full")) {
        bool all = word(&p, w2, sizeof(w2)) && iequal(w2, "all");
        if (!psre_scan_start(iequal(w, "quick") ? PSRE_SCAN_QUICK : PSRE_SCAN_FULL, 0, all)) {
            serial_write(phase != PH_IDLE ? "[M073] A scan is already running (scan status / scan stop).\n"
                                          : "[M073] Scan not started: ");
            if (phase == PH_IDLE) {
                serial_write(st.message);
                serial_write("\n");
            }
            return true;
        }
        serial_write("[M073] Scan started in the background. Use 'scan status' and 'scan results'.\n");
        return true;
    }
    if (iequal(w, "folder")) {
        while (*p == ' ') {
            ++p;
        }
        if (!*p) {
            serial_write("usage: scan folder PATH\n");
            return true;
        }
        if (!psre_scan_start(PSRE_SCAN_FOLDER, p, false)) {
            serial_write("[M073] Scan not started: ");
            serial_write(phase != PH_IDLE ? "a scan is already running" : st.message);
            serial_write("\n");
            return true;
        }
        serial_write("[M073] Scan started in the background. Use 'scan status' and 'scan results'.\n");
        return true;
    }
    if (iequal(w, "status")) {
        psre_scan_report_status();
        return true;
    }
    if (iequal(w, "stop") || iequal(w, "cancel")) {
        if (phase == PH_IDLE) {
            serial_write("[M073] No scan is running.\n");
        } else {
            psre_scan_cancel();
        }
        return true;
    }
    if (iequal(w, "results")) {
        psre_severity_t min = PSRE_SEV_MEDIUM;
        if (word(&p, w2, sizeof(w2))) {
            if (iequal(w2, "all") || iequal(w2, "info")) {
                min = PSRE_SEV_INFO;
            } else if (iequal(w2, "low")) {
                min = PSRE_SEV_LOW;
            } else if (iequal(w2, "high")) {
                min = PSRE_SEV_HIGH;
            }
        }
        psre_scan_report_findings(min);
        return true;
    }
    if (iequal(w, "db")) {
        psre_scan_report_database();
        return true;
    }
    if (iequal(w, "load")) {
        while (*p == ' ') {
            ++p;
        }
        if (!*p) {
            serial_write("usage: scan load PATH   (file or folder on the mounted drive)\n");
            return true;
        }
        (void)psre_scan_load_signatures(p);
        return true;
    }
    if (iequal(w, "maxsize")) {
        uint64_t mb = 0;
        if (word(&p, w2, sizeof(w2))) {
            for (const char *c = w2; *c >= '0' && *c <= '9'; ++c) {
                mb = mb * 10u + (uint64_t)(*c - '0');
            }
        }
        if (!mb) {
            serial_write("usage: scan maxsize MB (1-256)\n");
            return true;
        }
        psre_scan_set_max_content(mb * 1024u * 1024u);
        serial_write("[M073] Content limit: ");
        write_u64(psre_scan_get_status()->max_content / (1024u * 1024u));
        serial_write(" MiB per file\n");
        return true;
    }
    return false;
}
