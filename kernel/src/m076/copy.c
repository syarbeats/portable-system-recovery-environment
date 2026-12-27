/*
 * M076 - Copy and paste (see psre/m076/copy.h).
 *
 * A paste is a small state machine run by psre_copy_step(): COUNTING walks the clipboard to add up files and
 * bytes (for the progress bar), COPYING walks it again depth first, making folders and streaming each file
 * in 256 KiB chunks from the source drive (read through M006) into the FAT32 writer (M075).
 */
#include <psre/m076/copy.h>
#include <psre/m075/fatw.h>
#include <psre/m072/clock.h>
#include <psre/m047/block.h>
#include <psre/m071/volumes.h>
#include <psre/m003/pit.h>
#include <psre/serial.h>

#define CHUNK       (256u * 1024u)
#define MAX_ENTRIES 8192u
#define MAX_FRAMES  1024u
#define OWNER       "copy"

void psre_copy_schedule(void); /* kernel: M050 task (copy_boot.c); tests: stub */

typedef struct {
    uint64_t ref;
    uint32_t dst; /* destination folder cluster (COPYING) */
    char path[PSRE_COPY_PATH_MAX];
} frame_t;

typedef enum {
    PH_IDLE,
    PH_COUNT,
    PH_COPY,
    PH_FINISH
} phase_t;

/* clipboard */
static char clip[PSRE_CLIP_MAX_ITEMS][PSRE_COPY_PATH_MAX];
static uint32_t clip_count;
static int32_t clip_volume = -1;
static uint64_t clip_lba;
static bool clip_usb;
static char clip_letter;

/* job */
static psre_copy_status_t st;
static phase_t phase;
static int32_t target_volume = -1;
static uint64_t target_lba, target_sectors;
static bool same_volume, switched;
static uint32_t dest_cluster;
static uint32_t item_index;
static frame_t frames[MAX_FRAMES];
static uint32_t frame_count;
static psre_fs_node_t entries[MAX_ENTRIES];
static uint32_t entry_count, entry_index;
static uint32_t cur_dst;
static char cur_path[PSRE_COPY_PATH_MAX];
static bool file_active;
static psre_fs_file_t src_file;
static psre_fatw_file_t dst_file;
static uint64_t file_size;
static uint8_t chunk[CHUNK];

