#include <psre/m041/recovery_manager.h>
#include <psre/m043/process.h>
#include <psre/m006/fs.h>
#include <psre/serial.h>
#include <stddef.h>

static psre_m041_status_t state;
static psre_m038_widget_id_t buttons[13];
static const char *button_text[13] = {
    "Mount Volume",     "List Directory",     "File Metadata",   "Calculate CRC32", "Recover to RAM",
    "Add to Queue",     "Queue List",         "Export Queue",    "Clear Queue",     "Workspace Manifest",
    "Export Workspace", "Pause / Resume Job", "Retry Failed Job"};
static const psre_m041_action_t button_actions[13] = {
    PSRE_M041_ACTION_MOUNT,      PSRE_M041_ACTION_LIST,         PSRE_M041_ACTION_STAT,
    PSRE_M041_ACTION_CRC32,      PSRE_M041_ACTION_RECOVER,      PSRE_M041_ACTION_QUEUE_ADD,
    PSRE_M041_ACTION_QUEUE_LIST, PSRE_M041_ACTION_QUEUE_EXPORT, PSRE_M041_ACTION_QUEUE_CLEAR,
    PSRE_M041_ACTION_MANIFEST,   PSRE_M041_ACTION_EXPORT,       PSRE_M041_ACTION_NONE,
    PSRE_M041_ACTION_NONE};

