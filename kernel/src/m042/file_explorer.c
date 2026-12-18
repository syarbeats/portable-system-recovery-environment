/* M042: File Explorer in the style of the Windows 11 File Explorer. See psre/m042/file_explorer.h. */
#include <psre/m042/file_explorer.h>
#include <psre/m003/pit.h>
#include <psre/m032/graphics.h>
#include <psre/m033/font.h>
#include <psre/m034/window.h>
#include <psre/m030/input.h>
#include <psre/m043/process.h>
#include <psre/m076/copy.h>
#include <psre/m006/fs.h>
#include <psre/serial.h>
#include <stddef.h>

/* ---- look
 * ---------------------------------------------------------------------------------------------------- */
#define RGB(r, g, b) ((psre_m032_color_t){(r), (g), (b)})
#define C_WINDOW     RGB(255, 255, 255)
#define C_CHROME     RGB(243, 243, 243) /* toolbar, command bar, status bar */
#define C_NAV        RGB(250, 250, 250)
#define C_LINE       RGB(229, 229, 229)
#define C_BORDER     RGB(204, 204, 204)
#define C_TEXT       RGB(28, 28, 28)
#define C_TEXT_2     RGB(96, 96, 96)
#define C_DISABLED   RGB(165, 165, 165)
#define C_HEADER     RGB(76, 76, 76)
#define C_ACCENT     RGB(0, 103, 192)
#define C_HOVER      RGB(229, 243, 255)
#define C_SELECT     RGB(204, 232, 255)
#define C_SELECT_BD  RGB(153, 209, 255)
#define C_NAV_SELECT RGB(229, 229, 229)
#define C_BUTTON_HOT RGB(229, 229, 229)

#define CLIENT_LEFT   2 /* M038 client area inside the window frame */
#define CLIENT_TOP    24
#define CHAR_W        9   /* 8 px glyph + 1 px spacing */
#define DOUBLE_CLICK  50u /* PIT ticks (100 Hz) */
#define SCROLLBAR_W   12
#define NAV_ITEMS_MAX (PSRE_FS_MAX_VOLUMES + 3u)
#define RAM_LIMIT     (128u * 1024u) /* M008 workspace and M009 queue pool */
#define QUEUE_FILES   16u

#define KEY_ENTER     0x28u
#define KEY_ESC       0x29u
#define KEY_BACKSPACE 0x2Au
#define KEY_F3        0x3Cu
#define KEY_F4        0x3Du
#define KEY_F5        0x3Eu
#define KEY_HOME      0x4Au
#define KEY_PGUP      0x4Bu
#define KEY_END       0x4Du
#define KEY_PGDN      0x4Eu
#define KEY_RIGHT     0x4Fu
#define KEY_LEFT      0x50u
#define KEY_DOWN      0x51u
#define KEY_UP        0x52u
#define KEY_F         0x09u
#define KEY_L         0x0Fu
#define KEY_D         0x07u
#define KEY_A         0x04u
#define KEY_C         0x06u
#define KEY_N         0x11u
#define KEY_V         0x19u
#define KEY_Y         0x1Cu
#define KEY_DELETE    0x4Cu
#define MOD_SHIFT     0x22u
#define MOD_CTRL      0x11u
#define MOD_ALT       0x44u

/* ---- state
 * --------------------------------------------------------------------------------------------------- */
typedef struct {
    psre_m042_view_t view;
    char path[PSRE_FS_MAX_PATH];
} place_t;

static psre_m042_status_t state;
static uint32_t container_generation;
static psre_m007_dir_entry_t entries[PSRE_M042_MAX_ITEMS];
static psre_m009_queue_entry_t queue_items[16];
static psre_fs_volume_info_t volumes[PSRE_FS_MAX_VOLUMES];
static uint16_t order[PSRE_M042_MAX_ITEMS]; /* visible list: indexes into entries/queue_items/volumes */
static uint16_t sort_tmp[PSRE_M042_MAX_ITEMS];
static place_t history[PSRE_M042_HISTORY];
static uint32_t history_len, history_pos;
static char address_text[PSRE_FS_MAX_PATH];
static char reselect_name[PSRE_FS_NAME_MAX]; /* after "Up": select the folder we came from */

static bool folder_already_loaded; /* go() has just read the folder: reload() must not read it again */
static uint64_t last_click_tick;
static uint32_t last_click_item = UINT32_MAX;
static bool scroll_drag;
static int32_t scroll_drag_offset;

/* Selection: a bit per item of entries[] (FILES view); state.selected_index is the focused item. */
static uint8_t marked[PSRE_M042_MAX_ITEMS / 8u];
static uint32_t anchor_index; /* start of a Shift+click range */
static uint32_t copy_changes_seen, devices_seen;
static bool name_fresh; /* the suggested "New folder" is still selected: typing replaces it */

typedef enum {
    MENU_NONE = 0,
    MENU_OPEN,
    MENU_STAGE,
    MENU_QUEUE_ADD,
    MENU_PROPERTIES,
    MENU_REFRESH,
    MENU_EXPORT,
    MENU_CLEAR,
    MENU_SORT_NAME,
    MENU_SORT_TYPE,
    MENU_SORT_SIZE,
    MENU_COPY,
    MENU_PASTE,
    MENU_NEW_FOLDER,
    MENU_DELETE
} menu_action_t;

static menu_action_t menu_items[10];
static uint32_t menu_count;
static int32_t menu_x, menu_y;

/* Breadcrumb segments in the address bar (computed for drawing and for clicks). */
#define CRUMBS_MAX 12u

typedef struct {
    int32_t x, w;
    char text[PSRE_FS_NAME_MAX];
    psre_m042_view_t view;
    uint32_t path_len; /* FILES: prefix of state.path this segment opens */
} crumb_t;

static crumb_t crumbs[CRUMBS_MAX];
static uint32_t crumb_count;

/* Navigation pane entries. */
typedef struct {
    int32_t y;
    uint8_t kind; /* 0 This PC, 1 volume, 2 queue */
    uint32_t volume;
} nav_item_t;

static nav_item_t nav_items[NAV_ITEMS_MAX];
static uint32_t nav_count;

/* Rendering origin (client area on screen). */
static int32_t ox, oy;

static const char *command_names[PSRE_M042_COMMANDS] = {"Open",        "Recover",    "Add to queue", "Export",
                                                        "Clear queue", "Properties", "New folder",   "Copy",
                                                        "Paste",       "Delete"};
/* left to right in the command bar: the file commands first, as in Windows */
static const uint8_t command_order[PSRE_M042_COMMANDS] = {6, 7, 8, 9, 0, 1, 2, 3, 4, 5};
#define FILE_COMMANDS 4u /* the first four in command_order; a separator follows them */

/* ---- small string helpers (no libc in the kernel)
 * ------------------------------------------------------------ */
static uint32_t slen(const char *s) {
    uint32_t n = 0;
    while (s && s[n]) {
        ++n;
    }
    return n;
}

static void scopy(char *d, const char *s, uint32_t cap) {
    uint32_t i = 0;
    if (!d || !cap) {
        return;
    }
    while (s && s[i] && i + 1u < cap) {
        d[i] = s[i];
        ++i;
    }
    d[i] = 0;
}

static void sappend(char *d, const char *s, uint32_t cap) {
    uint32_t n = slen(d);
    uint32_t i = 0;
    while (s && s[i] && n + 1u < cap) {
        d[n++] = s[i++];
    }
    d[n] = 0;
}

static char lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static int32_t compare_ci(const char *a, const char *b) {
    for (;; ++a, ++b) {
        char x = lower(*a), y = lower(*b);
        if (x != y || !x) {
            return (int32_t)(uint8_t)x - (int32_t)(uint8_t)y;
        }
    }
}

static bool contains_ci(const char *hay, const char *needle) {
    if (!needle || !*needle) {
        return true;
    }
    for (; *hay; ++hay) {
        uint32_t i = 0;
        while (needle[i] && hay[i] && lower(hay[i]) == lower(needle[i])) {
            ++i;
        }
        if (!needle[i]) {
            return true;
        }
    }
    return false;
}

static void append_u64(char *d, uint64_t v, bool grouped, uint32_t cap) {
    char t[32];
    uint32_t n = 0, digits = 0;
    do {
        if (grouped && digits && digits % 3u == 0) {
            t[n++] = ',';
        }
        t[n++] = (char)('0' + v % 10u);
        v /= 10u;
        ++digits;
    } while (v && n < sizeof(t) - 1u);
    char out[32];
    for (uint32_t i = 0; i < n; ++i) {
        out[i] = t[n - 1u - i];
    }
    out[n] = 0;
    sappend(d, out, cap);
}

/* Windows Explorer size column: whole KB, rounded up ("0 KB" for empty files). */
static void size_kb(uint64_t bytes, char *out, uint32_t cap) {
    out[0] = 0;
    append_u64(out, (bytes + 1023u) / 1024u, true, cap);
    sappend(out, " KB", cap);
}

/* Status-bar sizes: "500 bytes", "1.5 KB", "3.2 MB", "1.1 GB". */
static void size_human(uint64_t bytes, char *out, uint32_t cap) {
    out[0] = 0;
    static const char *units[] = {"KB", "MB", "GB", "TB"};
    if (bytes < 1024u) {
        append_u64(out, bytes, true, cap);
        sappend(out, bytes == 1u ? " byte" : " bytes", cap);
        return;
    }
    uint64_t tenths = bytes * 10u / 1024u;
    uint32_t u = 0;
    while (tenths >= 10240u && u < 3u) {
        tenths /= 1024u;
        ++u;
    }
    append_u64(out, tenths / 10u, true, cap);
    if (tenths < 1000u) {
        char frac[3] = {'.', (char)('0' + tenths % 10u), 0};
        sappend(out, frac, cap);
    }
    sappend(out, " ", cap);
    sappend(out, units[u], cap);
}

/* ---- item model
 * ---------------------------------------------------------------------------------------------- */
static const char *extension(const char *name) {
    const char *dot = 0;
    for (const char *p = name; *p; ++p) {
        if (*p == '.') {
            dot = p;
        }
    }
    return (dot && dot != name && dot[1]) ? dot + 1 : 0;
}

/* Windows-style type names for common extensions; others become "XYZ File". */
static void type_name(const char *name, bool directory, char *out, uint32_t cap) {
    if (directory) {
        scopy(out, "File folder", cap);
        return;
    }
    static const char *known[][2] = {
        {"txt", "Text Document"},
        {"log", "Text Document"},
        {"jpg", "JPEG image"},
        {"jpeg", "JPEG image"},
        {"png", "PNG image"},
        {"gif", "GIF image"},
        {"bmp", "Bitmap image"},
        {"pdf", "PDF Document"},
        {"doc", "Word 97-2003 Document"},
        {"docx", "Microsoft Word Document"},
        {"xlsx", "Microsoft Excel Worksheet"},
        {"pptx", "Microsoft PowerPoint Presentation"},
        {"zip", "Compressed (zipped) Folder"},
        {"exe", "Application"},
        {"dll", "Application extension"},
        {"sys", "System file"},
        {"ini", "Configuration settings"},
        {"htm", "HTML Document"},
        {"html", "HTML Document"},
        {"mp3", "MP3 audio"},
        {"mp4", "MP4 video"},
        {"iso", "Disc Image File"},
        {"cfg", "CFG File"},
    };
    const char *ext = extension(name);
    if (!ext) {
        scopy(out, "File", cap);
        return;
    }
    for (uint32_t i = 0; i < sizeof(known) / sizeof(known[0]); ++i) {
        if (compare_ci(ext, known[i][0]) == 0) {
            scopy(out, known[i][1], cap);
            return;
        }
    }
    out[0] = 0;
    uint32_t n = 0;
    for (; ext[n] && n < 8u && n + 1u < cap; ++n) {
        out[n] = (ext[n] >= 'a' && ext[n] <= 'z') ? (char)(ext[n] - 32) : ext[n];
    }
    out[n] = 0;
    sappend(out, " File", cap);
}

static void volume_name(const psre_fs_volume_info_t *v, char *out, uint32_t cap) {
    out[0] = 0;
    if (v->efi_system) {
        sappend(out, "EFI System Partition", cap);
    } else if (v->recovery) {
        sappend(out, v->label[0] ? v->label : "Recovery", cap);
    } else if (v->label[0]) {
        sappend(out, v->label, cap);
    } else {
        sappend(out, v->usb ? "USB Drive" : "Local Disk", cap);
    }
    if (v->letter) {
        char l[6] = {' ', '(', v->letter, ':', ')', 0};
        sappend(out, l, cap);
    }
}

static const psre_fs_volume_info_t *mounted_volume(void) {
    for (uint32_t i = 0; i < state.volume_count && i < PSRE_FS_MAX_VOLUMES; ++i) {
        if (volumes[i].mounted) {
            return &volumes[i];
        }
    }
    return 0;
}

static bool item_is_dir(uint32_t raw) {
    if (state.view == PSRE_M042_FILES) {
        return (entries[raw].attributes & 0x10u) != 0;
    }
    return state.view == PSRE_M042_THIS_PC;
}

static const char *item_name(uint32_t raw, char *buf, uint32_t cap) {
    if (state.view == PSRE_M042_FILES) {
        return entries[raw].name;
    }
    if (state.view == PSRE_M042_QUEUE) {
        return queue_items[raw].path;
    }
    volume_name(&volumes[raw], buf, cap);
    return buf;
}

static uint64_t item_size(uint32_t raw) {
    if (state.view == PSRE_M042_FILES) {
        return entries[raw].size;
    }
    if (state.view == PSRE_M042_QUEUE) {
        return queue_items[raw].size;
    }
    return volumes[raw].sectors * 512u;
}

static void item_type(uint32_t raw, char *out, uint32_t cap) {
    if (state.view == PSRE_M042_FILES) {
        type_name(entries[raw].name, item_is_dir(raw), out, cap);
    } else if (state.view == PSRE_M042_QUEUE) {
        static const char hex[] = "0123456789ABCDEF";
        scopy(out, "CRC32 ", cap);
        char h[9];
        for (int i = 0; i < 8; ++i) {
            h[i] = hex[(queue_items[raw].crc32 >> (28 - 4 * i)) & 15u];
        }
        h[8] = 0;
        sappend(out, h, cap);
    } else {
        scopy(out, volumes[raw].fs == 2u ? "NTFS volume" : "FAT32 volume", cap);
    }
}

bool psre_m042_get_item(uint32_t index, psre_m042_item_t *out) {
    if (!state.initialized || !out || index >= state.item_count) {
        return false;
    }
    uint32_t raw = order[index];
    char buf[PSRE_FS_MAX_PATH];
    scopy(out->name, item_name(raw, buf, sizeof buf), sizeof out->name);
    item_type(raw, out->type, sizeof out->type);
    out->size = item_size(raw);
    out->directory = item_is_dir(raw);
    return true;
}

/* Folders first, then by the sort column; names break ties. Drives: by letter (C:, D:, ...), then the rest.
 */
