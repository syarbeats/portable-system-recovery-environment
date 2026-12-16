/* Regression: the File Explorer window was a fixed 520x300 with pixel-hardcoded widgets, so
     - its window body text ("PSRE FILE EXPLORER / FAT32 read-only browser ...") was painted under the widgets
       and showed through them,
     - a stray "NAME" row sat under the table header, header captions did not line up with the columns,
     - "Refresh" was clipped, the status label was cut off, the progress bar spilled out of its box,
     - nothing adapted to the screen size.
   Real M030 router + M034 WM + M035 shell + M036..M040 + M042 File Explorer + psre_m049_poll() are linked
   (usb_gui.c is #included to mark the GUI ready); only HID events (M025), USB hardware, FAT32 and a
   framebuffer are faked. Usage: test_gui_launch WIDTH HEIGHT [mounted 0|1] */
#include <psre/m031/framebuffer.h>
#include <psre/m033/font.h>
#include <psre/m034/window.h>
#include <psre/m035/shell.h>
#include <psre/m036/app.h>
#include <psre/m038/container.h>
#include <psre/m061/terminal.h>
#include <psre/m041/recovery_manager.h>
#include <psre/m042/file_explorer.h>
#include <psre/m043/process.h>
#include <psre/m006/fs.h>
#include <psre/m062/ui3d.h>
#include <psre/m067/diag.h>
#include <psre/m030/input.h>
#include <psre/limine.h>
#include <psre/m050/event_loop.h>
#include <psre/serial.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../kernel/src/m049/usb_gui.c" /* the code under test (poll path) */

/* ---- framebuffer / platform stubs ------------------------------------------------------------ */
volatile struct limine_framebuffer_request psre_framebuffer_request;
static uint8_t *pool;
static uint64_t pmm_next = 4096;
static serial_sink_t sink;

void serial_set_sink(serial_sink_t k) {
    sink = k;
}

void serial_write_char(char c) {
    if (sink) {
        sink(c);
    }
}

void serial_write(const char *s) {
    while (*s) {
        serial_write_char(*s++);
    }
}

uint64_t pmm_alloc_contiguous_pages(uint64_t c, uint64_t m) {
    (void)m;
    uint64_t p = pmm_next;
    pmm_next += c * 4096u;
    return p;
}

uint64_t memory_map_hhdm_offset(void) {
    return (uint64_t)(uintptr_t)pool - 4096u;
}

uint64_t psre_pit_ticks(void) {
    return 123456;
}

const char *psre_m007_get_cwd(void) {
    return "/";
}

void psre_m006_execute(const char *l) {
    (void)l;
}

#include <psre/m068/ps2.h>
static psre_m068_status_t s68;

const psre_m068_status_t *psre_m068_get_status(void) {
    return &s68;
}

bool psre_m068_initialize(void) {
    return false;
}

/* ---- xHCI / USB back end stubs (never reached by psre_m049_poll) ----------------------------- */
static psre_m015_status_t s15;
static psre_m022_status_t s22;
static psre_m019_status_t s19;
static psre_m017_status_t s17;
static psre_m018_status_t s18;

const psre_m015_status_t *psre_m015_get_status(void) {
    return &s15;
}

bool psre_m015_initialize(void) {
    return false;
}

bool psre_m016_read_port_status(uint8_t p, uint32_t *sc) {
    (void)p;
    *sc = 0;
    return true;
}

bool psre_m016_reset_port(uint8_t p) {
    (void)p;
    return false;
}

bool psre_m017_disable_slot(uint8_t s) {
    (void)s;
    return true;
}

bool psre_m017_enable_slot(uint8_t p) {
    (void)p;
    return false;
}

const psre_m017_status_t *psre_m017_get_status(void) {
    return &s17;
}

bool psre_m018_enumerate(uint8_t p) {
    (void)p;
    return false;
}

const psre_m018_status_t *psre_m018_get_status(void) {
    return &s18;
}

const psre_m019_status_t *psre_m019_get_status(void) {
    return &s19;
}

bool psre_m019_read_configuration(void) {
    return false;
}

bool psre_m020_activate_configuration(void) {
    return false;
}