static void copy_text(char *dst, const char *src, uint32_t cap) {
    uint32_t i = 0;
    if (!dst || !cap) {
        return;
    }
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

/* ---- Responsive layout --------------------------------------------------------------------------
   Everything is derived from the client area the window actually has, so the same code serves a 640x480
   VM and a 1920x1080 or 2560x1440 physical PC. Larger windows get larger margins, spacing and buttons.
   The font is a fixed 8x8 bitmap, so text itself does not grow; the buttons around it do. */
#define M041_BUTTONS 13
#define M041_LABEL_H 16 /* M038 labels are always 16px tall */
#define M041_MIN_BUTTON_W                                                            \
    170 /* longest caption is 18 chars = 161px of 8x8 text; keep a few px of padding \
         */
#define M041_MAX_COLS 4

typedef struct {
    int32_t margin, gap, usable, tbh, y_info, y_status, y_btn, cols, rows, bw, bh, content_h;
} layout_t;

static psre_m038_widget_id_t info_widget = PSRE_M038_INVALID_WIDGET;

static void compute_layout(int32_t cw, int32_t ch, layout_t *L) {
    int32_t margin = 8, gap = 4, pref = 22;
    if (cw >= 900) {
        margin = 16;
        gap = 10;
        pref = 40;
    } else if (cw >= 700) {
        margin = 14;
        gap = 8;
        pref = 34;
    } else if (cw >= 480) {
        margin = 10;
        gap = 6;
        pref = 26;
    }
    int32_t usable = cw - 2 * margin;
    if (usable < 24) {
        usable = 24;
    }
    int32_t cols = (usable + gap) / (M041_MIN_BUTTON_W + gap);
    if (cols < 1) {
        cols = 1;
    }
    if (cols > 3) {
        cols = 3;
    }
    int32_t y_info = margin + pref + gap, y_status = y_info + M041_LABEL_H + 2,
            y_btn = y_status + M041_LABEL_H + gap;
    int32_t rows, bw, bh;
    for (;;) {
        rows = (M041_BUTTONS + cols - 1) / cols;
        bw = (usable - (cols - 1) * gap) / cols;
        bh = (ch - y_btn - margin - (rows - 1) * gap) / rows;
        if (bh > pref) {
            bh = pref;
        }
        /* Short window: add columns (down to ~60px wide) until the buttons are comfortably tall. */
        if (bh >= 22 || cols >= M041_MAX_COLS || (usable - cols * gap) / (cols + 1) < 60) {
            break;
        }
        ++cols;
    }
    if (bh < 16) {
        bh = 16;
    }
    *L = (layout_t){.margin = margin,
                    .gap = gap,
                    .usable = usable,
                    .tbh = pref,
                    .y_info = y_info,
                    .y_status = y_status,
                    .y_btn = y_btn,
                    .cols = cols,
                    .rows = rows,
                    .bw = bw,
                    .bh = bh,
                    .content_h = y_btn + rows * bh + (rows - 1) * gap + margin};
}

static void button_pos(const layout_t *L, uint32_t i, int32_t *x, int32_t *y) {
    *x = L->margin + (int32_t)(i % (uint32_t)L->cols) * (L->bw + L->gap);
    *y = L->y_btn + (int32_t)(i / (uint32_t)L->cols) * (L->bh + L->gap);
}

bool psre_m041_preferred_window_size(uint32_t screen_w, uint32_t screen_h, int32_t avail_h, int32_t *w,
                                     int32_t *h) {
    if (!w || !h || screen_w < 100u || screen_h < 100u) {
        return false;
    }
    /* ~55% of the screen width, but never below 560px (3 columns of >=170px buttons) when it fits, or above
     * 960px. */
    int32_t ww = (int32_t)(screen_w * 55u / 100u);
    if (ww < 560) {
        ww = 560;
    }
    if (ww > 960) {
        ww = 960;
    }
    if (ww > (int32_t)screen_w - 40) {
        ww = (int32_t)screen_w - 40;
    }
    if (ww < 96) {
        ww = 96;
    }
    int32_t cw, ch;
    if (!psre_m038_client_size_for_window(ww, 1000, &cw, &ch)) {
        return false;
    }
    int32_t chrome = 1000 - ch; /* title bar + borders */
    layout_t L;
    compute_layout(cw, 100000, &L);
    int32_t wh = L.content_h + chrome;
    if (wh > avail_h) {
        wh = avail_h; /* never taller than the space above the taskbar */
    }
    if (wh < 64) {
        wh = 64;
    }
    *w = ww;
    *h = wh;
    return true;
}

bool psre_m041_relayout(void) {
    if (!state.initialized) {
        return false;
    }
    int32_t cw, ch;
    layout_t L;
    bool ok = true;
    if (!psre_m038_get_client_size(state.container, &cw, &ch)) {
        return false;
    }
    compute_layout(cw, ch, &L);
    ok =
        psre_m038_set_geometry(state.container, state.path_widget, L.margin, L.margin, L.usable, L.tbh) && ok;
    ok = psre_m038_set_geometry(state.container, info_widget, L.margin, L.y_info, L.usable, M041_LABEL_H) &&
         ok;
    ok = psre_m038_set_geometry(state.container, state.status_widget, L.margin, L.y_status, L.usable,
                                M041_LABEL_H) &&
         ok;
    for (uint32_t i = 0; i < M041_BUTTONS; ++i) {
        int32_t x, y;
        if (buttons[i] == PSRE_M038_INVALID_WIDGET) {
            continue;
        }
        button_pos(&L, i, &x, &y);
        ok = psre_m038_set_geometry(state.container, buttons[i], x, y, L.bw, L.bh) && ok;
    }
    return ok;
}

static void set_status(const char *s) {
    if (state.initialized && state.status_widget != PSRE_M038_INVALID_WIDGET) {
        (void)psre_m038_set_text(state.container, state.status_widget, s);
    }
}

static void action_callback(psre_m038_container_id_t c, psre_m038_widget_id_t w, void *ctx) {
    (void)c;
    (void)w;
    uintptr_t n = (uintptr_t)ctx;
    if (n < 11u) {
        (void)psre_m041_execute(button_actions[n]);
    } else if (n == 11u) {
        const psre_m043_status_t *s = psre_m043_get_status();
        if (s->state == PSRE_M043_RUNNING) {
            (void)psre_m043_pause();
        } else if (s->state == PSRE_M043_PAUSED) {
            (void)psre_m043_resume();
        }
    } else if (n == 12u) {
        (void)psre_m043_retry();
    }
}

void psre_m041_reset(void) {
    state = (psre_m041_status_t){.container = PSRE_M038_INVALID_CONTAINER,
                                 .path_widget = PSRE_M038_INVALID_WIDGET,
                                 .status_widget = PSRE_M038_INVALID_WIDGET};
    info_widget = PSRE_M038_INVALID_WIDGET;
    for (uint32_t i = 0; i < 13; ++i) {
        buttons[i] = PSRE_M038_INVALID_WIDGET;
    }
}

bool psre_m041_initialize(psre_m038_container_id_t container) {
    psre_m038_container_info_t ci;
    if (!psre_m038_get_container(container, &ci) || !ci.used) {
        return false;
    }
    psre_m041_reset();
    state.container = container;
    int32_t cw, ch;
    layout_t L;
    if (!psre_m038_get_client_size(container, &cw, &ch)) {
        return false;
    }
    compute_layout(cw, ch, &L);
    state.path_widget = psre_m038_add_textbox(container, "/", L.margin, L.margin, L.usable, L.tbh,
                                              PSRE_M041_PATH_CAPACITY - 1u);
    if (state.path_widget == PSRE_M038_INVALID_WIDGET) {
        return false;
    }
    info_widget = psre_m038_add_label(container, "FAT32 / 8.3 paths | Source media: READ ONLY", L.margin,
                                      L.y_info, (uint32_t)L.usable);
    state.status_widget = psre_m038_add_label(container, "Ready. Mount a FAT32 volume to begin.", L.margin,
                                              L.y_status, (uint32_t)L.usable);
    if (state.status_widget == PSRE_M038_INVALID_WIDGET) {
        return false;
    }
    for (uint32_t i = 0; i < M041_BUTTONS; ++i) {
        int32_t x, y;
        button_pos(&L, i, &x, &y);
        buttons[i] = psre_m038_add_button(container, button_text[i], x, y, L.bw, L.bh, action_callback,
                                          (void *)(uintptr_t)i);
        if (buttons[i] == PSRE_M038_INVALID_WIDGET) {
            /* The 11 recovery actions are essential. Pause/Resume and Retry (the last two, bottom row)
               are optional: a small window must not make the whole Recovery Manager fail to open. */
            if (i < 11u) {
                return false;
            }
            serial_write("[M041] Window too small for job-control buttons; skipped.\n");
        }
    }
    if (!psre_m043_initialize(container)) {
        return false;
    }
    state.initialized = true;
    state.mounted = psre_fat32_is_mounted();
    copy_text(state.current_path, "/", sizeof(state.current_path));
    set_status(state.mounted ? "FAT32 volume already mounted." : "Ready. Select Mount Volume.");
    serial_write("[M041] Recovery Manager GUI initialized.\n");
    return true;
}

bool psre_m041_set_path(const char *path) {
    if (!state.initialized || !path || !*path) {
        return false;
    }
    uint32_t n = 0;
    while (path[n] && n < PSRE_M041_PATH_CAPACITY) {
        ++n;
    }
    if (n >= PSRE_M041_PATH_CAPACITY) {
        return false;
    }
    copy_text(state.current_path, path, sizeof(state.current_path));
    return psre_m038_set_text(state.container, state.path_widget, path);
}

bool psre_m041_execute(psre_m041_action_t a) {
    if (!state.initialized) {
        return false;
    }
    char path[PSRE_M041_PATH_CAPACITY] = "/";
    bool needs_path =
        (a == PSRE_M041_ACTION_LIST || a == PSRE_M041_ACTION_STAT || a == PSRE_M041_ACTION_CRC32 ||
         a == PSRE_M041_ACTION_RECOVER || a == PSRE_M041_ACTION_QUEUE_ADD);
    if (needs_path &&
        (!psre_m038_get_text(state.container, state.path_widget, path, sizeof(path)) || !path[0])) {
        set_status("Enter a FAT 8.3 path first.");
        ++state.failures;
        return false;
    }
    ++state.actions;
    state.last_action = a;
    bool ok = false;
    switch (a) {
        case PSRE_M041_ACTION_MOUNT:
            ok = psre_fat32_mount_first();
            state.mounted = ok;
            set_status(ok ? "FAT32 mounted read-only." : "Mount failed; inspect storage diagnostics.");
            break;
        case PSRE_M041_ACTION_LIST:
            if (!state.mounted) {
                state.mounted = psre_fat32_is_mounted();
            }
            ok = state.mounted && psre_m007_list_dir(path);
            set_status(ok ? "Directory listing sent to serial console."
                          : "Directory listing failed; check path/serial log.");
            break;
        case PSRE_M041_ACTION_STAT:
            ok = state.mounted && psre_m007_stat(path);
            set_status(ok ? "File metadata sent to serial console." : "Metadata lookup failed.");
            break;
        case PSRE_M041_ACTION_CRC32:
            ok = state.mounted && psre_m007_crc32(path);
            set_status(ok ? "CRC32 result sent to serial console." : "CRC32 calculation failed.");
            break;
        case PSRE_M041_ACTION_RECOVER:
            ok = state.mounted && psre_m043_start_stage(path);
            set_status(ok ? "M043 staging job started; use m035-poll to advance."
                          : "Recovery job could not start.");
            break;
        case PSRE_M041_ACTION_QUEUE_ADD:
            ok = state.mounted && psre_m009_queue_add(path);
            set_status(ok ? "File added to recovery queue." : "Queue add failed or queue capacity reached.");
            break;
        case PSRE_M041_ACTION_QUEUE_LIST:
            psre_m009_queue_list();
            ok = true;
            set_status("Queue listing sent to serial console.");
            break;
        case PSRE_M041_ACTION_QUEUE_EXPORT:
            ok = psre_m043_start_queue_export();
            set_status(ok ? "M043 export job started; use m035-poll to advance."
                          : "Export job could not start.");
            break;
        case PSRE_M041_ACTION_QUEUE_CLEAR:
            psre_m009_queue_clear();
            ok = true;
            set_status("Recovery queue cleared.");
            break;
        case PSRE_M041_ACTION_MANIFEST:
            psre_m009_queue_manifest();
            psre_m008_manifest();
            ok = true;
            set_status("Recovery manifests sent to serial console.");
            break;
        case PSRE_M041_ACTION_WORKSPACE:
            psre_m008_workspace_info();
            ok = true;
            set_status("RAM workspace status sent to serial console.");
            break;
        case PSRE_M041_ACTION_EXPORT:
            ok = psre_m008_export_serial();
            set_status(ok ? "Workspace export sent over serial HEX." : "Workspace export failed.");
            break;
        default:
            ++state.failures;
            return false;
    }
    if (ok) {
        ++state.successes;
    } else {
        ++state.failures;
    }
    return ok;
}

const psre_m041_status_t *psre_m041_get_status(void) {
    return &state;
}

static void serial_write_num(uint32_t value) {
    char b[11];
    uint8_t n = 0;
    do {
        b[n++] = (char)('0' + value % 10u);
        value /= 10u;
    } while (value && n < sizeof(b));
    while (n) {
        serial_write_char(b[--n]);
    }
}

void psre_m041_report(void) {
    serial_write("[M041] initialized=");
    serial_write(state.initialized ? "yes" : "no");
    serial_write(" mounted=");
    serial_write(state.mounted ? "yes" : "no");
    serial_write(" actions=");
    serial_write_num(state.actions);
    serial_write(" success=");
    serial_write_num(state.successes);
    serial_write(" failures=");
    serial_write_num(state.failures);
    serial_write("\n");
}