static int32_t compare_items(uint32_t a, uint32_t b) {
    if (state.view == PSRE_M042_THIS_PC && state.sort_column == PSRE_M042_SORT_NAME) {
        char la = volumes[a].letter ? volumes[a].letter : '~',
             lb = volumes[b].letter ? volumes[b].letter : '~';
        if (la != lb) {
            return state.sort_descending ? (int32_t)lb - la : (int32_t)la - lb;
        }
    }
    if (state.view == PSRE_M042_FILES) {
        bool da = item_is_dir(a), db = item_is_dir(b);
        if (da != db) {
            return da ? -1 : 1;
        }
    }
    char ba[PSRE_FS_MAX_PATH], bb[PSRE_FS_MAX_PATH];
    int32_t r = 0;
    if (state.sort_column == PSRE_M042_SORT_TYPE) {
        char ta[48], tb[48];
        item_type(a, ta, sizeof ta);
        item_type(b, tb, sizeof tb);
        r = compare_ci(ta, tb);
    } else if (state.sort_column == PSRE_M042_SORT_SIZE) {
        uint64_t sa = item_size(a), sb = item_size(b);
        r = sa < sb ? -1 : (sa > sb ? 1 : 0);
    }
    if (r == 0) {
        r = compare_ci(item_name(a, ba, sizeof ba), item_name(b, bb, sizeof bb));
    }
    return state.sort_descending ? -r : r;
}

static uint32_t raw_count(void) {
    if (state.view == PSRE_M042_FILES) {
        return state.directory_count;
    }
    if (state.view == PSRE_M042_QUEUE) {
        return state.queue_count < 16u ? state.queue_count : 16u;
    }
    return state.volume_count < PSRE_FS_MAX_VOLUMES ? state.volume_count : PSRE_FS_MAX_VOLUMES;
}

/* Bottom-up merge sort (stable, O(n log n)): folders with thousands of files sort quickly. */
static void sort_order(uint32_t n) {
    uint16_t *src = order, *dst = sort_tmp;
    for (uint32_t width = 1; width < n; width *= 2u) {
        for (uint32_t lo = 0; lo < n; lo += 2u * width) {
            uint32_t mid = lo + width < n ? lo + width : n;
            uint32_t hi = lo + 2u * width < n ? lo + 2u * width : n;
            uint32_t a = lo, b = mid, k = lo;
            while (a < mid && b < hi) {
                dst[k++] = compare_items(src[a], src[b]) <= 0 ? src[a++] : src[b++];
            }
            while (a < mid) {
                dst[k++] = src[a++];
            }
            while (b < hi) {
                dst[k++] = src[b++];
            }
        }
        uint16_t *t = src;
        src = dst;
        dst = t;
    }
    if (src != order) {
        for (uint32_t k = 0; k < n; ++k) {
            order[k] = src[k];
        }
    }
}

/* Builds the visible list: filter by the search text, then sort. */
static void rebuild_list(void) {
    uint32_t n = 0;
    char buf[PSRE_FS_MAX_PATH];
    for (uint32_t i = 0; i < raw_count(); ++i) {
        if (contains_ci(item_name(i, buf, sizeof buf), state.filter)) {
            order[n++] = (uint16_t)i;
        }
    }
    sort_order(n);
    state.item_count = n;
    if (state.selected_valid && state.selected_index >= n) {
        state.selected_valid = false;
    }
}

/* ---- selection
 * In the folder view several items can be selected (marked[]); elsewhere the focused item is the selection.
 */
static bool is_marked(uint32_t raw) {
    return raw < PSRE_M042_MAX_ITEMS && ((marked[raw >> 3] >> (raw & 7u)) & 1u) != 0;
}

static void set_mark(uint32_t raw, bool on) {
    if (raw >= PSRE_M042_MAX_ITEMS) {
        return;
    }
    if (on) {
        marked[raw >> 3] = (uint8_t)(marked[raw >> 3] | (1u << (raw & 7u)));
    } else {
        marked[raw >> 3] = (uint8_t)(marked[raw >> 3] & ~(1u << (raw & 7u)));
    }
}

static void clear_marks(void) {
    for (uint32_t i = 0; i < sizeof marked; ++i) {
        marked[i] = 0;
    }
}

/* Selected items of the visible list, counted again (marks of items hidden by a search do not count). */
static void count_selected(void) {
    if (state.view != PSRE_M042_FILES) {
        state.selected_count = state.selected_valid ? 1u : 0u;
        return;
    }
    uint32_t n = 0;
    for (uint32_t i = 0; i < state.item_count; ++i) {
        n += is_marked(order[i]) ? 1u : 0u;
    }
    state.selected_count = n;
}

bool psre_m042_is_selected(uint32_t index) {
    if (!state.initialized || index >= state.item_count) {
        return false;
    }
    if (state.view == PSRE_M042_FILES) {
        return is_marked(order[index]);
    }
    return state.selected_valid && state.selected_index == index;
}

/* ---- status bar text
 * ----------------------------------------------------------------------------------------- */
static void set_notice(const char *text) {
    scopy(state.notice, text, sizeof state.notice);
}

static void update_status_text(void) {
    char *s = state.status_text;
    uint32_t cap = sizeof state.status_text;
    s[0] = 0;
    if (state.notice[0]) { /* the latest message comes first so it is never cut off */
        sappend(s, state.notice, cap);
        sappend(s, "  |  ", cap);
    }
    append_u64(s, state.item_count, true, cap);
    sappend(s, state.item_count == 1u ? " item" : " items", cap);
    if (state.filter[0]) {
        sappend(s, " (search results)", cap);
    } else if (state.view == PSRE_M042_FILES && state.directory_total > state.directory_count) {
        sappend(s, " (first ", cap);
        append_u64(s, state.directory_count, true, cap);
        sappend(s, " of ", cap);
        append_u64(s, state.directory_total, true, cap);
        sappend(s, ")", cap);
    }
    count_selected();
    if (state.selected_count > 1u) {
        sappend(s, "  |  ", cap);
        append_u64(s, state.selected_count, true, cap);
        sappend(s, " items selected", cap);
        uint64_t bytes = 0;
        bool any_file = false;
        for (uint32_t i = 0; i < state.item_count; ++i) {
            if (is_marked(order[i]) && !item_is_dir(order[i])) {
                bytes += item_size(order[i]);
                any_file = true;
            }
        }
        if (any_file) {
            char size[32];
            size_human(bytes, size, sizeof size);
            sappend(s, "  ", cap);
            sappend(s, size, cap);
        }
    } else if (state.selected_valid) {
        sappend(s, "  |  1 item selected", cap);
        uint32_t raw = order[state.selected_index];
        if (!item_is_dir(raw) || state.view == PSRE_M042_THIS_PC) {
            char size[32];
            size_human(item_size(raw), size, sizeof size);
            sappend(s, "  ", cap);
            sappend(s, size, cap);
            if (state.view == PSRE_M042_FILES && item_size(raw) > RAM_LIMIT) {
                sappend(s, " (over the 128 KB RAM limit)", cap);
            }
        }
    }
}

/* ---- loading
 * ------------------------------------------------------------------------------------------------- */
static void load_queue(void) {
    uint32_t count = 0, used = 0;
    (void)psre_m009_queue_get_info(&count, &used);
    state.queue_count = count;
    state.queue_bytes = used;
    for (uint32_t i = 0; i < count && i < 16u; ++i) {
        if (!psre_m009_queue_get_entry(i, &queue_items[i])) {
            queue_items[i].path[0] = 0;
            queue_items[i].size = 0;
            queue_items[i].crc32 = 0;
        }
    }
}

static void load_volumes(void) {
    state.volume_count = psre_fs_scan_volumes(volumes, PSRE_FS_MAX_VOLUMES);
}

/* Reads the folder at path into entries[]. */
static bool load_folder(const char *path) {
    uint32_t count = 0, total = 0;
    if (!psre_m007_read_dir(path, entries, PSRE_M042_MAX_ITEMS, &count, &total)) {
        return false;
    }
    state.directory_count = count;
    state.directory_total = total;
    return true;
}

static void ensure_visible(void) {
    if (!state.selected_valid || !state.visible_rows) {
        return;
    }
    uint32_t row = state.selected_index;
    if (state.view == PSRE_M042_THIS_PC) {
        return; /* the drive tiles always fit */
    }
    if (row < state.scroll) {
        state.scroll = row;
    } else if (row >= state.scroll + state.visible_rows) {
        state.scroll = row - state.visible_rows + 1u;
    }
}

static void clamp_scroll(void) {
    uint32_t rows = state.visible_rows ? state.visible_rows : 1u;
    uint32_t max = state.item_count > rows ? state.item_count - rows : 0u;
    if (state.view == PSRE_M042_THIS_PC) {
        max = 0;
    }
    if (state.scroll > max) {
        state.scroll = max;
    }
}

/* Reloads the current place; keeps the selection when the same item is still there. */
static bool reload(void) {
    if (psre_copy_busy()) {
        return false; /* the paste has another drive open: nothing is read until it is done */
    }
    bool ok = true;
    state.mounted = psre_fat32_is_mounted();
    load_queue();
    load_volumes();
    if (state.view == PSRE_M042_FILES) {
        if (!state.mounted) {
            state.view = PSRE_M042_THIS_PC;
            state.directory_count = state.directory_total = 0;
        } else if (!folder_already_loaded && !load_folder(state.path)) {
            state.directory_count = state.directory_total = 0;
            ++state.errors;
            set_notice("This location could not be read.");
            ok = false;
        }
    }
    rebuild_list();
    if (reselect_name[0]) {
        char buf[PSRE_FS_MAX_PATH];
        for (uint32_t i = 0; i < state.item_count; ++i) {
            if (compare_ci(item_name(order[i], buf, sizeof buf), reselect_name) == 0) {
                state.selected_valid = true;
                state.selected_index = i;
                break;
            }
        }
        reselect_name[0] = 0;
    }
    clear_marks(); /* the folder was read again: marks would point at other entries */
    if (state.selected_valid && state.view == PSRE_M042_FILES) {
        set_mark(order[state.selected_index], true);
    }
    clamp_scroll();
    ensure_visible();
    update_status_text();
    ++state.refreshes;
    return ok;
}

static void request_render(void) {
    (void)psre_m034_render();
}

/* ---- navigation
 * ---------------------------------------------------------------------------------------------- */
static void push_history(void) {
    if (history_len && history[history_pos].view == state.view &&
        compare_ci(history[history_pos].path, state.path) == 0) {
        return;
    }
    if (history_len) {
        history_len = history_pos + 1u; /* a new place drops the "forward" part */
    }
    if (history_len == PSRE_M042_HISTORY) {
        for (uint32_t i = 1; i < PSRE_M042_HISTORY; ++i) {
            history[i - 1u].view = history[i].view;
            scopy(history[i - 1u].path, history[i].path, PSRE_FS_MAX_PATH);
        }
        --history_len;
    }
    history[history_len].view = state.view;
    scopy(history[history_len].path, state.path, PSRE_FS_MAX_PATH);
    history_pos = history_len++;
}

/* Goes to a place. FILES paths are validated first: on failure the explorer stays where it was. */
static bool go(psre_m042_view_t view, const char *path, bool record) {
    if (psre_copy_busy()) {
        set_notice("Wait until the paste has finished (or cancel it).");
        update_status_text();
        return false;
    }
    if (view == PSRE_M042_FILES) {
        if (!psre_fat32_is_mounted()) {
            set_notice("No drive is open. Choose one under This PC.");
            ++state.errors;
            update_status_text();
            return false;
        }
        if (!path || path[0] != '/' || slen(path) >= PSRE_FS_MAX_PATH) {
            set_notice("Paths start with / (for example /Documents).");
            ++state.errors;
            update_status_text();
            return false;
        }
        if (!load_folder(path)) {
            ++state.errors;
            char msg[sizeof state.notice];
            scopy(msg, "Cannot open ", sizeof msg);
            sappend(msg, path, sizeof msg);
            sappend(msg, ": location not found.", sizeof msg);
            if (state.view == PSRE_M042_FILES) {
                (void)load_folder(state.path); /* restore the folder that is still shown */
            }
            set_notice(msg);
            update_status_text();
            return false;
        }
        scopy(state.path, path, sizeof state.path);
    }
    state.view = view;
    state.filter[0] = 0;
    state.search_focused = false;
    state.editing_address = false;
    state.menu_open = false;
    state.selected_valid = false;
    state.naming_folder = false;
    state.confirm_delete = false;
    clear_marks();
    state.scroll = 0;
    state.notice[0] = 0;
    if (record) {
        push_history();
    }
    folder_already_loaded = view == PSRE_M042_FILES;
    bool ok = reload();
    folder_already_loaded = false;
    return ok;
}

bool psre_m042_set_path(const char *path) {
    return state.initialized && go(PSRE_M042_FILES, path, true);
}

bool psre_m042_set_view(psre_m042_view_t view) {
    if (!state.initialized || view > PSRE_M042_THIS_PC) {
        return false;
    }
    if (view == PSRE_M042_FILES) {
        return go(view, state.path[0] ? state.path : "/", true);
    }
    return go(view, 0, true);
}

static bool go_history(uint32_t pos) {
    if (pos >= history_len) {
        return false;
    }
    uint32_t saved = history_pos;
    history_pos = pos;
    if (!go(history[pos].view, history[pos].path, false)) {
        history_pos = saved;
        return false;
    }
    return true;
}

bool psre_m042_back(void) {
    return state.initialized && history_pos > 0 && go_history(history_pos - 1u);
}

bool psre_m042_forward(void) {
    return state.initialized && history_pos + 1u < history_len && go_history(history_pos + 1u);
}

bool psre_m042_up(void) {
    if (!state.initialized) {
        return false;
    }
    if (state.view != PSRE_M042_FILES) {
        return state.view == PSRE_M042_QUEUE ? go(PSRE_M042_THIS_PC, 0, true) : false;
    }
    uint32_t n = slen(state.path);
    if (n <= 1u) {
        /* the drive's root: up goes to This PC with the drive selected */
        const psre_fs_volume_info_t *v = mounted_volume();
        if (v) {
            volume_name(v, reselect_name, sizeof reselect_name);
        }
        return go(PSRE_M042_THIS_PC, 0, true);
    }
    char parent[PSRE_FS_MAX_PATH];
    scopy(parent, state.path, sizeof parent);
    while (n > 1u && parent[n - 1u] == '/') {
        parent[--n] = 0;
    }
    uint32_t cut = n;
    while (cut > 0 && parent[cut - 1u] != '/') {
        --cut;
    }
    scopy(reselect_name, parent + cut, sizeof reselect_name);
    parent[cut > 1u ? cut - 1u : 1u] = 0;
    return go(PSRE_M042_FILES, parent, true);
}

bool psre_m042_refresh(void) {
    if (!state.initialized) {
        return false;
    }
    state.notice[0] = 0;
    bool ok = reload();
    request_render();
    return ok;
}

bool psre_m042_select(uint32_t index) {
    if (!state.initialized || index >= state.item_count) {
        return false;
    }
    state.selected_valid = true;
    state.selected_index = index;
    anchor_index = index;
    clear_marks();
    if (state.view == PSRE_M042_FILES) {
        set_mark(order[index], true);
    }
    state.notice[0] = 0; /* a new selection replaces the last message */
    ensure_visible();
    update_status_text();
    return true;
}

bool psre_m042_select_toggle(uint32_t index) {
    if (!state.initialized || index >= state.item_count) {
        return false;
    }
    if (state.view != PSRE_M042_FILES) {
        return psre_m042_select(index);
    }
    set_mark(order[index], !is_marked(order[index]));
    state.selected_valid = true;
    state.selected_index = index;
    anchor_index = index;
    state.notice[0] = 0;
    ensure_visible();
    update_status_text();
    return true;
}