/* ---- helpers -------------------------------------------------------------- */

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
    char b[24];
    uint32_t n = 0;
    do {
        b[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v && n < sizeof(b));
    char r[24];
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

/* "/a/b" from "a\b", "/a/b/", "\a\b" */
static void normalize(const char *in, char *out) {
    uint32_t n = 0;
    out[n++] = '/';
    for (const char *p = in ? in : ""; *p && n + 1u < PSRE_COPY_PATH_MAX; ++p) {
        char c = *p == '\\' ? '/' : *p;
        if (c == '/' && out[n - 1u] == '/') {
            continue;
        }
        out[n++] = c;
    }
    while (n > 1u && out[n - 1u] == '/') {
        --n;
    }
    out[n] = 0;
}

static const char *base_name(const char *path) {
    const char *b = path;
    for (const char *p = path; *p; ++p) {
        if (*p == '/') {
            b = p + 1;
        }
    }
    return b;
}

static void join(char *out, const char *dir, const char *name) {
    scopy(out, PSRE_COPY_PATH_MAX, dir);
    if (slen(out) > 1u) {
        sappend(out, PSRE_COPY_PATH_MAX, "/");
    }
    sappend(out, PSRE_COPY_PATH_MAX, name);
}

static void set_message(const char *a, const char *b) {
    scopy(st.message, sizeof(st.message), a);
    sappend(st.message, sizeof(st.message), b);
}

/* ---- source side (M006 node API) ----------------------------------------- */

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

static bool resolve(const char *path, psre_fs_node_t *out) {
    psre_fs_node_t cur;
    for (uint32_t i = 0; i < sizeof(cur); ++i) {
        ((uint8_t *)&cur)[i] = 0;
    }
    cur.ref = psre_fs_root_ref();
    cur.directory = true;
    const char *p = path;
    while (*p) {
        while (*p == '/' || *p == '\\') {
            ++p;
        }
        if (!*p) {
            break;
        }
        char part[PSRE_FS_NAME_MAX];
        uint32_t n = 0;
        while (*p && *p != '/' && *p != '\\' && n + 1u < sizeof(part)) {
            part[n++] = *p++;
        }
        part[n] = 0;
        lookup_t l;
        l.want = part;
        l.ok = false;
        if (!cur.directory || !psre_fs_list_ref(cur.ref, lookup_cb, &l) || !l.ok) {
            return false;
        }
        cur = l.found;
    }
    *out = cur;
    return true;
}

static bool list_cb(void *ctx, const psre_fs_node_t *n) {
    (void)ctx;
    if (n->attributes & 0x400u) {
        return true; /* NTFS junctions and links: not followed */
    }
    if (entry_count < MAX_ENTRIES) {
        entries[entry_count++] = *n;
    } else {
        ++st.skipped;
    }
    return true;
}

static int32_t mounted_volume(void) {
    int32_t i = psre_fs_mounted_index();
    if (i < 0 && psre_fs_mounted_type()) {
        (void)psre_fs_scan_volumes(0, 0); /* mounted outside the This PC list: refresh it */
        i = psre_fs_mounted_index();
    }
    return i;
}

/* ---- clipboard ------------------------------------------------------------ */

bool psre_clip_set(const char *const *paths, uint32_t count) {
    if (!paths || !count || count > PSRE_CLIP_MAX_ITEMS || psre_copy_busy()) {
        return false;
    }
    int32_t v = mounted_volume();
    if (v < 0) {
        return false;
    }
    uint32_t n = 0;
    for (uint32_t i = 0; i < count; ++i) {
        char p[PSRE_COPY_PATH_MAX];
        normalize(paths[i], p);
        psre_fs_node_t node;
        if (p[1] == 0 || !resolve(p, &node)) {
            return false; /* the drive itself cannot be copied, and every path must exist */
        }
        scopy(clip[n++], PSRE_COPY_PATH_MAX, p);
    }
    clip_count = n;
    clip_volume = v;
    (void)psre_fs_volume_location((uint32_t)v, &clip_lba, 0, &clip_usb);
    clip_letter = psre_fs_mounted_letter();
    return true;
}

void psre_clip_clear(void) {
    clip_count = 0;
    clip_volume = -1;
}

uint32_t psre_clip_count(void) {
    return clip_count;
}

const char *psre_clip_path(uint32_t index) {
    return index < clip_count ? clip[index] : 0;
}

char psre_clip_source_letter(void) {
    return clip_count ? clip_letter : 0;
}

/* ---- target side ---------------------------------------------------------- */

static bool usb_read(void *ctx, uint64_t lba, uint32_t count, void *buffer) {
    (void)ctx;
    return psre_m047_read_sectors(lba, count, buffer);
}

static bool usb_write(void *ctx, uint64_t lba, uint32_t count, const void *buffer) {
    (void)ctx;
    return psre_m047_write_sectors(lba, count, buffer);
}

static bool usb_flush(void *ctx) {
    (void)ctx;
    return psre_m047_flush();
}

static const psre_fatw_device_t usb_device = {usb_read, usb_write, usb_flush, 0};

bool psre_copy_target_ok(char reason[96]) {
    char dummy[96];
    char *r = reason ? reason : dummy;
    r[0] = 0;
    if (psre_copy_busy()) {
        scopy(r, 96, "a paste is still running");
        return false;
    }
    int32_t v = mounted_volume();
    bool usb = false;
    if (v < 0 || !psre_fs_volume_location((uint32_t)v, 0, 0, &usb)) {
        scopy(r, 96, "no drive is open");
        return false;
    }
    if (!usb || psre_fs_mounted_type() != PSRE_VOLUME_FAT32) {
        scopy(r, 96, "PSRE only writes to USB sticks formatted FAT32; this drive stays read-only");
        return false;
    }
    const psre_m047_status_t *u = psre_m047_get_status();
    if (!u || !u->ready) {
        scopy(r, 96, "the USB stick is not ready");
        return false;
    }
    if (u->write_protected) {
        scopy(r, 96, "the USB stick is write-protected (check its lock switch)");
        return false;
    }
    return true;
}

/* Opens the writer on the mounted USB FAT32 drive. */
static bool open_target(char reason[96]) {
    if (!psre_copy_target_ok(reason)) {
        return false;
    }
    target_volume = mounted_volume();
    bool usb;
    (void)psre_fs_volume_location((uint32_t)target_volume, &target_lba, &target_sectors, &usb);
    psre_m072_datetime_t now;
    if (psre_m072_now(&now)) {
        psre_fatw_set_time(now.year, now.month, now.day, now.hour, now.minute, now.second);
    }
    if (!psre_fatw_open(&usb_device, target_lba, target_sectors)) {
        scopy(reason, 96, psre_fatw_get_status()->error);
        return false;
    }
    return true;
}

/* Remounts the stick so M006 does not show stale contents. */
static void refresh_target(void) {
    if (target_volume >= 0) {
        (void)psre_fs_mount_scanned((uint32_t)target_volume);
    }
    ++st.changes;
}

/* Splits "/a/b/name" into dir "/a/b" and name. */
static void split(const char *path, char *dir, char *name) {
    char p[PSRE_COPY_PATH_MAX];
    normalize(path, p);
    scopy(name, PSRE_COPY_PATH_MAX, base_name(p));
    scopy(dir, PSRE_COPY_PATH_MAX, p);
    uint32_t n = slen(dir) - slen(name);
    dir[n > 1u ? n - 1u : 1u] = 0;
}

bool psre_copy_mkdir(const char *dir, const char *name, char created[128]) {
    char reason[96];
    if (created) {
        created[0] = 0;
    }
    st.message[0] = 0;
    if (!name || !name[0]) {
        set_message("Give the folder a name", "");
        return false;
    }
    if (!open_target(reason)) {
        set_message(reason, "");
        return false;
    }
    char d[PSRE_COPY_PATH_MAX];
    normalize(dir, d);
    uint32_t parent, cluster;
    char clean[PSRE_FATW_NAME_MAX];
    psre_fatw_clean_name(name, clean);
    bool ok = psre_fatw_resolve_dir(d, &parent) && psre_fatw_mkdir(parent, clean, false, &cluster, 0);
    if (!ok) {
        set_message("New folder failed: ", psre_fatw_get_status()->error);
    }
    ok = psre_fatw_close() && ok;
    refresh_target();
    if (ok && created) {
        scopy(created, 128, clean);
    }
    return ok;
}

static psre_fatw_file_t save_file;
static bool save_open;

bool psre_copy_save_begin(const char *path, char saved_as[PSRE_COPY_PATH_MAX]) {
    char reason[96];
    st.message[0] = 0;
    if (saved_as) {
        saved_as[0] = 0;
    }
    if (save_open || !path || !path[0]) {
        set_message(save_open ? "A file is already being saved" : "No file name", "");
        return false;
    }
    if (psre_fs_claimed_by()) {
        set_message("The drives are in use (malware scan or paste)", "");
        return false;
    }
    if (!open_target(reason)) {
        set_message(reason, "");
        return false;
    }
    char dir[PSRE_COPY_PATH_MAX], name[PSRE_COPY_PATH_MAX], clean[PSRE_FATW_NAME_MAX],
        unique[PSRE_FATW_NAME_MAX];
    split(path, dir, name);
    psre_fatw_clean_name(name, clean);
    uint32_t parent;
    if (!clean[0] || !psre_fatw_resolve_dir(dir, &parent) || !psre_fatw_unique_name(parent, clean, unique) ||
        !psre_fatw_file_begin(&save_file, parent, unique)) {
        set_message("Cannot save: ", psre_fatw_get_status()->error[0] ? psre_fatw_get_status()->error
                                                                      : "the folder does not exist");
        (void)psre_fatw_close();
        refresh_target();
        return false;
    }
    if (!psre_fs_claim("copy")) {
        psre_fatw_file_abort(&save_file);
        (void)psre_fatw_close();
        set_message("The drives are in use", "");
        return false;
    }
    save_open = true;
    if (saved_as) {
        scopy(saved_as, PSRE_COPY_PATH_MAX, dir);
        if (slen(saved_as) > 1u) {
            sappend(saved_as, PSRE_COPY_PATH_MAX, "/");
        }
        sappend(saved_as, PSRE_COPY_PATH_MAX, unique);
    }
    return true;
}

bool psre_copy_save_write(const void *data, uint32_t length) {
    if (!save_open) {
        return false;
    }
    if (!length) {
        return true;
    }
    if (!psre_fatw_file_write(&save_file, data, length)) {
        set_message("Write failed: ", psre_fatw_get_status()->error);
        return false;
    }
    return true;
}

bool psre_copy_save_end(bool keep) {
    if (!save_open) {
        return false;
    }
    save_open = false;
    bool ok = true;
    if (keep) {
        ok = psre_fatw_file_end(&save_file);
        if (!ok) {
            set_message("Saving failed: ", psre_fatw_get_status()->error);
        }
    } else {
        psre_fatw_file_abort(&save_file);
    }
    ok = psre_fatw_close() && ok;
    refresh_target();
    psre_fs_release("copy");
    return ok && keep;
}

bool psre_copy_delete(const char *const *paths, uint32_t count, uint32_t *deleted) {
    char reason[96];
    if (deleted) {
        *deleted = 0;
    }
    st.message[0] = 0;
    if (!paths || !count) {
        return false;
    }
    if (!open_target(reason)) {
        set_message(reason, "");
        return false;
    }
    bool ok = true;
    for (uint32_t i = 0; i < count; ++i) {
        char dir[PSRE_COPY_PATH_MAX], name[PSRE_COPY_PATH_MAX];
        split(paths[i], dir, name);
        uint32_t parent;
        if (!name[0] || !psre_fatw_resolve_dir(dir, &parent) || !psre_fatw_delete(parent, name)) {
            set_message("Delete failed: ", psre_fatw_get_status()->error);
            ok = false;
            continue;
        }
        if (deleted) {
            ++*deleted;
        }
    }
    ok = psre_fatw_close() && ok;
    refresh_target();
    return ok;
}

/* ---- paste job ------------------------------------------------------------ */

static void finish(psre_copy_state_t final_state) {
    if (file_active) {
        psre_fatw_file_abort(&dst_file);
        file_active = false;
    }
    bool closed = psre_fatw_close();
    if (!closed && final_state == PSRE_COPY_DONE) {
        final_state = PSRE_COPY_FAILED;
        set_message("Could not finish writing the stick: ", psre_fatw_get_status()->error);
    }
    refresh_target();
    psre_fs_release(OWNER);
    phase = PH_IDLE;
    st.state = final_state;
    st.end_ticks = psre_pit_ticks();
    st.current[0] = 0;
    if (final_state == PSRE_COPY_DONE) {
        scopy(st.message, sizeof(st.message), "Pasted ");
        sappend_u64(st.message, sizeof(st.message), st.done_files);
        sappend(st.message, sizeof(st.message), st.done_files == 1u ? " file" : " files");
        if (st.folders) {
            sappend(st.message, sizeof(st.message), ", ");
            sappend_u64(st.message, sizeof(st.message), st.folders);
            sappend(st.message, sizeof(st.message), st.folders == 1u ? " folder" : " folders");
        }
        if (st.skipped) {
            sappend(st.message, sizeof(st.message), "; ");
            sappend_u64(st.message, sizeof(st.message), st.skipped);
            sappend(st.message, sizeof(st.message), " skipped (unreadable or over 4 GiB)");
        }
    }
    serial_write("[M076] ");
    serial_write(st.message);
    serial_write("\n");
}

static void fail_job(const char *what) {
    set_message(what, psre_fatw_get_status()->error);
    finish(PSRE_COPY_FAILED);
}

static bool push(uint64_t ref, uint32_t dst, const char *path) {
    if (frame_count >= MAX_FRAMES) {
        ++st.skipped;
        return false;
    }
    frames[frame_count].ref = ref;
    frames[frame_count].dst = dst;
    scopy(frames[frame_count].path, PSRE_COPY_PATH_MAX, path);
    ++frame_count;
    return true;
}

static bool inside(const char *path, const char *folder) {
    uint32_t n = slen(folder);
    for (uint32_t i = 0; i < n; ++i) {
        if (!path[i] || lower(path[i]) != lower(folder[i])) {
            return false;
        }
    }
    return path[n] == 0 || path[n] == '/';
}

bool psre_copy_paste(const char *dest_dir) {
    char reason[96];
    if (phase != PH_IDLE) {
        return false;
    }
    uint32_t changes = st.changes;
    for (uint32_t i = 0; i < sizeof(st); ++i) {
        ((uint8_t *)&st)[i] = 0;
    }
    st.changes = changes;
    if (!clip_count) {
        set_message("Nothing to paste: copy files first", "");
        st.state = PSRE_COPY_FAILED;
        return false;
    }
    if (psre_fs_claimed_by() && !psre_fs_claim(OWNER)) {
        set_message("Wait until the malware scan is finished", "");
        st.state = PSRE_COPY_FAILED;
        return false;
    }
    char dest[PSRE_COPY_PATH_MAX];
    normalize(dest_dir, dest);
    if (!open_target(reason)) {
        set_message(reason, "");
        st.state = PSRE_COPY_FAILED;
        return false;
    }
    if (!psre_fatw_resolve_dir(dest, &dest_cluster)) {
        (void)psre_fatw_close();
        set_message("Folder not found on the stick: ", dest);
        st.state = PSRE_COPY_FAILED;
        return false;
    }
    uint64_t src_lba = 0;
    bool src_usb = false;
    if (clip_volume < 0 || !psre_fs_volume_location((uint32_t)clip_volume, &src_lba, 0, &src_usb) ||
        src_lba != clip_lba || src_usb != clip_usb) {
        (void)psre_fatw_close();
        set_message("The drive the files were copied from is gone; copy them again", "");
        st.state = PSRE_COPY_FAILED;
        return false;
    }
    same_volume = clip_volume == target_volume;
    if (same_volume) {
        for (uint32_t i = 0; i < clip_count; ++i) {
            psre_fs_node_t n;
            if (resolve(clip[i], &n) && n.directory && inside(dest, clip[i])) {
                (void)psre_fatw_close();
                set_message("A folder cannot be pasted into itself", "");
                st.state = PSRE_COPY_FAILED;
                return false;
            }
        }
    }
    (void)psre_fs_claim(OWNER);
    switched = false;
    if (!same_volume) {
        if (!psre_fs_mount_scanned((uint32_t)clip_volume)) {
            (void)psre_fatw_close();
            refresh_target();
            psre_fs_release(OWNER);
            set_message("Could not open the drive the files were copied from", "");
            st.state = PSRE_COPY_FAILED;
            return false;
        }
        switched = true;
    }
    st.state = PSRE_COPY_COUNTING;
    st.start_ticks = psre_pit_ticks();
    phase = PH_COUNT;
    item_index = 0;
    frame_count = 0;
    entry_count = entry_index = 0;
    file_active = false;
    scopy(st.message, sizeof(st.message), "Preparing...");
    psre_copy_schedule();
    return true;
}

/* COUNTING: one item or one folder listing per call. */
static bool count_step(void) {
    if (frame_count) {
        --frame_count;
        uint64_t ref = frames[frame_count].ref;
        char path[PSRE_COPY_PATH_MAX];
        scopy(path, sizeof(path), frames[frame_count].path); /* the slot is reused by push() below */
        entry_count = 0;
        (void)psre_fs_list_ref(ref, list_cb, 0);
        for (uint32_t i = 0; i < entry_count; ++i) {
            if (entries[i].directory) {
                char p[PSRE_COPY_PATH_MAX];
                join(p, path, entries[i].name);
                (void)push(entries[i].ref, 0, p);
            } else {
                ++st.total_files;
                st.total_bytes += entries[i].size;
            }
        }
        entry_count = 0;
        return true;
    }
    if (item_index < clip_count) {
        psre_fs_node_t n;
        if (!resolve(clip[item_index], &n)) {
            ++st.skipped;
        } else if (n.directory) {
            (void)push(n.ref, 0, clip[item_index]);
        } else {
            ++st.total_files;
            st.total_bytes += n.size;
        }
        ++item_index;
        return true;
    }
    phase = PH_COPY;
    st.state = PSRE_COPY_COPYING;
    item_index = 0;
    frame_count = 0;
    return true;
}

static bool start_file(const psre_fs_node_t *n, uint32_t dst, const char *path) {
    scopy(st.current, sizeof(st.current), path);
    if (n->size > 0xFFFFFFFFull) {
        ++st.skipped;
        return true;
    }
    char name[PSRE_FATW_NAME_MAX];
    if (!psre_fatw_unique_name(dst, n->name, name)) {
        fail_job("Paste failed: ");
        return false;
    }
    char clean[PSRE_FATW_NAME_MAX];
    psre_fatw_clean_name(n->name, clean);
    if (!iequal(clean, name)) {
        ++st.renamed;
    }
    if (!psre_fs_open_ref(n->ref, n->size, &src_file)) {
        ++st.skipped;
        return true;
    }
    if (!psre_fatw_file_begin(&dst_file, dst, name)) {
        fail_job("Paste failed: ");
        return false;
    }
    file_size = n->size;
    file_active = true;
    return true;
}

static bool copy_chunk(void) {
    uint32_t got = 0;
    if (src_file.pos < file_size) {
        uint64_t left = file_size - src_file.pos;
        uint32_t want = left < CHUNK ? (uint32_t)left : CHUNK;
        if (!psre_fs_read(&src_file, chunk, want, &got)) {
            psre_fatw_file_abort(&dst_file); /* unreadable (encrypted, damaged): skip it */
            file_active = false;
            ++st.skipped;
            st.done_bytes += left;
            return true;
        }
    }
    if (got) {
        if (!psre_fatw_file_write(&dst_file, chunk, got)) {
            file_active = false;
            psre_fatw_file_abort(&dst_file);
            fail_job("Paste failed: ");
            return false;
        }
        st.done_bytes += got;
        return true;
    }
    file_active = false;
    if (!psre_fatw_file_end(&dst_file)) {
        fail_job("Paste failed: ");
        return false;
    }
    ++st.done_files;
    return true;
}

/* Makes the folder for source folder n inside dst and queues it. */
static bool start_folder(const psre_fs_node_t *n, uint32_t dst, const char *path, bool top) {
    char name[PSRE_FATW_NAME_MAX];
    bool merge = !(top && same_volume); /* pasting on the same stick: always a new " (2)" folder */
    if (merge) {
        psre_fatw_clean_name(n->name, name);
    } else if (!psre_fatw_unique_name(dst, n->name, name)) {
        fail_job("Paste failed: ");
        return false;
    }
    uint32_t cluster;
    bool existed = false;
    if (!psre_fatw_mkdir(dst, name, merge, &cluster, &existed)) {
        /* a file has that name: put the folder next to it as "name (2)" */
        if (!psre_fatw_unique_name(dst, n->name, name) || !psre_fatw_mkdir(dst, name, false, &cluster, 0)) {
            fail_job("Paste failed: ");
            return false;
        }
        ++st.renamed;
    }
    if (!existed) {
        ++st.folders;
    }
    (void)push(n->ref, cluster, path);
    return true;
}

/* COPYING: one chunk, one file start, one folder or one listing per call. */
static bool copy_step(void) {
    if (file_active) {
        return copy_chunk();
    }
    if (entry_index < entry_count) {
        const psre_fs_node_t *n = &entries[entry_index++];
        char p[PSRE_COPY_PATH_MAX];
        join(p, cur_path, n->name);
        return n->directory ? start_folder(n, cur_dst, p, false) : start_file(n, cur_dst, p);
    }
    if (frame_count) {
        --frame_count;
        entry_count = entry_index = 0;
        cur_dst = frames[frame_count].dst;
        scopy(cur_path, sizeof(cur_path), frames[frame_count].path);
        if (!psre_fs_list_ref(frames[frame_count].ref, list_cb, 0)) {
            ++st.skipped;
        }
        return true;
    }
    if (item_index < clip_count) {
        const char *path = clip[item_index++];
        psre_fs_node_t n;
        if (!resolve(path, &n)) {
            ++st.skipped;
            return true;
        }
        return n.directory ? start_folder(&n, dest_cluster, path, true) : start_file(&n, dest_cluster, path);
    }
    phase = PH_FINISH;
    return true;
}

bool psre_copy_step(uint32_t budget_ticks) {
    if (phase == PH_IDLE) {
        return false;
    }
    uint64_t start = psre_pit_ticks();
    for (uint32_t units = 0; units < 100000u; ++units) {
        if (phase == PH_COUNT) {
            (void)count_step();
        } else if (phase == PH_COPY) {
            if (!copy_step()) {
                return false; /* failed and finished */
            }
        } else if (phase == PH_FINISH) {
            finish(PSRE_COPY_DONE);
            return false;
        } else {
            return false;
        }
        if (psre_pit_ticks() - start >= budget_ticks) {
            break;
        }
    }
    return phase != PH_IDLE;
}

bool psre_copy_busy(void) {
    return phase != PH_IDLE;
}

void psre_copy_cancel(void) {
    if (phase != PH_IDLE) {
        scopy(st.message, sizeof(st.message), "Paste cancelled (files pasted so far are kept)");
        finish(PSRE_COPY_CANCELLED);
    }
}

const psre_copy_status_t *psre_copy_get_status(void) {
    return &st;
}

/* ---- terminal ------------------------------------------------------------- */

/* Next argument; "double quotes" allow spaces. */
static bool next_arg(const char **p, char *out, uint32_t cap) {
    while (**p == ' ') {
        ++*p;
    }
    if (!**p) {
        return false;
    }
    uint32_t n = 0;
    bool quoted = **p == '"';
    if (quoted) {
        ++*p;
    }
    while (**p && (quoted ? **p != '"' : **p != ' ') && n + 1u < cap) {
        out[n++] = *(*p)++;
    }
    if (quoted && **p == '"') {
        ++*p;
    }
    out[n] = 0;
    return true;
}

static void report(void) {
    serial_write("[M076] Clipboard: ");
    if (!clip_count) {
        serial_write("empty\n");
    } else {
        char d[3] = {clip_letter ? clip_letter : '?', ':', 0};
        serial_write(d);
        serial_write("\n");
        for (uint32_t i = 0; i < clip_count; ++i) {
            serial_write("  ");
            serial_write(clip[i]);
            serial_write("\n");
        }
    }
    char line[200] = "[M076] Paste: ";
    static const char *const names[] = {"idle", "counting", "copying", "done", "cancelled", "failed"};
    sappend(line, sizeof(line), names[st.state]);
    sappend(line, sizeof(line), ", ");
    sappend_u64(line, sizeof(line), st.done_files);
    sappend(line, sizeof(line), "/");
    sappend_u64(line, sizeof(line), st.total_files);
    sappend(line, sizeof(line), " files, ");
    sappend_u64(line, sizeof(line), st.done_bytes / 1024u);
    sappend(line, sizeof(line), "/");
    sappend_u64(line, sizeof(line), st.total_bytes / 1024u);
    sappend(line, sizeof(line), " KiB");
    serial_write(line);
    if (st.message[0]) {
        serial_write(" - ");
        serial_write(st.message);
    }
    serial_write("\n");
}

bool psre_copy_command(const char *cmd, const char *args) {
    const char *p = args ? args : "";
    char a[PSRE_COPY_PATH_MAX];
    if (iequal(cmd, "copy")) {
        static char list[PSRE_CLIP_MAX_ITEMS][PSRE_COPY_PATH_MAX];
        const char *ptrs[PSRE_CLIP_MAX_ITEMS];
        uint32_t n = 0;
        while (n < PSRE_CLIP_MAX_ITEMS && next_arg(&p, list[n], PSRE_COPY_PATH_MAX)) {
            ptrs[n] = list[n];
            ++n;
        }
        if (!n) {
            serial_write("usage: copy PATH [PATH...]   (files or folders of the open drive; then paste)\n");
        } else if (psre_clip_set(ptrs, n)) {
            report();
        } else {
            serial_write("[M076] Copy failed: a path was not found (or no drive is open).\n");
        }
        return true;
    }
    if (iequal(cmd, "paste")) {
        if (next_arg(&p, a, sizeof(a)) && iequal(a, "stop")) {
            psre_copy_cancel();
            return true;
        }
        if (iequal(a, "status")) {
            report();
            return true;
        }
        if (!psre_copy_paste(a[0] && !iequal(a, "stop") ? a : "/")) {
            serial_write("[M076] Paste not started: ");
            serial_write(st.message);
            serial_write("\n");
        } else {
            serial_write("[M076] Pasting in the background ('paste status', 'paste stop').\n");
        }
        return true;
    }
    if (iequal(cmd, "mkdir")) {
        char dir[PSRE_COPY_PATH_MAX], name[PSRE_COPY_PATH_MAX], made[128];
        if (!next_arg(&p, a, sizeof(a))) {
            serial_write("usage: mkdir PATH   (on a USB stick formatted FAT32)\n");
            return true;
        }
        split(a, dir, name);
        if (psre_copy_mkdir(dir, name, made)) {
            serial_write("[M076] Folder created: ");
            serial_write(made);
            serial_write("\n");
        } else {
            serial_write("[M076] ");
            serial_write(st.message);
            serial_write("\n");
        }
        return true;
    }
    if (iequal(cmd, "del")) {
        static char list[PSRE_CLIP_MAX_ITEMS][PSRE_COPY_PATH_MAX];
        const char *ptrs[PSRE_CLIP_MAX_ITEMS];
        uint32_t n = 0, done = 0;
        while (n < PSRE_CLIP_MAX_ITEMS && next_arg(&p, list[n], PSRE_COPY_PATH_MAX)) {
            ptrs[n] = list[n];
            ++n;
        }
        if (!n) {
            serial_write("usage: del PATH [PATH...]   (files or folders on a USB stick formatted FAT32)\n");
            return true;
        }
        bool ok = psre_copy_delete(ptrs, n, &done);
        serial_write("[M076] Deleted ");
        char num[24] = "";
        sappend_u64(num, sizeof(num), done);
        serial_write(num);
        serial_write(ok ? " item(s).\n" : " item(s). ");
        if (!ok) {
            serial_write(st.message);
            serial_write("\n");
        }
        return true;
    }
    if (iequal(cmd, "clip")) {
        if (next_arg(&p, a, sizeof(a)) && iequal(a, "clear")) {
            psre_clip_clear();
        }
        report();
        return true;
    }
    return false;
}