bool psre_m021_probe_hid(void) {
    return false;
}

void psre_m022_remove_slot(uint8_t s) {
    (void)s;
}

const psre_m022_status_t *psre_m022_get_status(void) {
    return &s22;
}

bool psre_m025_add_device(void) {
    return false;
}

void psre_m025_remove_slot(uint8_t s) {
    (void)s;
}

void psre_m054_boot_ui_step(const char *t, const char *s) {
    (void)t;
    (void)s;
}

/* ---- M025 (HID source): a scripted FIFO of events -------------------------------------------- */
static psre_m025_status_t s25 = {.initialized = true};
static psre_input_event_t script[16];
static unsigned script_head, script_tail;

const psre_m025_status_t *psre_m025_get_status(void) {
    return &s25;
}

bool psre_m025_poll(uint32_t t) {
    (void)t;
    return false;
}

bool psre_m025_next_event(psre_input_event_t *e) {
    if (script_head == script_tail) {
        return false;
    }
    *e = script[script_head++];
    return true;
}

static void push(psre_input_event_type_t type, uint8_t buttons) {
    psre_input_event_t e = {0};
    e.type = type;
    e.device = PSRE_INPUT_DEVICE_MOUSE;
    e.code = 1u;
    e.buttons = buttons;
    if (script_head == script_tail) {
        script_head = script_tail = 0; /* all delivered: reuse the queue */
    }
    script[script_tail++] = e;
}

/* One complete physical click: press then release, delivered through the real poll path. */
static void click_through_poll(void) {
    push(PSRE_INPUT_MOUSE_BUTTON_DOWN, 1u);
    push(PSRE_INPUT_MOUSE_BUTTON_UP, 0u);
    (void)psre_m049_poll(1u);
}

/* ---- FAT32 / recovery back end stubs (the Recovery Manager only calls them from button actions) */
static bool fat_mounted = false;

bool psre_fat32_is_mounted(void) {
    return fat_mounted;
}

bool psre_fat32_mount_first(void) {
    return false;
}

bool psre_m007_list_dir(const char *p) {
    (void)p;
    return false;
}

bool psre_m007_stat(const char *p) {
    (void)p;
    return false;
}

bool psre_m007_crc32(const char *p) {
    (void)p;
    return false;
}

bool psre_m008_recover(const char *p) {
    (void)p;
    return false;
}

void psre_m008_workspace_info(void) {
}

void psre_m008_manifest(void) {
}

bool psre_m008_export_serial(void) {
    return false;
}

bool psre_m009_queue_add(const char *p) {
    (void)p;
    return false;
}

void psre_m009_queue_list(void) {
}

void psre_m009_queue_manifest(void) {
}

void psre_m009_queue_clear(void) {
}

bool psre_m009_queue_get_info(uint32_t *c, uint32_t *b) {
    *c = 0;
    *b = 0;
    return true;
}

bool psre_m009_export_begin(void) {
    return false;
}

bool psre_m009_export_step(uint32_t a, uint32_t *d, uint32_t *t, uint32_t *f, bool *c) {
    (void)a;
    (void)d;
    (void)t;
    (void)f;
    (void)c;
    return false;
}

void psre_m009_export_cancel(void) {
}

bool psre_m007_read_dir(const char *path, psre_m007_dir_entry_t *e, uint32_t cap, uint32_t *count,
                        uint32_t *total) {
    static const char *names[] = {"EFI",         "BOOT",         "DOCS",       "KERNEL.BIN", "README.TXT",
                                  "LOG_M056.MD", "PHOTO001.JPG", "NOTES.TXT",  "BACKUP.ZIP", "CONFIG.SYS",
                                  "SETUP.EXE",   "DATA.CSV",     "REPORT.PDF", "TODO.TXT"};
    if (!fat_mounted) {
        return false;
    }
    if (strcmp(path, "/DOCS") == 0) {
        *count = *total = cap ? 1u : 0u;
        memset(&e[0], 0, sizeof(e[0]));
        strncpy(e[0].name, "Quarterly Report 2026.docx", sizeof(e[0].name) - 1);
        e[0].size = 45000;
        e[0].attributes = 0x20;
        return true;
    }
    if (strcmp(path, "/") != 0) {
        return false;
    }
    uint32_t n = sizeof(names) / sizeof(names[0]);
    *count = n < cap ? n : cap;
    *total = n;
    for (uint32_t i = 0; i < *count; ++i) {
        memset(&e[i], 0, sizeof(e[i]));
        strncpy(e[i].name, names[i], sizeof(e[i].name) - 1);
        e[i].size = (i < 3) ? 0u : (i + 1u) * 1234u;
        e[i].attributes = (i < 3) ? 0x10u : 0x20u;
    }
    return true;
}