bool psre_m042_select_range(uint32_t index) {
    if (!state.initialized || index >= state.item_count) {
        return false;
    }
    if (state.view != PSRE_M042_FILES || !state.selected_valid || anchor_index >= state.item_count) {
        return psre_m042_select(index);
    }
    clear_marks();
    uint32_t a = anchor_index < index ? anchor_index : index;
    uint32_t b = anchor_index < index ? index : anchor_index;
    for (uint32_t i = a; i <= b; ++i) {
        set_mark(order[i], true);
    }
    state.selected_index = index; /* the anchor stays where it was */
    state.notice[0] = 0;
    ensure_visible();
    update_status_text();
    return true;
}

bool psre_m042_select_all(void) {
    if (!state.initialized || state.view != PSRE_M042_FILES || !state.item_count) {
        return false;
    }
    for (uint32_t i = 0; i < state.item_count; ++i) {
        set_mark(order[i], true);
    }
    if (!state.selected_valid) {
        state.selected_valid = true;
        state.selected_index = 0;
        anchor_index = 0;
    }
    update_status_text();
    return true;
}

bool psre_m042_sort(psre_m042_sort_t column, bool descending) {
    if (!state.initialized || column > PSRE_M042_SORT_SIZE) {
        return false;
    }
    uint32_t keep = state.selected_valid ? order[state.selected_index] : UINT32_MAX;
    state.sort_column = column;
    state.sort_descending = descending;
    rebuild_list();
    if (keep != UINT32_MAX) {
        for (uint32_t i = 0; i < state.item_count; ++i) {
            if (order[i] == keep) {
                state.selected_valid = true;
                state.selected_index = i;
            }
        }
    }
    ensure_visible();
    update_status_text();
    return true;
}

bool psre_m042_set_filter(const char *text) {
    if (!state.initialized) {
        return false;
    }
    scopy(state.filter, text ? text : "", sizeof state.filter);
    state.notice[0] = 0;
    state.selected_valid = false;
    clear_marks();
    state.scroll = 0;
    rebuild_list();
    update_status_text();
    return true;
}

/* ---- commands
 * ------------------------------------------------------------------------------------------------ */
static bool selected_file_path(char out[PSRE_FS_MAX_PATH]) {
    if (state.view != PSRE_M042_FILES || !state.selected_valid) {
        return false;
    }
    uint32_t raw = order[state.selected_index];
    if (item_is_dir(raw)) {
        return false;
    }
    scopy(out, state.path, PSRE_FS_MAX_PATH);
    if (slen(out) > 1u) {
        sappend(out, "/", PSRE_FS_MAX_PATH);
    }
    sappend(out, entries[raw].name, PSRE_FS_MAX_PATH);
    return slen(out) + 1u < PSRE_FS_MAX_PATH;
}

/* ---- copy, paste, new folder, delete (M076)
 * --------------------------------------------------------------------------- */
static char sel_paths[PSRE_CLIP_MAX_ITEMS][PSRE_FS_MAX_PATH];
static const char *sel_ptrs[PSRE_CLIP_MAX_ITEMS];

static bool item_path(uint32_t raw, char out[PSRE_FS_MAX_PATH]) {
    scopy(out, state.path, PSRE_FS_MAX_PATH);
    if (slen(out) > 1u) {
        sappend(out, "/", PSRE_FS_MAX_PATH);
    }
    sappend(out, entries[raw].name, PSRE_FS_MAX_PATH);
    return slen(out) + 1u < PSRE_FS_MAX_PATH;
}

/* Paths of the selected items into sel_ptrs; UINT32_MAX if more than the clipboard holds. */
static uint32_t collect_selected(void) {
    if (state.view != PSRE_M042_FILES) {
        return 0;
    }
    uint32_t n = 0;
    for (uint32_t i = 0; i < state.item_count; ++i) {
        if (!is_marked(order[i])) {
            continue;
        }
        if (n == PSRE_CLIP_MAX_ITEMS) {
            return UINT32_MAX;
        }
        if (!item_path(order[i], sel_paths[n])) {
            continue;
        }
        sel_ptrs[n] = sel_paths[n];
        ++n;
    }
    return n;
}

static bool target_ok(void) {
    char reason[96];
    return state.view == PSRE_M042_FILES && !psre_copy_busy() && psre_copy_target_ok(reason);
}

static void notice_now(const char *text) {
    set_notice(text);
    update_status_text();
}

static void items_text(uint32_t n, char *out, uint32_t cap) {
    out[0] = 0;
    append_u64(out, n, true, cap);
    sappend(out, n == 1u ? " item" : " items", cap);
}

bool psre_m042_copy_selected(void) {
    if (!state.initialized) {
        return false;
    }
    uint32_t n = collect_selected();
    if (n == 0u) {
        notice_now("Select files or folders first.");
        return false;
    }
    if (n == UINT32_MAX) {
        notice_now("Copy takes up to 64 items at a time - copy the folder that holds them instead.");
        return false;
    }
    if (!psre_clip_set(sel_ptrs, n)) {
        ++state.errors;
        notice_now("Could not copy: an item was not found.");
        return false;
    }
    ++state.copy_operations;
    char msg[sizeof state.notice];
    items_text(n, msg, sizeof msg);
    sappend(msg, " copied", sizeof msg);
    const psre_fs_volume_info_t *v = mounted_volume();
    if (v && v->letter) {
        char from[12] = " from C:";
        from[6] = v->letter;
        sappend(msg, from, sizeof msg);
    }
    sappend(msg, target_ok() ? ". Paste with Ctrl+V." : ". Open a USB stick (FAT32) and choose Paste.",
            sizeof msg);
    notice_now(msg);
    return true;
}

bool psre_m042_paste(void) {
    if (!state.initialized) {
        return false;
    }
    char reason[96];
    if (!psre_clip_count()) {
        notice_now("Nothing to paste: select files or folders and choose Copy first.");
        return false;
    }
    if (state.view != PSRE_M042_FILES) {
        notice_now("Open a folder on a USB stick (FAT32) to paste into.");
        return false;
    }
    if (psre_copy_busy()) {
        notice_now("A paste is already running.");
        return false;
    }
    if (!psre_copy_target_ok(reason)) {
        notice_now(reason);
        return false;
    }
    if (!psre_copy_paste(state.path)) {
        ++state.errors;
        notice_now(psre_copy_get_status()->message);
        return false;
    }
    ++state.paste_operations;
    state.pasting = true;
    state.menu_open = false;
    state.naming_folder = false;
    state.confirm_delete = false;
    notice_now("Pasting...");
    return true;
}

bool psre_m042_new_folder(const char *name) {
    state.naming_folder = false;
    if (!state.initialized || !name || !name[0]) {
        return false;
    }
    if (!target_ok()) {
        char reason[96];
        notice_now(psre_copy_busy() || !psre_copy_target_ok(reason)
                       ? (psre_copy_busy() ? "A paste is running." : reason)
                       : "Open a folder first.");
        return false;
    }
    char made[128];
    if (!psre_copy_mkdir(state.path, name, made)) {
        ++state.errors;
        notice_now(psre_copy_get_status()->message);
        return false;
    }
    ++state.folders_created;
    copy_changes_seen = psre_copy_get_status()->changes;
    devices_seen = psre_fs_devices_generation();
    scopy(reselect_name, made, sizeof reselect_name);
    (void)reload();
    char msg[sizeof state.notice] = "New folder: ";
    sappend(msg, made, sizeof msg);
    notice_now(msg);
    return true;
}

bool psre_m042_delete_selected(void) {
    state.confirm_delete = false;
    if (!state.initialized) {
        return false;
    }
    uint32_t n = collect_selected();
    if (n == 0u || n == UINT32_MAX) {
        notice_now(n ? "Delete takes up to 64 items at a time." : "Select files or folders first.");
        return false;
    }
    if (!target_ok()) {
        char reason[96];
        notice_now(psre_copy_target_ok(reason) ? "A paste is running." : reason);
        return false;
    }
    uint32_t deleted = 0;
    bool ok = psre_copy_delete(sel_ptrs, n, &deleted);
    copy_changes_seen = psre_copy_get_status()->changes;
    state.selected_valid = false;
    (void)reload();
    char msg[sizeof state.notice];
    if (ok) {
        ++state.delete_operations;
        scopy(msg, "Deleted ", sizeof msg);
        char items[24];
        items_text(deleted, items, sizeof items);
        sappend(msg, items, sizeof msg);
        sappend(msg, ".", sizeof msg);
    } else {
        ++state.errors;
        scopy(msg, psre_copy_get_status()->message, sizeof msg);
    }
    notice_now(msg);
    return ok;
}

/* After a paste (or a change made from the terminal): read the folder again and show the result. A USB
   stick plugged in or pulled out shows up here too. */
static void sync_copy(void) {
    if (!state.initialized || psre_copy_busy()) {
        return;
    }
    uint32_t devices = psre_fs_devices_generation();
    if (devices != devices_seen) {
        devices_seen = devices;
        state.naming_folder = state.confirm_delete = false;
        if (state.view == PSRE_M042_FILES && !psre_fat32_is_mounted()) {
            (void)go(PSRE_M042_THIS_PC, 0, true);
            notice_now("The USB drive was removed.");
        } else if (state.view == PSRE_M042_THIS_PC) {
            (void)reload();
        } else {
            load_volumes(); /* the navigation pane lists the drives */
        }
    }
    const psre_copy_status_t *cs = psre_copy_get_status();
    bool finished = state.pasting;
    if (cs->changes == copy_changes_seen && !finished) {
        return;
    }
    copy_changes_seen = cs->changes;
    state.pasting = false;
    (void)reload();
    if (finished) {
        notice_now(cs->message);
    }
}

/* True (and a message) if another job holds the drives, so another drive must not be opened now. */
static bool drives_in_use(uint32_t raw) {
    const char *owner = psre_fs_claimed_by();
    if (!owner || volumes[raw].mounted) {
        return false;
    }
    ++state.errors;
    notice_now(owner[0] == 's' ? "The malware scan is using the drives. Try again when it has finished."
                               : "A paste is using the drives. Wait until it has finished.");
    return true;
}

bool psre_m042_command_enabled(psre_m042_command_t c) {
    if (!state.initialized) {
        return false;
    }
    char path[PSRE_FS_MAX_PATH];
    switch (c) {
        case PSRE_M042_CMD_NEW_FOLDER:
            return target_ok();
        case PSRE_M042_CMD_COPY:
            return state.view == PSRE_M042_FILES && state.selected_count > 0u && !psre_copy_busy();
        case PSRE_M042_CMD_PASTE:
            return psre_clip_count() > 0u && target_ok();
        case PSRE_M042_CMD_DELETE:
            return state.selected_count > 0u && target_ok();
        case PSRE_M042_CMD_OPEN: /* these work on one item: off while several are selected */
            return state.selected_valid && state.view != PSRE_M042_QUEUE && state.selected_count <= 1u &&
                   item_is_dir(order[state.selected_index]);
        case PSRE_M042_CMD_STAGE: /* the RAM copy holds one file of up to 128 KB */
            return selected_file_path(path) && state.selected_count <= 1u &&
                   entries[order[state.selected_index]].size <= RAM_LIMIT;
        case PSRE_M042_CMD_QUEUE_ADD: /* the queue holds 16 files in a 128 KB pool */
            return selected_file_path(path) && state.selected_count <= 1u &&
                   state.queue_count < QUEUE_FILES &&
                   entries[order[state.selected_index]].size <= RAM_LIMIT - state.queue_bytes;
        case PSRE_M042_CMD_QUEUE_EXPORT:
        case PSRE_M042_CMD_QUEUE_CLEAR:
            return state.queue_count > 0;
        case PSRE_M042_CMD_PROPERTIES:
            return state.selected_valid;
        default:
            return false;
    }
}

static void show_properties(void) {
    if (!state.selected_valid) {
        return;
    }
    uint32_t raw = order[state.selected_index];
    char msg[sizeof state.notice], buf[PSRE_FS_MAX_PATH], type[48], size[32];
    scopy(msg, item_name(raw, buf, sizeof buf), sizeof msg);
    item_type(raw, type, sizeof type);
    sappend(msg, ": ", sizeof msg);
    sappend(msg, type, sizeof msg);
    if (state.view == PSRE_M042_THIS_PC) {
        size_human(item_size(raw), size, sizeof size);
        sappend(msg, ", ", sizeof msg);
        sappend(msg, size, sizeof msg);
        sappend(msg, volumes[raw].mounted ? ", open" : "", sizeof msg);
    } else if (!item_is_dir(raw)) {
        sappend(msg, ", ", sizeof msg);
        size[0] = 0;
        append_u64(size, item_size(raw), true, sizeof size);
        sappend(msg, size, sizeof msg);
        sappend(msg, " bytes", sizeof msg);
    }
    if (state.view == PSRE_M042_FILES) {
        uint8_t a = entries[raw].attributes;
        if (a & 0x01u) {
            sappend(msg, ", read-only", sizeof msg);
        }
        if (a & 0x02u) {
            sappend(msg, ", hidden", sizeof msg);
        }
        if (a & 0x04u) {
            sappend(msg, ", system", sizeof msg);
        }
    }
    set_notice(msg);
    update_status_text();
}

/* Mounts the selected drive (This PC) and opens its root folder. */
static bool open_volume(uint32_t raw) {
    if (psre_copy_busy() || drives_in_use(raw)) {
        return false;
    }
    if (!volumes[raw].mounted && !psre_fs_mount_scanned(raw)) {
        ++state.errors;
        set_notice("The drive could not be opened (see the serial log).");
        update_status_text();
        return false;
    }
    load_volumes();
    return go(PSRE_M042_FILES, "/", true);
}

bool psre_m042_open_selected(void) {
    if (!state.initialized || !state.selected_valid) {
        return false;
    }
    uint32_t raw = order[state.selected_index];
    if (state.view == PSRE_M042_THIS_PC) {
        return open_volume(raw);
    }
    if (state.view != PSRE_M042_FILES) {
        return false;
    }
    if (!item_is_dir(raw)) {
        show_properties();
        sappend(state.notice, " - use Recover or Add to queue", sizeof state.notice);
        update_status_text();
        return false;
    }
    char next[PSRE_FS_MAX_PATH];
    scopy(next, state.path, sizeof next);
    if (slen(next) > 1u) {
        sappend(next, "/", sizeof next);
    }
    sappend(next, entries[raw].name, sizeof next);
    return go(PSRE_M042_FILES, next, true);
}

bool psre_m042_stage_selected(void) {
    char path[PSRE_FS_MAX_PATH];
    if (!state.initialized || !selected_file_path(path)) {
        set_notice("Select a file first.");
        update_status_text();
        return false;
    }
    bool ok = psre_m043_start_stage(path);
    if (ok) {
        ++state.stage_operations;
        set_notice("Copying to RAM in the background (M043 job started).");
    } else {
        ++state.errors;
        set_notice("The RAM copy could not start; see the serial log.");
    }
    update_status_text();
    return ok;
}

bool psre_m042_queue_selected(void) {
    char path[PSRE_FS_MAX_PATH];
    if (!state.initialized || !selected_file_path(path)) {
        set_notice("Select a file first.");
        update_status_text();
        return false;
    }
    bool ok = psre_m009_queue_add(path);
    if (ok) {
        ++state.queue_operations;
    } else {
        ++state.errors;
    }
    load_queue();
    set_notice(ok ? "Added to the recovery queue."
                  : "Could not add to the queue (full, too big, or unreadable).");
    update_status_text();
    return ok;
}

