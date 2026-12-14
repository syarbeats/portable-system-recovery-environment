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
    (void)path;
    static const char *names[] = {"EFI",         "BOOT",         "DOCS",       "KERNEL.BIN", "README.TXT",
                                  "LOG_M056.MD", "PHOTO001.JPG", "NOTES.TXT",  "BACKUP.ZIP", "CONFIG.SYS",
                                  "SETUP.EXE",   "DATA.CSV",     "REPORT.PDF", "TODO.TXT"};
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

bool psre_m009_queue_get_entry(uint32_t i, psre_m009_queue_entry_t *out) {
    (void)i;
    (void)out;
    return false;
}

bool psre_m009_queue_export(void) {
    return false;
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

typedef struct {
    int32_t x, y, w, h;
} rect_t;

static bool disjoint(rect_t a, rect_t b) {
    return a.x + a.w <= b.x || b.x + b.w <= a.x || a.y + a.h <= b.y || b.y + b.h <= a.y;
}

/* Collect the 13 widgets (ids 0..12) and the table + progress control, then check they are all inside the
   client area and do not overlap each other. */
static bool layout_ok(const psre_m042_status_t *ex, rect_t r[15], int32_t *cw, int32_t *ch) {
    if (!psre_m038_get_client_size(ex->container, cw, ch)) {
        return false;
    }
    for (unsigned id = 0; id < 13u; ++id) {
        if (!psre_m038_get_widget_geometry(ex->container, (psre_m038_widget_id_t)id, &r[id].x, &r[id].y,
                                           &r[id].w, &r[id].h)) {
            return false;
        }
    }
    if (!psre_m040_get_geometry(ex->table, &r[13].x, &r[13].y, &r[13].w, &r[13].h)) {
        return false;
    }
    if (!psre_m040_get_geometry(ex->progress, &r[14].x, &r[14].y, &r[14].w, &r[14].h)) {
        return false;
    }
    for (unsigned i = 0; i < 15u; ++i) {
        if (r[i].w <= 0 || r[i].h <= 0 || r[i].x < 0 || r[i].y < 0 || r[i].x + r[i].w > *cw ||
            r[i].y + r[i].h > *ch) {
            return false;
        }
        for (unsigned j = i + 1u; j < 15u; ++j) {
            if (!disjoint(r[i], r[j])) {
                return false;
            }
        }
    }
    return true;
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
    int menu_y = H - 30 - 30 * 6 - 8;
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
    /* window body text is painted UNDER the widgets and shows through their transparent backgrounds */
    CHECK(wi.text[0] == 0);
    /* sized for this screen: inside it, above the taskbar, ~55% of the width (560..960px) */
    CHECK(wi.x >= 0 && wi.y >= 0 && wi.x + wi.width <= W && wi.y + wi.height <= H - 30);
    int32_t want_w = W * 55 / 100;
    if (want_w < 560) {
        want_w = 560;
    }
    if (want_w > 960) {
        want_w = 960;
    }
    if (want_w > W - 40) {
        want_w = W - 40;
    }
    CHECK(wi.width == want_w);
    /* taller screens show more table rows (6/8/10/12) */
    int want_rows = H >= 900 ? 12 : H >= 720 ? 10 : H >= 600 ? 8 : 6;
    CHECK(ex->page_rows == (uint8_t)want_rows);
    printf("  %dx%d -> File Explorer window %dx%d, %u table rows\n", W, H, wi.width, wi.height,
           (unsigned)ex->page_rows);

    rect_t rc[15];
    int32_t cw, chh;
    CHECK(layout_ok(ex, rc, &cw, &chh));
    /* captions keep padding: 8x8 text is 9px per char minus 1; require 6px each side */
    static const char *names[10] = {"Up",   "Refresh", "Prev",  "Next",   "Queue",
                                    "Open", "Stage",   "Add Q", "Export", "ClearQ"};
    for (unsigned i = 0; i < 10u; ++i) {
        int tw = (int)strlen(names[i]) * 9 - 1;
        CHECK(rc[3 + i].w >= tw + 12);
    }
    /* status line: the whole message, on a label two lines tall */
    CHECK(rc[2].h >= 2 * (int)psre_m033_ui_line_height());
    char msg[128];
    CHECK(psre_m038_get_text(ex->container, 2, msg, sizeof(msg)));
    if (fat_mounted) {
        CHECK(strcmp(msg, "Directory loaded: 14 entries cached / 14 total") ==
              0); /* was cut after "Directory loaded:" */
        CHECK(ex->directory_count == 14u);
        /* paging by page_rows: Next (button 3 = widget 6), then Prev (button 2 = widget 5) */
        CHECK(ex->page == 0u);
        click_at(wi.x + 2 + rc[6].x + rc[6].w / 2, wi.y + 24 + rc[6].y + rc[6].h / 2);
        CHECK(ex->page == 1u);
        click_at(wi.x + 2 + rc[5].x + rc[5].w / 2, wi.y + 24 + rc[5].y + rc[5].h / 2);
        CHECK(ex->page == 0u);
    } else {
        CHECK(strncmp(msg, "Volume not mounted", 18) == 0);
        CHECK(ex->directory_count == 0u);
    }

    /* resizing the window and calling relayout re-flows everything: still inside, still no overlap, page
     * valid */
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
        CHECK(psre_m042_relayout());
        CHECK(layout_ok(ex, rc, &cw, &chh));
        CHECK(ex->page_rows >= 1u && ex->page_rows <= PSRE_M042_MAX_PAGE_ROWS);
        CHECK(ex->page * ex->page_rows < (fat_mounted ? 14u : 1u));
    }

    printf("M042 GUI launch %dx%d: PASS (File Explorer opens from the PSRE menu)\n", W, H);
    return 0;
}