uint32_t psre_fs_scan_volumes(psre_fs_volume_info_t *out, uint32_t cap) {
    static const psre_fs_volume_info_t v[2] = {
        {.fs = 2, .letter = 'C', .sectors = 250000000ull, .label = "Windows"},
        {.fs = 1, .letter = 'D', .sectors = 64000000ull, .label = "USB"}};
    for (uint32_t i = 0; i < 2 && i < cap; ++i) {
        out[i] = v[i];
        out[i].mounted = fat_mounted && i == 0;
    }
    return 2;
}

bool psre_fs_mount_scanned(uint32_t index) {
    fat_mounted = index == 0;
    return fat_mounted;
}

bool psre_m009_queue_get_entry(uint32_t i, psre_m009_queue_entry_t *out) {
    (void)i;
    (void)out;
    return false;
}

bool psre_m009_queue_export(void) {
    return false;
}

/* ---- Malware Scan (M073/M074) support: the scanner runs on a sample drive served by tests/m073/fakefs.c */
#include <psre/m073/scan.h>
#include <psre/m074/scan_app.h>
void fakefs_set_root(const char *dir);

void *psre_m073_alloc(uint64_t bytes) {
    return malloc(bytes);
}

void psre_m073_free(void *block, uint64_t bytes) {
    (void)bytes;
    free(block);
}

void psre_scan_schedule(void) {
}

bool psre_m050_register(psre_m050_task_fn fn, void *context, uint32_t period, psre_m050_task_id_t *id) {
    (void)fn;
    (void)context;
    (void)period;
    *id = 0;
    return true;
}

static void key(uint8_t code, char ch) {
    psre_input_event_t e = {
        .type = PSRE_INPUT_KEY_DOWN, .device = PSRE_INPUT_DEVICE_KEYBOARD, .code = code, .character = ch};
    (void)psre_m074_handle_event(&e);
}

static void click_at(int x, int y) {
    psre_m034_status_t *wm = (psre_m034_status_t *)psre_m034_get_status();
    wm->cursor_x = x;
    wm->cursor_y = y;
    push(PSRE_INPUT_MOUSE_BUTTON_DOWN, 1u);
    push(PSRE_INPUT_MOUSE_BUTTON_UP, 0u);
    (void)psre_m049_poll(1u);
}