bool psre_m042_run_command(psre_m042_command_t c) {
    if (!psre_m042_command_enabled(c)) {
        return false;
    }
    bool ok = true;
    switch (c) {
        case PSRE_M042_CMD_OPEN:
            ok = psre_m042_open_selected();
            break;
        case PSRE_M042_CMD_STAGE:
            ok = psre_m042_stage_selected();
            break;
        case PSRE_M042_CMD_QUEUE_ADD:
            ok = psre_m042_queue_selected();
            break;
        case PSRE_M042_CMD_QUEUE_EXPORT:
            ok = psre_m009_queue_export();
            set_notice(ok ? "Queue exported over the serial port (HEX)." : "Queue export failed.");
            update_status_text();
            break;
        case PSRE_M042_CMD_QUEUE_CLEAR:
            psre_m009_queue_clear();
            ok = reload();
            set_notice("Recovery queue cleared.");
            update_status_text();
            break;
        case PSRE_M042_CMD_PROPERTIES:
            show_properties();
            break;
        case PSRE_M042_CMD_NEW_FOLDER:
            state.naming_folder = true;
            state.confirm_delete = false;
            state.menu_open = false;
            state.editing_address = state.search_focused = false;
            scopy(state.new_folder_name, "New folder", sizeof state.new_folder_name);
            name_fresh = true;
            notice_now("Type a name for the new folder: Enter creates it, Esc cancels.");
            break;
        case PSRE_M042_CMD_COPY:
            ok = psre_m042_copy_selected();
            break;
        case PSRE_M042_CMD_PASTE:
            ok = psre_m042_paste();
            break;
        case PSRE_M042_CMD_DELETE:
            state.confirm_delete = true; /* asks first; psre_m042_delete_selected() deletes */
            state.naming_folder = false;
            state.menu_open = false;
            break;
        default:
            ok = false;
    }
    return ok;
}

/* ---- layout
 * -------------------------------------------------------------------------------------------------- */
static int32_t line_height(void) {
    int32_t h = (int32_t)psre_m033_ui_line_height();
    return h < 8 ? 8 : h;
}

static int32_t text_width(const char *s) {
    uint32_t n = slen(s);
    return n ? (int32_t)n * CHAR_W - 1 : 0;
}

static void compute_layout(int32_t cw, int32_t ch, psre_m042_layout_t *L) {
    int32_t line = line_height();
    int32_t row = line + 8 < 20 ? 20 : line + 8;
    int32_t tb_h = row + 14;
    int32_t btn = tb_h - 10;
    L->row_height = row;
    L->nav_item_height = row + 2;
    L->toolbar = (psre_m042_rect_t){0, 0, cw, tb_h};
    L->back = (psre_m042_rect_t){6, 5, btn, btn};
    L->forward = (psre_m042_rect_t){6 + btn + 2, 5, btn, btn};
    L->up = (psre_m042_rect_t){6 + 2 * (btn + 2), 5, btn, btn};
    L->refresh = (psre_m042_rect_t){6 + 3 * (btn + 2), 5, btn, btn};
    int32_t search_w = cw >= 820 ? 230 : (cw >= 620 ? 170 : 0);
    int32_t ax = L->refresh.x + btn + 8;
    int32_t aw = cw - ax - 8 - (search_w ? search_w + 8 : 0);
    L->address = (psre_m042_rect_t){ax, 5, aw > 40 ? aw : 40, btn};
    L->search = (psre_m042_rect_t){cw - 8 - search_w, 5, search_w, search_w ? btn : 0};
    int32_t cmd_h = row + 12;
    L->command_bar = (psre_m042_rect_t){0, tb_h, cw, cmd_h};
    /* commands: icon + label. When the labels do not all fit, they go one by one in label_drop order
       (Copy, Paste and Delete first, as in Windows 11, whose icons say enough). */
    static const uint8_t label_drop[PSRE_M042_COMMANDS] = {7, 8, 9, 5, 4, 3, 2, 1, 0, 6};
    for (uint32_t drop = 0; drop <= PSRE_M042_COMMANDS; ++drop) {
        for (uint32_t i = 0; i < PSRE_M042_COMMANDS; ++i) {
            L->command_label[i] = true;
        }
        for (uint32_t k = 0; k < drop; ++k) {
            L->command_label[label_drop[k]] = false;
        }
        int32_t total = 8 + 9;
        for (uint32_t i = 0; i < PSRE_M042_COMMANDS; ++i) {
            total += (L->command_label[i] ? 16 + 6 + text_width(command_names[i]) + 18 : 32) + 4;
        }
        if (total <= cw) {
            break;
        }
    }
    L->command_labels = L->command_label[PSRE_M042_CMD_OPEN];
    int32_t x = 8;
    for (uint32_t k = 0; k < PSRE_M042_COMMANDS; ++k) {
        uint32_t i = command_order[k];
        int32_t w = L->command_label[i] ? 16 + 6 + text_width(command_names[i]) + 18 : 32;
        L->commands[i] = (psre_m042_rect_t){x, tb_h + 5, w, cmd_h - 10};
        x += w + 4 + (k + 1u == FILE_COMMANDS ? 9 : 0); /* room for the separator */
    }
    int32_t body_y = tb_h + cmd_h + 1;
    int32_t status_h = row + 4;
    int32_t body_h = ch - body_y - status_h;
    if (body_h < row * 2) {
        body_h = row * 2;
    }
    int32_t nav_w = cw >= 760 ? 210 : (cw >= 560 ? 160 : 0);
    L->nav = (psre_m042_rect_t){0, body_y, nav_w, body_h};
    int32_t lx = nav_w ? nav_w + 1 : 0;
    L->list = (psre_m042_rect_t){lx, body_y, cw - lx, body_h};
    L->header = (psre_m042_rect_t){lx, body_y, cw - lx, row + 4};
    L->rows = (psre_m042_rect_t){lx, body_y + row + 4, cw - lx, body_h - row - 4};
    L->visible_rows = L->rows.h > 0 ? (uint32_t)(L->rows.h / row) : 0u;
    if (!L->visible_rows) {
        L->visible_rows = 1;
    }
    L->scrollbar = (psre_m042_rect_t){cw - SCROLLBAR_W, L->rows.y, SCROLLBAR_W, L->rows.h};
    /* Details columns keep fixed widths side by side, like Windows: Name (up to 480 px), Type, Size. */
    int32_t usable = L->list.w - SCROLLBAR_W;
    int32_t size_w = 110;
    int32_t type_w = usable >= 560 ? 220 : (usable >= 400 ? 150 : 0);
    int32_t name_w = usable - type_w - size_w;
    if (name_w > 480) {
        name_w = 480;
    }
    L->column_type_x = lx + name_w;
    L->column_size_x = L->column_type_x + type_w;
    L->column_end_x = L->column_size_x + size_w;
    L->status = (psre_m042_rect_t){0, ch - status_h, cw, status_h};
    /* the delete confirmation and the paste progress: a panel in the middle of the file list */
    int32_t dw = L->list.w - 40 < 460 ? L->list.w - 40 : 460;
    int32_t dh = 4 * line + 3 * row + 26;
    L->dialog = (psre_m042_rect_t){L->list.x + (L->list.w - dw) / 2, L->rows.y + 16, dw, dh};
    if (L->dialog.y + dh > L->list.y + L->list.h) {
        L->dialog.y = L->list.y + 4;
    }
    int32_t bw = 96, bh = row + 6;
    int32_t by = L->dialog.y + dh - bh - 12;
    L->dialog_cancel = (psre_m042_rect_t){L->dialog.x + dw - bw - 14, by, bw, bh};
    L->dialog_ok = (psre_m042_rect_t){L->dialog_cancel.x - bw - 10, by, bw, bh};
    /* new-folder name: an edit box in the first row of the list */
    L->name_box =
        (psre_m042_rect_t){L->rows.x + 28, L->rows.y + 1, L->column_type_x - L->rows.x - 34, row - 2};
}

static bool alive(psre_m034_window_info_t *wi, int32_t *cw, int32_t *ch) {
    psre_m038_container_info_t ci;
    if (!state.initialized || !psre_m038_get_container(state.container, &ci) || !ci.used ||
        ci.generation != container_generation) {
        return false;
    }
    if (!psre_m034_get_window(ci.window, wi) || !wi->visible) {
        return false;
    }
    return psre_m038_get_client_size(state.container, cw, ch);
}

bool psre_m042_get_layout(psre_m042_layout_t *out) {
    psre_m034_window_info_t wi;
    int32_t cw, ch;
    if (!out || !alive(&wi, &cw, &ch)) {
        return false;
    }
    compute_layout(cw, ch, out);
    return true;
}

bool psre_m042_relayout(void) {
    psre_m042_layout_t L;
    if (!psre_m042_get_layout(&L)) {
        return false;
    }
    state.visible_rows = L.visible_rows;
    clamp_scroll();
    ensure_visible();
    return true;
}

bool psre_m042_preferred_window_size(uint32_t screen_w, uint32_t screen_h, int32_t avail_h, int32_t *w,
                                     int32_t *h) {
    if (!w || !h || screen_w < 100u || screen_h < 100u) {
        return false;
    }
    int32_t ww = (int32_t)(screen_w * 80u / 100u);
    if (ww < 640) {
        ww = 640;
    }
    if (ww > 1180) {
        ww = 1180;
    }
    if (ww > (int32_t)screen_w - 40) {
        ww = (int32_t)screen_w - 40;
    }
    int32_t wh = avail_h * 78 / 100;
    if (wh < 360) {
        wh = 360;
    }
    if (wh > avail_h) {
        wh = avail_h;
    }
    if (ww < 96) {
        ww = 96;
    }
    if (wh < 64) {
        wh = 64;
    }
    *w = ww;
    *h = wh;
    return true;
}

/* Breadcrumbs: This PC > drive > folder > folder; leading folders collapse into "..." when too long. */
static void build_crumbs(const psre_m042_layout_t *L) {
    crumb_count = 0;
    crumb_t all[CRUMBS_MAX];
    uint32_t n = 0;
    all[n].view = PSRE_M042_THIS_PC;
    all[n].path_len = 0;
    scopy(all[n++].text, "This PC", PSRE_FS_NAME_MAX);
    if (state.view == PSRE_M042_QUEUE) {
        all[0].view = PSRE_M042_QUEUE;
        scopy(all[0].text, "Recovery queue", PSRE_FS_NAME_MAX);
    } else if (state.view == PSRE_M042_FILES) {
        const psre_fs_volume_info_t *v = mounted_volume();
        all[n].view = PSRE_M042_FILES;
        all[n].path_len = 1;
        if (v) {
            volume_name(v, all[n].text, PSRE_FS_NAME_MAX);
        } else {
            scopy(all[n].text, "Mounted volume", PSRE_FS_NAME_MAX);
        }
        ++n;
        const char *p = state.path;
        uint32_t i = 0;
        while (p[i] && n < CRUMBS_MAX) {
            while (p[i] == '/') {
                ++i;
            }
            if (!p[i]) {
                break;
            }
            uint32_t start = i;
            while (p[i] && p[i] != '/') {
                ++i;
            }
            uint32_t len = i - start;
            if (len >= PSRE_FS_NAME_MAX) {
                len = PSRE_FS_NAME_MAX - 1u;
            }
            for (uint32_t k = 0; k < len; ++k) {
                all[n].text[k] = p[start + k];
            }
            all[n].text[len] = 0;
            all[n].view = PSRE_M042_FILES;
            all[n].path_len = i;
            ++n;
        }
    }
    int32_t avail = L->address.w - 32 - 8;
    uint32_t first = 1;
    for (;;) {
        int32_t total = 0;
        for (uint32_t k = 0; k < n; ++k) {
            if (k == 0 || k >= first) {
                total += text_width(all[k].text) + 8 + 20;
            }
        }
        if (first > 1) {
            total += text_width("...") + 8 + 20;
        }
        if (total <= avail || first + 1u >= n) {
            break;
        }
        ++first;
    }
    int32_t x = L->address.x + 28;
    for (uint32_t k = 0; k < n && crumb_count < CRUMBS_MAX; ++k) {
        if (k > 0 && k < first) {
            if (k == 1) {
                crumb_t *c = &crumbs[crumb_count++];
                scopy(c->text, "...", PSRE_FS_NAME_MAX);
                c->view = all[first - 1u].view;
                c->path_len = all[first - 1u].path_len;
                c->x = x;
                c->w = text_width("...") + 8;
                x += c->w + 20;
            }
            continue;
        }
        crumb_t *c = &crumbs[crumb_count++];
        scopy(c->text, all[k].text, PSRE_FS_NAME_MAX);
        c->view = all[k].view;
        c->path_len = all[k].path_len;
        c->x = x;
        c->w = text_width(c->text) + 8;
        int32_t limit = L->address.x + L->address.w - 6;
        if (c->x + c->w > limit) {
            c->w = limit - c->x;
        }
        x += c->w + 20;
    }
}

static void build_nav(const psre_m042_layout_t *L) {
    nav_count = 0;
    if (!L->nav.w) {
        return;
    }
    int32_t y = L->nav.y + 6;
    nav_items[nav_count++] = (nav_item_t){y, 0, 0};
    y += L->nav_item_height;
    /* drives in letter order (C:, D:, ...), then the ones without a letter, like the This PC tiles */
    uint32_t n = state.volume_count < PSRE_FS_MAX_VOLUMES ? state.volume_count : PSRE_FS_MAX_VOLUMES;
    for (char want = 'C'; want <= '~' && nav_count < NAV_ITEMS_MAX - 1u; ++want) {
        for (uint32_t i = 0; i < n && nav_count < NAV_ITEMS_MAX - 1u; ++i) {
            char letter = volumes[i].letter ? volumes[i].letter : '~';
            if (letter == want) {
                nav_items[nav_count++] = (nav_item_t){y, 1, i};
                y += L->nav_item_height;
            }
        }
        if (want == 'Z') {
            want = '~' - 1; /* skip to the letterless drives */
        }
    }
    y += 8;
    nav_items[nav_count++] = (nav_item_t){y, 2, 0};
}

/* This PC tiles. */
static void tile_rect(const psre_m042_layout_t *L, uint32_t i, psre_m042_rect_t *r) {
    int32_t line = line_height();
    int32_t tile_w = 270, tile_h = 2 * line + 22;
    int32_t avail = L->list.w - 24;
    if (tile_w > avail) {
        tile_w = avail;
    }
    int32_t cols = (avail + 10) / (tile_w + 10);
    if (cols < 1) {
        cols = 1;
    }
    int32_t top = L->list.y + line + 22;
    r->x = L->list.x + 12 + (int32_t)(i % (uint32_t)cols) * (tile_w + 10);
    r->y = top + (int32_t)(i / (uint32_t)cols) * (tile_h + 10);
    r->w = tile_w;
    r->h = tile_h;
}

/* ---- drawing
 * ------------------------------------------------------------------------------------------------- */
static void fill(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t c) {
    if (w > 0 && h > 0) {
        (void)psre_m032_fill_rect(ox + x, oy + y, w, h, c);
    }
}

static void frame(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t c) {
    if (w > 1 && h > 1) {
        (void)psre_m032_draw_rect(ox + x, oy + y, w, h, c);
    }
}

static void tri(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t x2, int32_t y2, psre_m032_color_t c) {
    (void)psre_m032_fill_triangle(ox + x0, oy + y0, ox + x1, oy + y1, ox + x2, oy + y2, c);
}

/* One line of text, cut with "..." to fit width (text never wraps). */
static void text(const char *s, int32_t x, int32_t y, int32_t width, psre_m032_color_t c) {
    if (width < CHAR_W || !s) {
        return;
    }
    char buf[PSRE_FS_MAX_PATH + 4];
    uint32_t max = (uint32_t)((width + 1) / CHAR_W);
    uint32_t n = slen(s);
    if (n <= max) {
        scopy(buf, s, sizeof buf);
    } else if (max >= 4u) {
        scopy(buf, s, max - 2u);
        sappend(buf, "...", sizeof buf);
    } else {
        scopy(buf, s, max + 1u);
    }
    psre_m033_text_style_t st = {.x = ox + x,
                                 .y = oy + y,
                                 .width = (uint32_t)width,
                                 .height = (uint32_t)line_height(),
                                 .spacing = 1,
                                 .font = PSRE_M033_FONT_8X8,
                                 .foreground = c,
                                 .opaque_background = false};
    (void)psre_m033_draw_string(buf, &st);
}

static void icon_folder(int32_t x, int32_t y) {
    fill(x + 1, y + 2, 6, 3, RGB(222, 166, 44));
    fill(x + 1, y + 4, 14, 10, RGB(234, 182, 64));
    fill(x + 1, y + 6, 14, 8, RGB(255, 207, 90));
}

static void icon_file(int32_t x, int32_t y, const char *name) {
    psre_m032_color_t band = RGB(150, 150, 150);
    const char *ext = name ? extension(name) : 0;
    if (ext) {
        if (!compare_ci(ext, "jpg") || !compare_ci(ext, "jpeg") || !compare_ci(ext, "png") ||
            !compare_ci(ext, "gif") || !compare_ci(ext, "bmp")) {
            band = RGB(46, 160, 90);
        } else if (!compare_ci(ext, "doc") || !compare_ci(ext, "docx")) {
            band = RGB(43, 87, 154);
        } else if (!compare_ci(ext, "pdf")) {
            band = RGB(200, 40, 40);
        } else if (!compare_ci(ext, "exe") || !compare_ci(ext, "dll") || !compare_ci(ext, "sys")) {
            band = RGB(90, 90, 160);
        } else if (!compare_ci(ext, "zip")) {
            band = RGB(220, 170, 40);
        }
    }
    fill(x + 3, y + 1, 10, 14, C_WINDOW);
    frame(x + 3, y + 1, 10, 14, RGB(140, 140, 140));
    fill(x + 9, y + 1, 4, 4, RGB(215, 215, 215));
    fill(x + 5, y + 6, 6, 1, RGB(170, 170, 170));
    fill(x + 5, y + 8, 6, 1, RGB(170, 170, 170));
    fill(x + 4, y + 11, 8, 3, band);
}

static void icon_drive(int32_t x, int32_t y, int32_t scale, bool usb, bool open) {
    if (usb) {
        fill(x + 4 * scale, y + 3 * scale, 8 * scale, 12 * scale, RGB(70, 70, 80));
        fill(x + 6 * scale, y, 4 * scale, 4 * scale, RGB(185, 185, 190));
        fill(x + 7 * scale, y + 10 * scale, 2 * scale, 2 * scale,
             open ? RGB(60, 200, 90) : RGB(120, 120, 120));
        return;
    }
    fill(x, y + 5 * scale, 16 * scale, 8 * scale, RGB(208, 208, 214));
    frame(x, y + 5 * scale, 16 * scale, 8 * scale, RGB(120, 120, 132));
    fill(x + 2 * scale, y + 8 * scale, 8 * scale, 2 * scale, RGB(95, 95, 105));
    fill(x + 12 * scale, y + 8 * scale, 2 * scale, 2 * scale, open ? RGB(40, 190, 80) : RGB(150, 150, 150));
}

static void icon_pc(int32_t x, int32_t y) {
    fill(x + 1, y + 2, 14, 9, RGB(40, 110, 200));
    frame(x + 1, y + 2, 14, 9, RGB(30, 60, 110));
    fill(x + 6, y + 11, 4, 2, RGB(100, 100, 110));
    fill(x + 4, y + 13, 8, 1, RGB(100, 100, 110));
}

static void icon_queue(int32_t x, int32_t y) {
    psre_m032_color_t g = RGB(16, 124, 16);
    fill(x + 7, y + 1, 2, 7, g);
    tri(x + 3, y + 7, x + 12, y + 7, x + 8, y + 11, g);
    fill(x + 2, y + 12, 12, 2, g);
    fill(x + 2, y + 10, 2, 3, g);
    fill(x + 12, y + 10, 2, 3, g);
}

static void icon_command(uint32_t i, int32_t x, int32_t y, bool enabled) {
    psre_m032_color_t c = enabled ? C_ACCENT : C_DISABLED;
    switch (i) {
        case PSRE_M042_CMD_OPEN:
            if (enabled) {
                icon_folder(x, y);
            } else {
                fill(x + 1, y + 4, 14, 10, C_DISABLED);
            }
            break;
        case PSRE_M042_CMD_STAGE: /* memory chip */
            fill(x + 3, y + 3, 10, 10, c);
            for (int k = 0; k < 3; ++k) {
                fill(x + 1, y + 4 + 3 * k, 2, 1, c);
                fill(x + 13, y + 4 + 3 * k, 2, 1, c);
            }
            fill(x + 6, y + 6, 4, 4, C_WINDOW);
            break;
        case PSRE_M042_CMD_QUEUE_ADD: /* plus */
            fill(x + 7, y + 2, 2, 12, enabled ? RGB(16, 124, 16) : C_DISABLED);
            fill(x + 2, y + 7, 12, 2, enabled ? RGB(16, 124, 16) : C_DISABLED);
            break;
        case PSRE_M042_CMD_QUEUE_EXPORT: /* arrow out of a tray */
            fill(x + 7, y + 4, 2, 7, c);
            tri(x + 3, y + 5, x + 12, y + 5, x + 8, y + 1, c);
            fill(x + 2, y + 12, 12, 2, c);
            break;
        case PSRE_M042_CMD_QUEUE_CLEAR: /* X */
            for (int k = 0; k < 10; ++k) {
                fill(x + 3 + k, y + 3 + k, 2, 2, enabled ? RGB(196, 43, 28) : C_DISABLED);
                fill(x + 12 - k, y + 3 + k, 2, 2, enabled ? RGB(196, 43, 28) : C_DISABLED);
            }
            break;
        case PSRE_M042_CMD_NEW_FOLDER: /* folder with a plus */
            if (enabled) {
                icon_folder(x, y);
            } else {
                fill(x + 1, y + 4, 14, 10, C_DISABLED);
            }
            fill(x + 10, y + 1, 2, 6, enabled ? RGB(16, 124, 16) : C_DISABLED);
            fill(x + 8, y + 3, 6, 2, enabled ? RGB(16, 124, 16) : C_DISABLED);
            break;
        case PSRE_M042_CMD_COPY: /* two sheets */
            frame(x + 2, y + 1, 9, 11, c);
            fill(x + 5, y + 4, 9, 11, C_CHROME);
            frame(x + 5, y + 4, 9, 11, c);
            break;
        case PSRE_M042_CMD_PASTE: /* clipboard */
            frame(x + 2, y + 2, 12, 13, c);
            fill(x + 5, y + 1, 6, 3, c);
            fill(x + 5, y + 7, 6, 1, c);
            fill(x + 5, y + 10, 6, 1, c);
            break;
        case PSRE_M042_CMD_DELETE: /* waste bin */
            fill(x + 2, y + 3, 12, 2, c);
            fill(x + 6, y + 1, 4, 2, c);
            frame(x + 3, y + 5, 10, 10, c);
            fill(x + 6, y + 7, 1, 6, c);
            fill(x + 9, y + 7, 1, 6, c);
            break;
        default: /* properties: "i" in a circle */
            (void)psre_m032_draw_circle(ox + x + 8, oy + y + 8, 6, c);
            fill(x + 7, y + 4, 2, 2, c);
            fill(x + 7, y + 7, 2, 5, c);
            break;
    }
}

static bool point_in(const psre_m042_rect_t *r, int32_t x, int32_t y) {
    return x >= r->x && y >= r->y && x < r->x + r->w && y < r->y + r->h;
}

static void draw_button_glyph(uint32_t which, const psre_m042_rect_t *r, bool enabled, bool hot) {
    if (hot && enabled) {
        fill(r->x, r->y, r->w, r->h, C_BUTTON_HOT);
    }
    psre_m032_color_t c = enabled ? C_TEXT : C_DISABLED;
    int32_t cx = r->x + r->w / 2, cy = r->y + r->h / 2;
    switch (which) {
        case 0: /* back */
            tri(cx - 6, cy, cx - 1, cy - 5, cx - 1, cy + 5, c);
            fill(cx - 1, cy - 1, 7, 3, c);
            break;
        case 1: /* forward */
            tri(cx + 6, cy, cx + 1, cy - 5, cx + 1, cy + 5, c);
            fill(cx - 6, cy - 1, 7, 3, c);
            break;
        case 2: /* up */
            tri(cx, cy - 6, cx - 5, cy - 1, cx + 5, cy - 1, c);
            fill(cx - 1, cy - 1, 3, 7, c);
            break;
        default: /* refresh */
            (void)psre_m032_draw_circle(ox + cx, oy + cy, 6, c);
            (void)psre_m032_draw_circle(ox + cx, oy + cy, 5, c);
            fill(cx + 1, cy - 7, 7, 6, hot ? C_BUTTON_HOT : C_CHROME);
            tri(cx + 1, cy - 9, cx + 1, cy - 2, cx + 6, cy - 6, c);
            break;
    }
}

static void draw_toolbar(const psre_m042_layout_t *L, int32_t mx, int32_t my) {
    fill(0, 0, L->toolbar.w, L->toolbar.h + L->command_bar.h, C_CHROME);
    draw_button_glyph(0, &L->back, history_pos > 0, point_in(&L->back, mx, my));
    draw_button_glyph(1, &L->forward, history_pos + 1u < history_len, point_in(&L->forward, mx, my));
    draw_button_glyph(2, &L->up, state.view != PSRE_M042_THIS_PC, point_in(&L->up, mx, my));
    draw_button_glyph(3, &L->refresh, true, point_in(&L->refresh, mx, my));
    const psre_m042_rect_t *a = &L->address;
    int32_t line = line_height();
    int32_t ty = a->y + (a->h - line) / 2 + 1;
    fill(a->x, a->y, a->w, a->h, C_WINDOW);
    frame(a->x, a->y, a->w, a->h, state.editing_address ? C_ACCENT : C_BORDER);
    if (state.editing_address) {
        fill(a->x, a->y + a->h - 2, a->w, 2, C_ACCENT);
        int32_t avail = a->w - 16;
        const char *shown = address_text;
        while (text_width(shown) + CHAR_W > avail && *shown) {
            ++shown; /* keep the end (and the caret) visible */
        }
        text(shown, a->x + 8, ty, avail, C_TEXT);
        fill(a->x + 8 + text_width(shown) + 2, a->y + 5, 1, a->h - 10, C_TEXT);
    } else {
        if (state.view == PSRE_M042_QUEUE) {
            icon_queue(a->x + 6, a->y + (a->h - 16) / 2);
        } else {
            icon_pc(a->x + 6, a->y + (a->h - 16) / 2);
        }
        build_crumbs(L);
        for (uint32_t k = 0; k < crumb_count; ++k) {
            const crumb_t *c = &crumbs[k];
            psre_m042_rect_t hit = {c->x, a->y + 2, c->w, a->h - 4};
            if (point_in(&hit, mx, my)) {
                fill(hit.x, hit.y, hit.w, hit.h, C_BUTTON_HOT);
            }
            text(c->text, c->x + 4, ty, c->w - 4, C_TEXT);
            if (k + 1u < crumb_count) {
                int32_t sx = c->x + c->w + 6, sy = a->y + a->h / 2;
                tri(sx, sy - 4, sx, sy + 4, sx + 4, sy, C_TEXT_2);
            }
        }
    }
    if (L->search.w) {
        const psre_m042_rect_t *s = &L->search;
        fill(s->x, s->y, s->w, s->h, C_WINDOW);
        frame(s->x, s->y, s->w, s->h, state.search_focused ? C_ACCENT : C_BORDER);
        if (state.search_focused) {
            fill(s->x, s->y + s->h - 2, s->w, 2, C_ACCENT);
        }
        int32_t gx = s->x + s->w - 18, gy = s->y + s->h / 2 - 2;
        (void)psre_m032_draw_circle(ox + gx, oy + gy, 4, C_TEXT_2);
        for (int k = 0; k < 4; ++k) {
            fill(gx + 3 + k, gy + 3 + k, 2, 2, C_TEXT_2);
        }
        if (state.filter[0] || state.search_focused) {
            text(state.filter, s->x + 8, ty, s->w - 32, C_TEXT);
            if (state.search_focused) {
                fill(s->x + 8 + text_width(state.filter) + 2, s->y + 5, 1, s->h - 10, C_TEXT);
            }
        } else {
            char hint[PSRE_FS_NAME_MAX + 8] = "Search ";
            if (state.view == PSRE_M042_QUEUE) {
                sappend(hint, "Recovery queue", sizeof hint);
            } else if (state.view == PSRE_M042_THIS_PC || crumb_count == 0) {
                sappend(hint, "This PC", sizeof hint);
            } else {
                sappend(hint, crumbs[crumb_count - 1u].text, sizeof hint);
            }
            text(hint, s->x + 8, ty, s->w - 32, C_TEXT_2);
        }
    }
    for (uint32_t k = 0; k < PSRE_M042_COMMANDS; ++k) {
        uint32_t i = command_order[k];
        const psre_m042_rect_t *r = &L->commands[i];
        if (r->x + r->w > L->command_bar.w - 4) {
            break;
        }
        if (k + 1u == FILE_COMMANDS) {
            fill(r->x + r->w + 6, r->y + 3, 1, r->h - 6, C_BORDER); /* separator after the file commands */
        }
        bool enabled = psre_m042_command_enabled((psre_m042_command_t)i);
        if (enabled && point_in(r, mx, my)) {
            fill(r->x, r->y, r->w, r->h, C_BUTTON_HOT);
        }
        int32_t iy = r->y + (r->h - 16) / 2;
        icon_command(i, r->x + 8, iy, enabled);
        if (L->command_label[i]) {
            text(command_names[i], r->x + 8 + 16 + 6, r->y + (r->h - line) / 2 + 1, r->w - 30,
                 enabled ? C_TEXT : C_DISABLED);
        }
    }
    fill(0, L->command_bar.y + L->command_bar.h, L->toolbar.w, 1, C_LINE);
}

static void draw_nav(const psre_m042_layout_t *L, int32_t mx, int32_t my) {
    if (!L->nav.w) {
        return;
    }
    fill(L->nav.x, L->nav.y, L->nav.w, L->nav.h, C_NAV);
    fill(L->nav.x + L->nav.w, L->nav.y, 1, L->nav.h, C_LINE);
    build_nav(L);
    int32_t line = line_height();
    for (uint32_t k = 0; k < nav_count; ++k) {
        const nav_item_t *n = &nav_items[k];
        psre_m042_rect_t r = {L->nav.x + 4, n->y, L->nav.w - 8, L->nav_item_height - 2};
        if (r.y + r.h > L->nav.y + L->nav.h) {
            break;
        }
        bool selected = (n->kind == 0 && state.view == PSRE_M042_THIS_PC) ||
                        (n->kind == 2 && state.view == PSRE_M042_QUEUE) ||
                        (n->kind == 1 && state.view == PSRE_M042_FILES && volumes[n->volume].mounted);
        if (selected) {
            fill(r.x, r.y, r.w, r.h, C_NAV_SELECT);
            fill(r.x, r.y + 4, 3, r.h - 8, C_ACCENT);
        } else if (point_in(&r, mx, my)) {
            fill(r.x, r.y, r.w, r.h, C_HOVER);
        }
        int32_t indent = n->kind == 1 ? 22 : 8;
        int32_t iy = r.y + (r.h - 16) / 2, ty = r.y + (r.h - line) / 2 + 1;
        char name[PSRE_FS_NAME_MAX + 8];
        if (n->kind == 0) {
            icon_pc(r.x + indent, iy);
            scopy(name, "This PC", sizeof name);
        } else if (n->kind == 2) {
            icon_queue(r.x + indent, iy);
            scopy(name, "Recovery queue", sizeof name);
            if (state.queue_count) {
                sappend(name, " (", sizeof name);
                append_u64(name, state.queue_count, false, sizeof name);
                sappend(name, ")", sizeof name);
            }
        } else {
            const psre_fs_volume_info_t *v = &volumes[n->volume];
            icon_drive(r.x + indent, iy, 1, v->usb, v->mounted);
            volume_name(v, name, sizeof name);
        }
        text(name, r.x + indent + 22, ty, r.w - indent - 26, C_TEXT);
    }
}