#define CHECK(c)                                                      \
    do {                                                              \
        if (!(c)) {                                                   \
            printf("FAIL (%dx%d) line %d: %s\n", W, H, __LINE__, #c); \
            return 1;                                                 \
        }                                                             \
    } while (0)

static bool inside(const psre_m042_rect_t *r, int32_t cw, int32_t ch) {
    return r->w >= 0 && r->h >= 0 && r->x >= 0 && r->y >= 0 && r->x + r->w <= cw && r->y + r->h <= ch;
}

static bool disjoint(const psre_m042_rect_t *a, const psre_m042_rect_t *b) {
    return !a->w || !b->w || a->x + a->w <= b->x || b->x + b->w <= a->x || a->y + a->h <= b->y ||
           b->y + b->h <= a->y;
}

/* The explorer's regions are inside the client area and do not overlap each other. */
static bool layout_ok(const psre_m042_layout_t *L, int32_t cw, int32_t ch) {
    const psre_m042_rect_t *parts[] = {&L->back,   &L->forward, &L->up,   &L->refresh, &L->address,
                                       &L->search, &L->nav,     &L->list, &L->status};
    unsigned n = sizeof parts / sizeof parts[0];
    for (unsigned i = 0; i < n; ++i) {
        if (!inside(parts[i], cw, ch)) {
            return false;
        }
        for (unsigned j = i + 1; j < n; ++j) {
            if (!disjoint(parts[i], parts[j])) {
                return false;
            }
        }
    }
    for (unsigned i = 0; i < PSRE_M042_COMMANDS; ++i) {
        if (L->commands[i].x + L->commands[i].w > cw - 4) {
            break; /* commands that do not fit are not shown */
        }
        if (!inside(&L->commands[i], cw, ch) || L->commands[i].y < L->toolbar.h ||
            L->commands[i].y + L->commands[i].h > L->nav.y) {
            return false;
        }
    }
    return L->visible_rows >= 3u;
}

/* PSRE_DUMP_DIR=dir: save the screen as dir/explorer-WxH-name.ppm for a visual check. */
static void dump(uint8_t *vram, int W, int H, const char *name) {
    const char *dir = getenv("PSRE_DUMP_DIR");
    if (!dir) {
        return;
    }
    psre_m067_hide(); /* no USB in the test: the diagnostics panel would cover the screenshot */
    (void)psre_m035_render();
    char path[512];
    snprintf(path, sizeof path, "%s/explorer-%dx%d-%s.ppm", dir, W, H, name);
    FILE *f = fopen(path, "wb");
    if (!f) {
        return;
    }
    fprintf(f, "P6 %d %d 255\n", W, H);
    for (int i = 0; i < W * H; ++i) {
        uint8_t px[3] = {vram[i * 4 + 2], vram[i * 4 + 1], vram[i * 4]};
        fwrite(px, 1, 3, f);
    }
    fclose(f);
}

int main(int argc, char **argv) {
    const int W = argc > 2 ? atoi(argv[1]) : 1024, H = argc > 2 ? atoi(argv[2]) : 768;
    fat_mounted = argc > 3 ? atoi(argv[3]) != 0 : true;
    uint8_t *vram = calloc(1, (size_t)W * H * 4);
    pool = calloc(1, 3 * ((size_t)W * H * 4 + 4096));
    static struct limine_framebuffer f;
    static struct limine_framebuffer *fp[1];
    static struct limine_framebuffer_response r;
    f = (struct limine_framebuffer){.address = vram,
                                    .width = (uint64_t)W,
                                    .height = (uint64_t)H,
                                    .pitch = (uint64_t)W * 4,
                                    .bpp = 32,
                                    .memory_model = LIMINE_FRAMEBUFFER_MODEL_RGB,
                                    .red_mask_size = 8,
                                    .red_mask_shift = 16,
                                    .green_mask_size = 8,
                                    .green_mask_shift = 8,
                                    .blue_mask_size = 8,
                                    .blue_mask_shift = 0};
    fp[0] = &f;
    r = (struct limine_framebuffer_response){1, 1, fp};
    psre_framebuffer_request.response = &r;
    CHECK(psre_m031_initialize());
    CHECK(psre_m030_initialize_headless());
    CHECK(psre_m034_initialize());
    CHECK(psre_m035_initialize());
    st.initialized = true;
    st.gui_ready = true;

    click_at(40, H - 15); /* the PSRE button */
    CHECK(psre_m035_get_status()->start_menu_open);
    int menu_y = H - 30 - 30 * 7 - 8; /* 7 menu rows */
    if (menu_y < 4) {
        menu_y = 4;
    }
    click_at(60, menu_y + 4 + 30 * 4 + 15); /* 5th row: File Explorer */
    CHECK(psre_m035_get_status()->app_launches == 1u);
    CHECK(!psre_m035_get_status()->start_menu_open);
    CHECK(psre_m034_get_status()->window_count == 1u);
    const psre_m042_status_t *ex = psre_m042_get_status();
    CHECK(ex->initialized);

    psre_m038_container_info_t ci;
    CHECK(psre_m038_get_container(ex->container, &ci) && ci.used);
    psre_m034_window_info_t wi;
    CHECK(psre_m034_get_window(ci.window, &wi));
    /* the explorer paints its whole client area itself: no window body text underneath */
    CHECK(wi.text[0] == 0);
    /* sized for this screen: inside it, above the taskbar, ~80% of the width (640..1180 px) */
    CHECK(wi.x >= 0 && wi.y >= 0 && wi.x + wi.width <= W && wi.y + wi.height <= H - 30);
    int32_t want_w = W * 80 / 100;
    want_w = want_w < 640 ? 640 : want_w > 1180 ? 1180 : want_w;
    if (want_w > W - 40) {
        want_w = W - 40;
    }
    CHECK(wi.width == want_w);
    psre_m042_layout_t L;
    int32_t cw, chh;
    CHECK(psre_m042_get_layout(&L) && psre_m038_get_client_size(ex->container, &cw, &chh));
    CHECK(layout_ok(&L, cw, chh));
    printf("  %dx%d -> File Explorer window %dx%d, %u rows, nav %s, labels %s\n", W, H, wi.width, wi.height,
           (unsigned)L.visible_rows, L.nav.w ? "yes" : "no", L.command_labels ? "yes" : "no");
    CHECK(psre_m035_render());
    const int ox = wi.x + 2, oy = wi.y + 24;
    if (fat_mounted) {
        /* the mounted drive opens at its root: folders first (BOOT, DOCS, EFI), then the files */
        CHECK(ex->view == PSRE_M042_FILES && ex->item_count == 14u &&
              strcmp(ex->status_text, "14 items") == 0);
        psre_m042_item_t it;
        CHECK(psre_m042_get_item(0, &it) && strcmp(it.name, "BOOT") == 0 && it.directory);
        CHECK(psre_m042_get_item(1, &it) && strcmp(it.name, "DOCS") == 0);
        dump(vram, W, H, "root");
        /* a real double-click through the input stack (the stub clock never advances) opens DOCS */
        int row1 = oy + L.rows.y + L.row_height + L.row_height / 2;
        click_at(ox + L.list.x + 60, row1);
        CHECK(ex->selected_valid && ex->selected_index == 1u);
        click_at(ox + L.list.x + 60, row1);
        CHECK(strcmp(ex->path, "/DOCS") == 0 && ex->item_count == 1u);
        click_at(ox + L.list.x + 60, oy + L.rows.y + L.row_height / 2);
        CHECK(ex->selected_valid && psre_m042_command_enabled(PSRE_M042_CMD_QUEUE_ADD));
        CHECK(psre_m035_render());
        dump(vram, W, H, "docs");
        /* Back in the toolbar returns to the root */
        click_at(ox + L.back.x + L.back.w / 2, oy + L.back.y + L.back.h / 2);
        /* only one window: the click on Back must not also hit the desktop icon underneath it */
        CHECK(psre_m034_get_status()->window_count == 1u);
        CHECK(strcmp(ex->path, "/") == 0);
    } else {
        /* nothing mounted: "This PC" lists the drives; a double-click on a drive opens it */
        CHECK(ex->view == PSRE_M042_THIS_PC && ex->item_count == 2u);
        CHECK(psre_m035_render());
        dump(vram, W, H, "this-pc");
        int tx = ox + L.list.x + 40, ty = oy + L.list.y + 14 + 22 + 10;
        click_at(tx, ty);
        click_at(tx, ty);
        CHECK(fat_mounted && ex->view == PSRE_M042_FILES && ex->item_count == 14u);
    }

    /* resizing the window keeps every region inside and separate, and the explorer still paints */
    const int32_t sizes[4][2] = {{W - 60, H - 120}, {620, 360}, {560, 330}, {W - 40, H - 60}};
    for (unsigned k = 0; k < 4u; ++k) {
        int32_t nw = sizes[k][0] < W ? sizes[k][0] : W, nh = sizes[k][1] < H - 30 ? sizes[k][1] : H - 30;
        if (nw < 560) {
            nw = 560;
        }
        if (nh < 330) {
            nh = 330;
        }
        CHECK(psre_m034_set_size(ci.window, nw, nh));
        CHECK(psre_m042_relayout() && psre_m042_get_layout(&L));
        CHECK(psre_m038_get_client_size(ex->container, &cw, &chh) && layout_ok(&L, cw, chh));
        CHECK(psre_m035_render());
        CHECK(ex->scroll + ex->visible_rows >= ex->item_count || ex->visible_rows == L.visible_rows);
    }

    /* Malware Scan: opens from the 7th Start menu row, runs a quick scan, lists the findings */
    if (getenv("PSRE_SCAN_DRIVE")) {
        fakefs_set_root(getenv("PSRE_SCAN_DRIVE"));
        click_at(40, H - 15);
        CHECK(psre_m035_get_status()->start_menu_open);
        click_at(60, menu_y + 4 + 30 * 6 + 15);
        const psre_m074_status_t *ms = psre_m074_get_status();
        CHECK(ms->initialized && psre_m034_get_status()->window_count == 2u);
        psre_m038_container_info_t mci;
        psre_m034_window_info_t mw;
        CHECK(psre_m038_get_container(ms->container, &mci) && psre_m034_get_window(mci.window, &mw));
        CHECK(mw.text[0] == 0 && mw.focused);
        CHECK(mw.x >= 0 && mw.y >= 0 && mw.x + mw.width <= W && mw.y + mw.height <= H - 30);
        CHECK(psre_m035_render());
        dump(vram, W, H, "scan-ready");
        int32_t box[4];
        CHECK(psre_m074_get_box(PSRE_M074_BOX_QUICK, box));
        CHECK(box[0] >= mw.x && box[1] >= mw.y && box[0] + box[2] <= mw.x + mw.width);
        click_at(box[0] + box[2] / 2, box[1] + box[3] / 2); /* Quick scan */
        CHECK(psre_scan_busy());
        CHECK(psre_m035_render()); /* paints while scanning */
        for (int guard = 0; psre_scan_step(5) && guard < 100000; ++guard) {
        }
        CHECK(psre_scan_get_status()->state == PSRE_SCAN_DONE);
        CHECK(psre_scan_get_status()->by_severity[PSRE_SEV_HIGH] >= 9u);
        uint32_t important = psre_m074_visible_count();
        CHECK(important >= 15u);
        key(0x51, 0); /* Down: select the first finding */
        CHECK(ms->selected == 0u);
        CHECK(psre_m035_render());
        dump(vram, W, H, "scan-results");
        /* "Show low and info findings" lists more */
        CHECK(psre_m074_get_box(PSRE_M074_BOX_LIST, box) && box[3] >= 3 * 20); /* at least 3 rows */
        CHECK(psre_m074_get_box(PSRE_M074_BOX_SHOW_ALL, box) && box[1] + box[3] <= mw.y + mw.height);
        click_at(box[0] + 4, box[1] + box[3] / 2);
        CHECK(ms->show_all && psre_m074_visible_count() > important);
        /* typing a folder and pressing Enter scans it */
        CHECK(psre_m074_get_box(PSRE_M074_BOX_FOLDER, box) && box[0] + box[2] <= mw.x + mw.width);
        click_at(box[0] + box[2] - 20, box[1] + box[3] / 2);
        CHECK(ms->folder_focus);
        for (int i = 0; i < 40; ++i) {
            key(0x2A, 0); /* Backspace */
        }
        const char *dl = "C:\\Users\\bob\\Downloads";
        for (const char *c = dl; *c; ++c) {
            key(0x04, *c);
        }
        CHECK(strcmp(ms->folder, dl) == 0);
        key(0x28, 0); /* Enter */
        for (int guard = 0; psre_scan_step(5) && guard < 100000; ++guard) {
        }
        CHECK(psre_scan_get_status()->mode == PSRE_SCAN_FOLDER && psre_scan_finding_count() == 5u);
        CHECK(psre_m035_render());
        dump(vram, W, H, "scan-folder");
        printf("  %dx%d -> Malware Scan window %dx%d, %u findings listed\n", W, H, mw.width, mw.height,
               (unsigned)important);
    }

    printf("M042 GUI launch %dx%d: PASS (File Explorer opens from the PSRE menu)\n", W, H);
    return 0;
}