static void draw_scrollbar(const psre_m042_layout_t *L, uint32_t total, uint32_t rows) {
    const psre_m042_rect_t *s = &L->scrollbar;
    fill(s->x, s->y, s->w, s->h, RGB(248, 248, 248));
    if (total <= rows || s->h < 20) {
        return;
    }
    int32_t thumb_h = (int32_t)((uint64_t)s->h * rows / total);
    if (thumb_h < 24) {
        thumb_h = 24;
    }
    uint32_t max = total - rows;
    int32_t travel = s->h - thumb_h;
    int32_t thumb_y = s->y + (int32_t)((uint64_t)travel * state.scroll / max);
    fill(s->x + 3, thumb_y + 2, s->w - 6, thumb_h - 4, scroll_drag ? RGB(110, 110, 110) : RGB(160, 160, 160));
}

static void draw_details(const psre_m042_layout_t *L, int32_t mx, int32_t my) {
    int32_t line = line_height();
    const psre_m042_rect_t *h = &L->header;
    fill(L->list.x, L->list.y, L->list.w, L->list.h, C_WINDOW);
    int32_t ty = h->y + (h->h - line) / 2 + 1;
    const char *labels[3] = {"Name", "Type", "Size"};
    int32_t xs[3] = {h->x + 30, L->column_type_x + 8, L->column_size_x + 8};
    int32_t ends[3] = {L->column_type_x, L->column_size_x, L->column_end_x};
    if (state.view == PSRE_M042_QUEUE) {
        labels[0] = "Path";
        labels[1] = "Checksum";
    }
    for (int c = 0; c < 3; ++c) {
        if (c == 1 && L->column_type_x == L->column_size_x) {
            continue;
        }
        psre_m042_rect_t hr = {c == 0 ? h->x : xs[c] - 8, h->y, ends[c] - (c == 0 ? h->x : xs[c] - 8), h->h};
        if (point_in(&hr, mx, my)) {
            fill(hr.x, hr.y, hr.w, hr.h, C_HOVER);
        }
        text(labels[c], xs[c], ty, ends[c] - xs[c] - 14, C_HEADER);
        if (c > 0) {
            fill(xs[c] - 8, h->y + 4, 1, h->h - 8, C_LINE);
        }
        if ((int)state.sort_column == c) {
            int32_t ax = hr.x + hr.w / 2, ay = h->y + 2;
            if (state.sort_descending) {
                tri(ax - 4, ay, ax + 4, ay, ax, ay + 4, C_TEXT_2);
            } else {
                tri(ax - 4, ay + 4, ax + 4, ay + 4, ax, ay, C_TEXT_2);
            }
        }
    }
    fill(h->x, h->y + h->h - 1, h->w, 1, C_LINE);
    const psre_m042_rect_t *r = &L->rows;
    if (!state.item_count) {
        const char *msg = state.filter[0]                 ? "No items match your search."
                          : state.view == PSRE_M042_QUEUE ? "The recovery queue is empty."
                                                          : "This folder is empty.";
        text(msg, r->x + (r->w - text_width(msg)) / 2, r->y + 24, r->w - 16, C_TEXT_2);
        return;
    }
    char buf[PSRE_FS_MAX_PATH], type[48], size[32];
    for (uint32_t row = 0; row < L->visible_rows; ++row) {
        uint32_t index = state.scroll + row;
        if (index >= state.item_count) {
            break;
        }
        uint32_t raw = order[index];
        int32_t y = r->y + (int32_t)row * L->row_height;
        psre_m042_rect_t rr = {r->x + 2, y, r->w - SCROLLBAR_W - 4, L->row_height};
        bool selected = psre_m042_is_selected(index);
        bool focus = state.selected_valid && state.selected_index == index;
        if (selected) {
            fill(rr.x, rr.y, rr.w, rr.h, C_SELECT);
            frame(rr.x, rr.y, rr.w, rr.h, focus ? C_SELECT_BD : C_SELECT);
        } else if (point_in(&rr, mx, my) && !state.menu_open) {
            fill(rr.x, rr.y, rr.w, rr.h, C_HOVER);
        }
        if (focus && !selected) {
            frame(rr.x, rr.y, rr.w, rr.h, C_SELECT_BD); /* Ctrl+click removed it: the focus stays here */
        }
        int32_t iy = y + (L->row_height - 16) / 2, tyy = y + (L->row_height - line) / 2 + 1;
        const char *name = item_name(raw, buf, sizeof buf);
        if (state.view == PSRE_M042_QUEUE) {
            icon_queue(r->x + 8, iy);
        } else if (item_is_dir(raw)) {
            icon_folder(r->x + 8, iy);
        } else {
            icon_file(r->x + 8, iy, name);
        }
        bool hidden = state.view == PSRE_M042_FILES && (entries[raw].attributes & 0x02u);
        text(name, r->x + 30, tyy, L->column_type_x - r->x - 38, hidden ? C_TEXT_2 : C_TEXT);
        if (L->column_type_x != L->column_size_x) {
            item_type(raw, type, sizeof type);
            text(type, L->column_type_x + 8, tyy, L->column_size_x - L->column_type_x - 14, C_TEXT_2);
        }
        if (!item_is_dir(raw)) {
            size_kb(item_size(raw), size, sizeof size);
            int32_t sw = text_width(size);
            int32_t right = L->column_end_x - 12;
            text(size, right - sw, tyy, sw + 1, C_TEXT_2);
        }
    }
    draw_scrollbar(L, state.item_count, L->visible_rows);
}

/* New folder: an edit box over the first row, like the name Windows lets you type in place. */
static void draw_name_box(const psre_m042_layout_t *L) {
    if (!state.naming_folder) {
        return;
    }
    const psre_m042_rect_t *r = &L->rows;
    int32_t line = line_height();
    fill(r->x, r->y, r->w - SCROLLBAR_W, L->row_height, C_WINDOW);
    fill(r->x, r->y + L->row_height, r->w - SCROLLBAR_W, 1, C_LINE);
    icon_folder(r->x + 8, r->y + (L->row_height - 16) / 2);
    const psre_m042_rect_t *b = &L->name_box;
    fill(b->x, b->y, b->w, b->h, C_WINDOW);
    frame(b->x, b->y, b->w, b->h, C_ACCENT);
    const char *shown = state.new_folder_name;
    while (*shown && text_width(shown) + CHAR_W > b->w - 12) {
        ++shown;
    }
    int32_t ty = b->y + (b->h - line) / 2 + 1;
    if (name_fresh) {
        fill(b->x + 3, b->y + 2, text_width(shown) + 2, b->h - 4, C_SELECT);
    }
    text(shown, b->x + 4, ty, b->w - 8, C_TEXT);
    fill(b->x + 4 + text_width(shown) + 2, b->y + 3, 1, b->h - 6, C_TEXT);
}

static void draw_dialog_button(const psre_m042_rect_t *b, const char *label, bool primary, bool hot) {
    psre_m032_color_t bg =
        primary ? (hot ? RGB(0, 84, 160) : C_ACCENT) : (hot ? C_BUTTON_HOT : RGB(251, 251, 251));
    fill(b->x, b->y, b->w, b->h, bg);
    frame(b->x, b->y, b->w, b->h, primary ? bg : C_BORDER);
    int32_t line = line_height();
    text(label, b->x + (b->w - text_width(label)) / 2, b->y + (b->h - line) / 2 + 1, b->w - 4,
         primary ? C_WINDOW : C_TEXT);
}

/* The delete confirmation, or the progress of a paste. */
static void draw_dialog(const psre_m042_layout_t *L, int32_t mx, int32_t my) {
    bool busy = psre_copy_busy();
    if (!state.confirm_delete && !busy) {
        return;
    }
    const psre_m042_rect_t *d = &L->dialog;
    int32_t line = line_height();
    fill(d->x + 4, d->y + 4, d->w, d->h, RGB(200, 200, 200)); /* shadow */
    fill(d->x, d->y, d->w, d->h, C_WINDOW);
    frame(d->x, d->y, d->w, d->h, C_BORDER);
    fill(d->x, d->y, d->w, 3, busy ? C_ACCENT : RGB(196, 43, 28));
    int32_t tx = d->x + 16, tw = d->w - 32, y = d->y + 14;
    char msg[192];
    if (!busy) {
        scopy(msg, "Delete ", sizeof msg);
        char items[24];
        items_text(state.selected_count, items, sizeof items);
        sappend(msg, items, sizeof msg);
        sappend(msg, "?", sizeof msg);
        text(msg, tx, y, tw, C_TEXT);
        y += line + 10;
        if (state.selected_count == 1u && state.selected_valid) {
            char buf[PSRE_FS_MAX_PATH];
            scopy(msg, "\"", sizeof msg);
            for (uint32_t i = 0; i < state.item_count; ++i) {
                if (is_marked(order[i])) {
                    sappend(msg, item_name(order[i], buf, sizeof buf), sizeof msg);
                    break;
                }
            }
            sappend(msg, "\"", sizeof msg);
            text(msg, tx, y, tw, C_TEXT_2);
        }
        y += line + 6;
        text(state.selected_count == 1u ? "It is removed from the USB stick for good"
                                        : "They are removed from the USB stick for good",
             tx, y, tw, C_TEXT_2);
        text("(a folder with everything in it).", tx, y + line + 2, tw, C_TEXT_2);
        draw_dialog_button(&L->dialog_ok, "Delete", true, point_in(&L->dialog_ok, mx, my));
        draw_dialog_button(&L->dialog_cancel, "Cancel", false, point_in(&L->dialog_cancel, mx, my));
        return;
    }
    const psre_copy_status_t *cs = psre_copy_get_status();
    scopy(msg, "Pasting ", sizeof msg);
    char n[24];
    items_text(psre_clip_count(), n, sizeof n);
    sappend(msg, n, sizeof msg);
    sappend(msg, " to ", sizeof msg);
    const psre_fs_volume_info_t *v = mounted_volume();
    if (v && v->letter) {
        char drive[3] = {v->letter, ':', 0};
        sappend(msg, drive, sizeof msg);
    }
    sappend(msg, state.path, sizeof msg);
    text(msg, tx, y, tw, C_TEXT);
    y += line + 10;
    if (cs->state == PSRE_COPY_COUNTING) {
        scopy(msg, "Counting files... ", sizeof msg);
        append_u64(msg, cs->total_files, true, sizeof msg);
    } else {
        msg[0] = 0;
        append_u64(msg, cs->done_files, true, sizeof msg);
        sappend(msg, " of ", sizeof msg);
        append_u64(msg, cs->total_files, true, sizeof msg);
        sappend(msg, " files - ", sizeof msg);
        char a[32], b[32];
        size_human(cs->done_bytes, a, sizeof a);
        size_human(cs->total_bytes, b, sizeof b);
        sappend(msg, a, sizeof msg);
        sappend(msg, " of ", sizeof msg);
        sappend(msg, b, sizeof msg);
    }
    text(msg, tx, y, tw, C_TEXT_2);
    y += line + 8;
    int32_t bar_h = 6;
    fill(tx, y, tw, bar_h, RGB(220, 220, 220));
    if (cs->state == PSRE_COPY_COPYING && cs->total_bytes) {
        int32_t filled = (int32_t)((uint64_t)tw * cs->done_bytes / cs->total_bytes);
        fill(tx, y, filled > tw ? tw : filled, bar_h, C_ACCENT);
    } else if (cs->state == PSRE_COPY_COPYING && cs->total_files) {
        int32_t filled = (int32_t)((uint64_t)tw * cs->done_files / cs->total_files);
        fill(tx, y, filled > tw ? tw : filled, bar_h, C_ACCENT);
    }
    y += bar_h + 8;
    text(cs->current, tx, y, tw, C_TEXT_2);
    draw_dialog_button(&L->dialog_cancel, "Cancel", false, point_in(&L->dialog_cancel, mx, my));
}

static void draw_this_pc(const psre_m042_layout_t *L, int32_t mx, int32_t my) {
    int32_t line = line_height();
    fill(L->list.x, L->list.y, L->list.w, L->list.h, C_WINDOW);
    char head[48] = "Devices and drives (";
    append_u64(head, state.item_count, false, sizeof head);
    sappend(head, ")", sizeof head);
    text(head, L->list.x + 14, L->list.y + 10, L->list.w - 28, C_HEADER);
    fill(L->list.x + 14 + text_width(head) + 10, L->list.y + 10 + line / 2, L->list.w - text_width(head) - 48,
         1, C_LINE);
    if (!state.item_count) {
        const char *msg = state.filter[0] ? "No drives match your search."
                                          : "No FAT32 or NTFS drives were found on the attached disks.";
        text(msg, L->list.x + 14, L->list.y + 2 * line + 30, L->list.w - 28, C_TEXT_2);
        return;
    }
    char name[PSRE_FS_NAME_MAX + 8], detail[64], size[32];
    for (uint32_t i = 0; i < state.item_count; ++i) {
        psre_m042_rect_t t;
        tile_rect(L, i, &t);
        if (t.y + t.h > L->list.y + L->list.h) {
            break;
        }
        uint32_t raw = order[i];
        const psre_fs_volume_info_t *v = &volumes[raw];
        bool selected = state.selected_valid && state.selected_index == i;
        if (selected) {
            fill(t.x, t.y, t.w, t.h, C_SELECT);
            frame(t.x, t.y, t.w, t.h, C_SELECT_BD);
        } else if (point_in(&t, mx, my) && !state.menu_open) {
            fill(t.x, t.y, t.w, t.h, C_HOVER);
        }
        icon_drive(t.x + 8, t.y + (t.h - 32) / 2, 2, v->usb, v->mounted);
        volume_name(v, name, sizeof name);
        text(name, t.x + 50, t.y + 8, t.w - 58, C_TEXT);
        scopy(detail, v->fs == 2u ? "NTFS" : "FAT32", sizeof detail);
        size_human(v->sectors * 512u, size, sizeof size);
        sappend(detail, " - ", sizeof detail);
        sappend(detail, size, sizeof detail);
        if (v->mounted) {
            sappend(detail, " - open", sizeof detail);
        }
        text(detail, t.x + 50, t.y + 12 + line, t.w - 58, C_TEXT_2);
    }
}

static void draw_status(const psre_m042_layout_t *L) {
    const psre_m042_rect_t *s = &L->status;
    fill(s->x, s->y, s->w, s->h, C_CHROME);
    fill(s->x, s->y, s->w, 1, C_LINE);
    int32_t line = line_height();
    int32_t ty = s->y + (s->h - line) / 2 + 1;
    /* right side: recovery queue usage with a small bar */
    char q[64] = "Queue: ";
    append_u64(q, state.queue_count, false, sizeof q);
    sappend(q, state.queue_count == 1u ? " file, " : " files, ", sizeof q);
    char used[32];
    size_human(state.queue_bytes, used, sizeof used);
    sappend(q, used, sizeof q);
    sappend(q, " of 128 KB", sizeof q);
    int32_t bar_w = 80;
    int32_t qw = text_width(q);
    int32_t qx = s->x + s->w - qw - bar_w - 24;
    bool room = qx > s->w / 2;
    if (room) {
        text(q, qx, ty, qw + 1, C_TEXT_2);
        int32_t bx = s->x + s->w - bar_w - 12, by = s->y + s->h / 2 - 3;
        fill(bx, by, bar_w, 6, RGB(220, 220, 220));
        int32_t filled = (int32_t)((uint64_t)bar_w * state.queue_bytes / (128u * 1024u));
        fill(bx, by, filled > bar_w ? bar_w : filled, 6, C_ACCENT);
    }
    text(state.status_text, s->x + 10, ty, (room ? qx : s->w) - s->x - 24, C_TEXT);
}

static void menu_label(menu_action_t a, char *out, uint32_t cap) {
    static const char *labels[] = {"",
                                   "Open",
                                   "Recover to RAM",
                                   "Add to recovery queue",
                                   "Properties",
                                   "Refresh",
                                   "Export queue",
                                   "Clear queue",
                                   "Sort by Name",
                                   "Sort by Type",
                                   "Sort by Size",
                                   "Copy",
                                   "Paste",
                                   "New folder",
                                   "Delete"};
    scopy(out, labels[a], cap);
}

static void menu_rect(const psre_m042_layout_t *L, psre_m042_rect_t *r) {
    int32_t w = 0;
    char label[32];
    for (uint32_t i = 0; i < menu_count; ++i) {
        menu_label(menu_items[i], label, sizeof label);
        if (text_width(label) > w) {
            w = text_width(label);
        }
    }
    r->w = w + 48;
    r->h = (int32_t)menu_count * L->row_height + 8;
    r->x = menu_x;
    r->y = menu_y;
    int32_t cw = L->toolbar.w, ch = L->status.y + L->status.h;
    if (r->x + r->w > cw - 2) {
        r->x = cw - 2 - r->w;
    }
    if (r->y + r->h > ch - 2) {
        r->y = ch - 2 - r->h;
    }
    if (r->x < 2) {
        r->x = 2;
    }
    if (r->y < 2) {
        r->y = 2;
    }
}

static void draw_menu(const psre_m042_layout_t *L, int32_t mx, int32_t my) {
    if (!state.menu_open) {
        return;
    }
    psre_m042_rect_t r;
    menu_rect(L, &r);
    fill(r.x + 3, r.y + 3, r.w, r.h, RGB(200, 200, 200)); /* shadow */
    fill(r.x, r.y, r.w, r.h, RGB(249, 249, 249));
    frame(r.x, r.y, r.w, r.h, C_BORDER);
    int32_t line = line_height();
    char label[32];
    for (uint32_t i = 0; i < menu_count; ++i) {
        psre_m042_rect_t item = {r.x + 4, r.y + 4 + (int32_t)i * L->row_height, r.w - 8, L->row_height};
        if (point_in(&item, mx, my)) {
            fill(item.x, item.y, item.w, item.h, C_BUTTON_HOT);
        }
        menu_label(menu_items[i], label, sizeof label);
        text(label, item.x + 28, item.y + (item.h - line) / 2 + 1, item.w - 32, C_TEXT);
    }
}

bool psre_m042_render_window(psre_m034_window_id_t window) {
    psre_m034_window_info_t wi;
    int32_t cw, ch;
    if (!alive(&wi, &cw, &ch) || wi.id != window) {
        return true;
    }
    sync_copy();
    psre_m042_layout_t L;
    compute_layout(cw, ch, &L);
    if (state.visible_rows != L.visible_rows) {
        state.visible_rows = L.visible_rows; /* the window was resized */
        clamp_scroll();
    }
    ox = wi.x + CLIENT_LEFT;
    oy = wi.y + CLIENT_TOP;
    int32_t mx = -1, my = -1;
    const psre_m034_status_t *wm = psre_m034_get_status();
    if (wm && wi.focused) {
        mx = wm->cursor_x - ox;
        my = wm->cursor_y - oy;
    }
    fill(0, 0, cw, ch, C_WINDOW);
    draw_toolbar(&L, mx, my);
    draw_nav(&L, mx, my);
    if (state.view == PSRE_M042_THIS_PC) {
        draw_this_pc(&L, mx, my);
    } else {
        draw_details(&L, mx, my);
    }
    draw_name_box(&L);
    draw_dialog(&L, mx, my);
    draw_status(&L);
    draw_menu(&L, mx, my);
    return true;
}

/* ---- input
 * --------------------------------------------------------------------------------------------------- */
static void open_menu(int32_t x, int32_t y, bool on_item) {
    menu_count = 0;
    if (on_item && state.selected_valid) {
        uint32_t raw = order[state.selected_index];
        if (state.view == PSRE_M042_QUEUE) {
            menu_items[menu_count++] = MENU_EXPORT;
            menu_items[menu_count++] = MENU_CLEAR;
        } else if (state.view == PSRE_M042_THIS_PC) {
            menu_items[menu_count++] = MENU_OPEN;
            menu_items[menu_count++] = MENU_PROPERTIES;
        } else {
            if (item_is_dir(raw) && state.selected_count <= 1u) {
                menu_items[menu_count++] = MENU_OPEN;
            } else if (!item_is_dir(raw) && state.selected_count <= 1u) {
                menu_items[menu_count++] = MENU_STAGE;
                menu_items[menu_count++] = MENU_QUEUE_ADD;
            }
            menu_items[menu_count++] = MENU_COPY;
            if (psre_m042_command_enabled(PSRE_M042_CMD_DELETE)) {
                menu_items[menu_count++] = MENU_DELETE;
            }
            menu_items[menu_count++] = MENU_PROPERTIES;
        }
    } else {
        if (psre_m042_command_enabled(PSRE_M042_CMD_PASTE)) {
            menu_items[menu_count++] = MENU_PASTE;
        }
        if (psre_m042_command_enabled(PSRE_M042_CMD_NEW_FOLDER)) {
            menu_items[menu_count++] = MENU_NEW_FOLDER;
        }
        menu_items[menu_count++] = MENU_REFRESH;
        if (state.view != PSRE_M042_THIS_PC) {
            menu_items[menu_count++] = MENU_SORT_NAME;
            menu_items[menu_count++] = MENU_SORT_TYPE;
            menu_items[menu_count++] = MENU_SORT_SIZE;
        }
    }
    menu_x = x;
    menu_y = y;
    state.menu_open = true;
}

static void run_menu(menu_action_t a) {
    state.menu_open = false;
    switch (a) {
        case MENU_OPEN:
            (void)psre_m042_open_selected();
            break;
        case MENU_STAGE:
            (void)psre_m042_stage_selected();
            break;
        case MENU_QUEUE_ADD:
            (void)psre_m042_queue_selected();
            break;
        case MENU_PROPERTIES:
            show_properties();
            break;
        case MENU_REFRESH:
            (void)psre_m042_refresh();
            break;
        case MENU_EXPORT:
            (void)psre_m042_run_command(PSRE_M042_CMD_QUEUE_EXPORT);
            break;
        case MENU_CLEAR:
            (void)psre_m042_run_command(PSRE_M042_CMD_QUEUE_CLEAR);
            break;
        case MENU_COPY:
            (void)psre_m042_copy_selected();
            break;
        case MENU_PASTE:
            (void)psre_m042_run_command(PSRE_M042_CMD_PASTE);
            break;
        case MENU_NEW_FOLDER:
            (void)psre_m042_run_command(PSRE_M042_CMD_NEW_FOLDER);
            break;
        case MENU_DELETE:
            (void)psre_m042_run_command(PSRE_M042_CMD_DELETE);
            break;
        case MENU_SORT_NAME:
        case MENU_SORT_TYPE:
        case MENU_SORT_SIZE: {
            psre_m042_sort_t c = (psre_m042_sort_t)(a - MENU_SORT_NAME);
            (void)psre_m042_sort(c, state.sort_column == c ? !state.sort_descending : false);
            break;
        }
        default:
            break;
    }
}

/* Item under a point in the list (UINT32_MAX for none). */
static uint32_t item_at(const psre_m042_layout_t *L, int32_t x, int32_t y) {
    if (state.view == PSRE_M042_THIS_PC) {
        for (uint32_t i = 0; i < state.item_count; ++i) {
            psre_m042_rect_t t;
            tile_rect(L, i, &t);
            if (point_in(&t, x, y)) {
                return i;
            }
        }
        return UINT32_MAX;
    }
    if (!point_in(&L->rows, x, y) || x >= L->scrollbar.x) {
        return UINT32_MAX;
    }
    uint32_t row = (uint32_t)((y - L->rows.y) / L->row_height);
    uint32_t index = state.scroll + row;
    return (row < L->visible_rows && index < state.item_count) ? index : UINT32_MAX;
}

static void scroll_by(int32_t rows) {
    if (rows < 0 && (uint32_t)(-rows) > state.scroll) {
        state.scroll = 0;
    } else {
        state.scroll = (uint32_t)((int32_t)state.scroll + rows);
    }
    clamp_scroll();
}

static void scroll_from_thumb(const psre_m042_layout_t *L, int32_t thumb_top) {
    uint32_t rows = L->visible_rows;
    if (state.item_count <= rows) {
        return;
    }
    int32_t thumb_h = (int32_t)((uint64_t)L->scrollbar.h * rows / state.item_count);
    if (thumb_h < 24) {
        thumb_h = 24;
    }
    int32_t travel = L->scrollbar.h - thumb_h;
    if (travel <= 0) {
        return;
    }
    int32_t off = thumb_top - L->scrollbar.y;
    if (off < 0) {
        off = 0;
    }
    if (off > travel) {
        off = travel;
    }
    uint32_t max = state.item_count - rows;
    state.scroll = (uint32_t)(((uint64_t)off * max + (uint32_t)travel / 2u) / (uint32_t)travel);
}

static void begin_address_edit(void) {
    state.editing_address = true;
    state.search_focused = false;
    if (state.view == PSRE_M042_FILES) {
        const psre_fs_volume_info_t *v = mounted_volume();
        address_text[0] = 0;
        if (v && v->letter) {
            char drive[3] = {v->letter, ':', 0};
            sappend(address_text, drive, sizeof address_text);
        }
        sappend(address_text, state.path, sizeof address_text);
    } else {
        scopy(address_text, state.view == PSRE_M042_QUEUE ? "Recovery queue" : "This PC",
              sizeof address_text);
    }
}

/* Typed address: "This PC", "Recovery queue", "/path", "C:/path" or "C:\path". */
static void commit_address(void) {
    state.editing_address = false;
    char t[PSRE_FS_MAX_PATH];
    scopy(t, address_text, sizeof t);
    for (uint32_t i = 0; t[i]; ++i) {
        if (t[i] == '\\') {
            t[i] = '/';
        }
    }
    if (!compare_ci(t, "This PC") || !t[0]) {
        (void)go(PSRE_M042_THIS_PC, 0, true);
        return;
    }
    if (!compare_ci(t, "Recovery queue")) {
        (void)go(PSRE_M042_QUEUE, 0, true);
        return;
    }
    const char *path = t;
    if (((t[0] >= 'A' && t[0] <= 'Z') || (t[0] >= 'a' && t[0] <= 'z')) && t[1] == ':') {
        char letter = (char)(t[0] & ~0x20);
        bool found = false;
        for (uint32_t i = 0; i < state.volume_count && i < PSRE_FS_MAX_VOLUMES; ++i) {
            if (volumes[i].letter == letter) {
                found = true;
                if (drives_in_use(i)) {
                    return;
                }
                if (!volumes[i].mounted && !psre_fs_mount_scanned(i)) {
                    set_notice("That drive could not be opened.");
                    update_status_text();
                    return;
                }
                load_volumes();
            }
        }
        if (!found) {
            set_notice("There is no drive with that letter.");
            update_status_text();
            return;
        }
        path = t[2] ? t + 2 : "/";
    }
    (void)go(PSRE_M042_FILES, path, true);
}

static bool type_char(char *buf, uint32_t cap, const psre_input_event_t *e) {
    if (e->code == KEY_BACKSPACE) {
        uint32_t n = slen(buf);
        if (n) {
            buf[n - 1u] = 0;
        }
        return true;
    }
    if (e->character >= 0x20 && e->character < 0x7F) {
        char s[2] = {e->character, 0};
        sappend(buf, s, cap);
        return true;
    }
    return false;
}

static void select_and_show(uint32_t index) {
    if (state.item_count) {
        (void)psre_m042_select(index < state.item_count ? index : state.item_count - 1u);
    }
}

static bool handle_key(const psre_input_event_t *e, const psre_m042_layout_t *L) {
    bool ctrl = (e->modifiers & MOD_CTRL) != 0, alt = (e->modifiers & MOD_ALT) != 0;
    bool shift = (e->modifiers & MOD_SHIFT) != 0;
    bool once = e->type != PSRE_INPUT_KEY_REPEAT; /* actions never repeat while a key is held */
    if (psre_copy_busy()) {                       /* the progress panel: only Esc (cancel) */
        if (e->code == KEY_ESC) {
            psre_copy_cancel();
        }
        return true;
    }
    if (state.confirm_delete) {
        if ((e->code == KEY_ENTER || e->code == KEY_Y) && once) {
            (void)psre_m042_delete_selected();
        } else if (e->code == KEY_ESC || e->code == KEY_N) {
            state.confirm_delete = false;
        }
        return true;
    }
    if (state.naming_folder) {
        if (e->code == KEY_ENTER && once) {
            char name[PSRE_FS_NAME_MAX];
            scopy(name, state.new_folder_name, sizeof name);
            (void)psre_m042_new_folder(name);
        } else if (e->code == KEY_ESC) {
            state.naming_folder = false;
            notice_now("");
        } else {
            if (name_fresh && (e->code == KEY_BACKSPACE || (e->character >= 0x20 && e->character < 0x7F))) {
                state.new_folder_name[0] = 0; /* like Windows: the selected suggestion is replaced */
                name_fresh = false;
                if (e->code == KEY_BACKSPACE) {
                    return true;
                }
            }
            (void)type_char(state.new_folder_name, sizeof state.new_folder_name, e);
        }
        return true;
    }
    if (state.menu_open) {
        if (e->code == KEY_ESC) {
            state.menu_open = false;
        }
        return true;
    }
    if (state.editing_address) {
        if (e->code == KEY_ENTER) {
            commit_address();
        } else if (e->code == KEY_ESC) {
            state.editing_address = false;
        } else {
            (void)type_char(address_text, sizeof address_text, e);
        }
        return true;
    }
    if (state.search_focused) {
        if (e->code == KEY_ESC) {
            state.search_focused = false;
            (void)psre_m042_set_filter("");
        } else if (e->code == KEY_ENTER || e->code == KEY_DOWN) {
            state.search_focused = false;
            select_and_show(0);
        } else {
            char f[PSRE_M042_FILTER_MAX];
            scopy(f, state.filter, sizeof f);
            if (type_char(f, sizeof f, e)) {
                (void)psre_m042_set_filter(f);
            }
        }
        return true;
    }
    if ((ctrl && (e->code == KEY_L)) || (alt && e->code == KEY_D) || e->code == KEY_F4) {
        begin_address_edit();
        return true;
    }
    if ((ctrl && e->code == KEY_F) || e->code == KEY_F3) {
        if (L->search.w) {
            state.search_focused = true;
            state.editing_address = false;
        }
        return true;
    }
    if (ctrl && e->code == KEY_A) {
        return psre_m042_select_all() || true;
    }
    if (ctrl && e->code == KEY_C) {
        return !once || psre_m042_copy_selected() || true;
    }
    if (ctrl && e->code == KEY_V) {
        return !once || psre_m042_paste() || true;
    }
    if (ctrl && shift && e->code == KEY_N && !once) {
        return true;
    }
    if (ctrl && shift && e->code == KEY_N) {
        if (psre_m042_command_enabled(PSRE_M042_CMD_NEW_FOLDER)) {
            (void)psre_m042_run_command(PSRE_M042_CMD_NEW_FOLDER);
        } else {
            char reason[96];
            notice_now(state.view != PSRE_M042_FILES ? "Open a folder on a USB stick (FAT32) first."
                       : psre_copy_target_ok(reason) ? "A paste is running."
                                                     : reason);
        }
        return true;
    }
    if (e->code == KEY_DELETE) {
        if (!once) {
            return true;
        }
        if (psre_m042_command_enabled(PSRE_M042_CMD_DELETE)) {
            (void)psre_m042_run_command(PSRE_M042_CMD_DELETE);
        } else if (state.view == PSRE_M042_FILES && state.selected_count) {
            char reason[96];
            notice_now(psre_copy_target_ok(reason) ? "A paste is running." : reason);
        }
        return true;
    }
    if (alt && e->code == KEY_LEFT) {
        return psre_m042_back() || true;
    }
    if (alt && e->code == KEY_RIGHT) {
        return psre_m042_forward() || true;
    }
    if ((alt && e->code == KEY_UP) || e->code == KEY_BACKSPACE) {
        return psre_m042_up() || true;
    }
    uint32_t page = L->visible_rows > 1u ? L->visible_rows - 1u : 1u;
    uint32_t cur = state.selected_valid ? state.selected_index : 0u;
    switch (e->code) {
        case KEY_F5:
            (void)psre_m042_refresh();
            return true;
        case KEY_ENTER:
            (void)psre_m042_open_selected();
            return true;
        case KEY_ESC:
            if (state.filter[0]) {
                (void)psre_m042_set_filter("");
            } else {
                state.selected_valid = false;
                clear_marks();
                update_status_text();
            }
            return true;
        case KEY_DOWN:
        case KEY_RIGHT:
            select_and_show(state.selected_valid ? cur + 1u : 0u);
            return true;
        case KEY_UP:
        case KEY_LEFT:
            select_and_show(cur ? cur - 1u : 0u);
            return true;
        case KEY_HOME:
            select_and_show(0);
            return true;
        case KEY_END:
            select_and_show(state.item_count ? state.item_count - 1u : 0u);
            return true;
        case KEY_PGDN:
            select_and_show(cur + page);
            return true;
        case KEY_PGUP:
            select_and_show(cur > page ? cur - page : 0u);
            return true;
        default:
            break;
    }
    /* type-ahead: jump to the next item whose name starts with the typed character */
    if (!ctrl && !alt && e->character > 0x20 && e->character < 0x7F && state.item_count) {
        char buf[PSRE_FS_MAX_PATH];
        for (uint32_t k = 1; k <= state.item_count; ++k) {
            uint32_t i = (cur + (state.selected_valid ? k : k - 1u)) % state.item_count;
            const char *name = item_name(order[i], buf, sizeof buf);
            if (state.view == PSRE_M042_QUEUE) {
                const char *slash = name;
                for (const char *p = name; *p; ++p) {
                    if (*p == '/') {
                        slash = p + 1;
                    }
                }
                name = slash;
            }
            if (lower(name[0]) == lower(e->character)) {
                (void)psre_m042_select(i);
                break;
            }
        }
        return true;
    }
    return false;
}

static void click_crumb(const crumb_t *c) {
    if (c->view != PSRE_M042_FILES) {
        (void)go(c->view, 0, true);
        return;
    }
    char p[PSRE_FS_MAX_PATH];
    scopy(p, state.path, sizeof p);
    if (c->path_len < sizeof p) {
        p[c->path_len] = 0;
    }
    if (!p[0]) {
        scopy(p, "/", sizeof p);
    }
    (void)go(PSRE_M042_FILES, p, true);
}

static bool handle_left_click(const psre_m042_layout_t *L, int32_t x, int32_t y) {
    if (psre_copy_busy()) {
        if (point_in(&L->dialog_cancel, x, y)) {
            psre_copy_cancel();
        }
        return true;
    }
    if (state.confirm_delete) {
        if (point_in(&L->dialog_ok, x, y)) {
            (void)psre_m042_delete_selected();
        } else if (point_in(&L->dialog_cancel, x, y) || !point_in(&L->dialog, x, y)) {
            state.confirm_delete = false;
        }
        return true;
    }
    if (state.naming_folder) {
        if (point_in(&L->name_box, x, y)) {
            return true;
        }
        char name[PSRE_FS_NAME_MAX]; /* a click elsewhere creates the folder, as in Windows */
        scopy(name, state.new_folder_name, sizeof name);
        (void)psre_m042_new_folder(name);
        return true;
    }
    if (state.menu_open) {
        psre_m042_rect_t r;
        menu_rect(L, &r);
        state.menu_open = false;
        if (point_in(&r, x, y)) {
            int32_t i = (y - r.y - 4) / L->row_height;
            if (i >= 0 && (uint32_t)i < menu_count) {
                run_menu(menu_items[i]);
            }
        }
        return true;
    }
    if (state.editing_address && !point_in(&L->address, x, y)) {
        state.editing_address = false;
    }
    if (state.search_focused && !point_in(&L->search, x, y)) {
        state.search_focused = false;
    }
    if (point_in(&L->back, x, y)) {
        return psre_m042_back() || true;
    }
    if (point_in(&L->forward, x, y)) {
        return psre_m042_forward() || true;
    }
    if (point_in(&L->up, x, y)) {
        return psre_m042_up() || true;
    }
    if (point_in(&L->refresh, x, y)) {
        return psre_m042_refresh() || true;
    }
    if (point_in(&L->address, x, y)) {
        if (!state.editing_address) {
            build_crumbs(L);
            for (uint32_t k = 0; k < crumb_count; ++k) {
                if (x >= crumbs[k].x && x < crumbs[k].x + crumbs[k].w) {
                    click_crumb(&crumbs[k]);
                    return true;
                }
            }
            begin_address_edit();
        }
        return true;
    }
    if (L->search.w && point_in(&L->search, x, y)) {
        if (state.filter[0] && x >= L->search.x + L->search.w - 26) {
            (void)psre_m042_set_filter(""); /* the magnifier doubles as "clear" when a search is active */
        }
        state.search_focused = true;
        state.editing_address = false;
        return true;
    }
    for (uint32_t i = 0; i < PSRE_M042_COMMANDS; ++i) {
        if (point_in(&L->commands[i], x, y)) {
            (void)psre_m042_run_command((psre_m042_command_t)i);
            return true;
        }
    }
    if (L->nav.w && point_in(&L->nav, x, y)) {
        build_nav(L);
        for (uint32_t k = 0; k < nav_count; ++k) {
            if (y >= nav_items[k].y && y < nav_items[k].y + L->nav_item_height) {
                if (nav_items[k].kind == 0) {
                    (void)go(PSRE_M042_THIS_PC, 0, true);
                } else if (nav_items[k].kind == 2) {
                    (void)go(PSRE_M042_QUEUE, 0, true);
                } else {
                    (void)open_volume(nav_items[k].volume);
                }
                return true;
            }
        }
        return true;
    }
    if (state.view != PSRE_M042_THIS_PC && point_in(&L->header, x, y)) {
        if (x >= L->column_end_x) {
            return true; /* the empty header area right of the columns */
        }
        psre_m042_sort_t c = x >= L->column_size_x ? PSRE_M042_SORT_SIZE
                             : (x >= L->column_type_x && L->column_type_x != L->column_size_x)
                                 ? PSRE_M042_SORT_TYPE
                                 : PSRE_M042_SORT_NAME;
        (void)psre_m042_sort(c, state.sort_column == c ? !state.sort_descending : false);
        return true;
    }
    if (state.view != PSRE_M042_THIS_PC && point_in(&L->scrollbar, x, y) &&
        state.item_count > L->visible_rows) {
        int32_t thumb_h = (int32_t)((uint64_t)L->scrollbar.h * L->visible_rows / state.item_count);
        if (thumb_h < 24) {
            thumb_h = 24;
        }
        int32_t travel = L->scrollbar.h - thumb_h;
        uint32_t max = state.item_count - L->visible_rows;
        int32_t thumb_y = L->scrollbar.y + (int32_t)((uint64_t)travel * state.scroll / max);
        if (y >= thumb_y && y < thumb_y + thumb_h) {
            scroll_drag = true;
            scroll_drag_offset = y - thumb_y;
        } else {
            scroll_by(y < thumb_y ? -(int32_t)L->visible_rows : (int32_t)L->visible_rows);
        }
        return true;
    }
    if (point_in(&L->list, x, y)) {
        uint32_t i = item_at(L, x, y);
        if (i == UINT32_MAX) {
            state.selected_valid = false;
            clear_marks();
            update_status_text();
            return true;
        }
        const psre_m030_status_t *input = psre_m030_get_status();
        uint8_t mods = input ? input->modifiers : 0u;
        if (state.view == PSRE_M042_FILES && (mods & MOD_CTRL)) {
            last_click_item = UINT32_MAX;
            return psre_m042_select_toggle(i) || true;
        }
        if (state.view == PSRE_M042_FILES && (mods & MOD_SHIFT)) {
            last_click_item = UINT32_MAX;
            return psre_m042_select_range(i) || true;
        }
        uint64_t now = psre_pit_ticks();
        bool double_click = i == last_click_item && now - last_click_tick <= DOUBLE_CLICK;
        (void)psre_m042_select(i);
        last_click_item = double_click ? UINT32_MAX : i;
        last_click_tick = now;
        if (double_click) {
            (void)psre_m042_open_selected();
        }
        return true;
    }
    return point_in(&L->status, x, y) || point_in(&L->toolbar, x, y) || point_in(&L->command_bar, x, y);
}

bool psre_m042_handle_event(const psre_input_event_t *e) {
    psre_m034_window_info_t wi;
    int32_t cw, ch;
    if (!e || !alive(&wi, &cw, &ch)) {
        return false;
    }
    if (!wi.focused) {
        if (state.menu_open || scroll_drag) {
            state.menu_open = false;
            scroll_drag = false;
        }
        return false;
    }
    sync_copy();
    psre_m042_layout_t L;
    compute_layout(cw, ch, &L);
    state.visible_rows = L.visible_rows;
    const psre_m034_status_t *wm = psre_m034_get_status();
    int32_t x = wm ? wm->cursor_x - (wi.x + CLIENT_LEFT) : -1;
    int32_t y = wm ? wm->cursor_y - (wi.y + CLIENT_TOP) : -1;
    bool inside = x >= 0 && y >= 0 && x < cw && y < ch;
    bool handled = false;
    switch (e->type) {
        case PSRE_INPUT_MOUSE_BUTTON_DOWN:
            if (!inside) {
                state.menu_open = false;
                break;
            }
            if (e->code == 1u) {
                handled = handle_left_click(&L, x, y);
            } else if (e->code == 2u) {
                if (psre_copy_busy() || state.confirm_delete || state.naming_folder) {
                    handled = true;
                    break;
                }
                uint32_t i = point_in(&L.list, x, y) ? item_at(&L, x, y) : UINT32_MAX;
                if (point_in(&L.list, x, y)) {
                    if (i != UINT32_MAX && psre_m042_is_selected(i)) {
                        state.selected_index = i; /* keep a multiple selection */
                        update_status_text();
                    } else if (i != UINT32_MAX) {
                        (void)psre_m042_select(i);
                    } else {
                        state.selected_valid = false;
                        clear_marks();
                        update_status_text();
                    }
                    open_menu(x, y, i != UINT32_MAX);
                }
                handled = true;
            }
            break;
        case PSRE_INPUT_MOUSE_BUTTON_UP:
            if (scroll_drag) {
                scroll_drag = false;
                handled = true;
            }
            break;
        case PSRE_INPUT_MOUSE_MOVE:
            if (scroll_drag) {
                scroll_from_thumb(&L, y - scroll_drag_offset);
                handled = true;
            }
            break;
        case PSRE_INPUT_MOUSE_WHEEL:
            if (inside && point_in(&L.list, x, y) && state.view != PSRE_M042_THIS_PC) {
                scroll_by(e->wheel > 0 ? -3 : 3);
                handled = true;
            }
            break;
        case PSRE_INPUT_KEY_DOWN:
        case PSRE_INPUT_KEY_REPEAT:
            handled = handle_key(e, &L);
            break;
        default:
            break;
    }
    if (handled) {
        request_render();
    }
    return handled;
}

/* ---- lifecycle
 * ----------------------------------------------------------------------------------------------- */
static void zero_state(void) {
    volatile uint8_t *p = (volatile uint8_t *)&state;
    for (size_t i = 0; i < sizeof state; ++i) {
        p[i] = 0;
    }
}

bool psre_m042_initialize(psre_m038_container_id_t container) {
    psre_m038_container_info_t ci;
    if (!psre_m038_get_container(container, &ci) || !ci.used) {
        return false;
    }
    zero_state();
    state.container = container;
    container_generation = ci.generation;
    state.view = PSRE_M042_THIS_PC;
    scopy(state.path, "/", sizeof state.path);
    history_len = history_pos = 0;
    scroll_drag = false;
    clear_marks();
    anchor_index = 0;
    copy_changes_seen = psre_copy_get_status()->changes;
    last_click_item = UINT32_MAX;
    reselect_name[0] = 0;
    state.initialized = true;
    psre_m042_layout_t L;
    if (psre_m042_get_layout(&L)) {
        state.visible_rows = L.visible_rows;
    }
    /* Like Windows: open the drive that is already in use, otherwise "This PC". */
    state.mounted = psre_fat32_is_mounted();
    bool ok = state.mounted ? go(PSRE_M042_FILES, "/", true) : go(PSRE_M042_THIS_PC, 0, true);
    if (!ok) {
        ok = go(PSRE_M042_THIS_PC, 0, true);
    }
    serial_write("[M042] File Explorer initialized.\n");
    return ok;
}

const psre_m042_status_t *psre_m042_get_status(void) {
    return &state;
}

void psre_m042_report(void) {
    static const char *views[] = {"folder", "queue", "this-pc"};
    char line[160] = "[M042] initialized=";
    sappend(line, state.initialized ? "yes" : "no", sizeof line);
    sappend(line, " view=", sizeof line);
    sappend(line, views[state.view <= PSRE_M042_THIS_PC ? state.view : 0], sizeof line);
    sappend(line, " path=", sizeof line);
    sappend(line, state.path, sizeof line);
    sappend(line, " items=", sizeof line);
    append_u64(line, state.item_count, false, sizeof line);
    sappend(line, " queue_files=", sizeof line);
    append_u64(line, state.queue_count, false, sizeof line);
    sappend(line, "\n", sizeof line);
    serial_write(line);
}
