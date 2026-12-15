/* Regression: "PSRE Recovery Manager" in the PSRE Start menu opened nothing.
   The Recovery Manager lays out 13 action buttons down to y=290, but its window only offered 274px of client
   area. M038 refuses widgets that fall outside the client area, psre_m041_initialize() therefore failed and
   psre_m035_launch_app() silently tore the window down again. The menu even stayed open.

   Real M030 router + M034 WM + M035 shell + M036..M040 + M041 Recovery Manager + M043 + psre_m049_poll() are
   linked (usb_gui.c is #included to mark the GUI ready); only HID events (M025), USB hardware, FAT32 and a
   framebuffer are faked. Usage: test_gui_launch WIDTH HEIGHT */
#include <psre/m031/framebuffer.h>
#include <psre/m033/font.h>
#include <psre/m034/window.h>
#include <psre/m035/shell.h>
#include <psre/m036/app.h>
#include <psre/m038/container.h>
#include <psre/m061/terminal.h>
#include <psre/m041/recovery_manager.h>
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

bool psre_m042_initialize(psre_m038_container_id_t c) {
    (void)c;
    return true;
}

bool psre_m042_preferred_window_size(uint32_t sw, uint32_t sh, int32_t avail, int32_t *w, int32_t *h) {
    (void)sw;
    (void)sh;
    (void)avail;
    (void)w;
    (void)h;
    return false;
} /* shell falls back to its default size */

bool psre_m042_render_window(psre_m034_window_id_t w) {
    (void)w;
    return true;
}

bool psre_m042_handle_event(const psre_input_event_t *e) {
    (void)e;
    return false;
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
bool psre_fat32_is_mounted(void) {
    return false;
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

int main(int argc, char **argv) {
    const int W = argc > 2 ? atoi(argv[1]) : 1024, H = argc > 2 ? atoi(argv[2]) : 768;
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
        menu_y = 4; /* shell layout: first row is "PSRE Recovery Manager" */
    }
    click_at(60, menu_y + 4 + 15);

    CHECK(psre_m035_get_status()->app_launches == 1u); /* the app opened ...                */
    CHECK(!psre_m035_get_status()->start_menu_open);   /* ... and the menu closed           */
    CHECK(psre_m034_get_status()->window_count == 1u); /* a window is on screen             */
    CHECK(psre_m036_get_status()->running_apps == 1u);
    const psre_m041_status_t *rm = psre_m041_get_status();
    CHECK(rm->initialized); /* Recovery Manager GUI came up      */
    psre_m038_container_info_t ci;
    CHECK(psre_m038_get_container(rm->container, &ci) && ci.used);
    CHECK(ci.widget_count == 16u); /* path box, 2 labels, all 13 buttons */

    /* the window is sized for this screen: inside it, above the taskbar, and larger on bigger screens */
    psre_m034_window_info_t wi;
    CHECK(psre_m034_get_window(ci.window, &wi));
    CHECK(wi.x >= 0 && wi.y >= 0 && wi.x + wi.width <= W && wi.y + wi.height <= H - 30);
    CHECK(wi.width <= W - 40 || W <= 560);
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
    CHECK(wi.width == want_w); /* ~55% of the screen, 560..960px   */
    CHECK(wi.height >= 272);   /* room for all rows                */
    /* Window body text is painted UNDER the widgets and shows through their transparent backgrounds: the old
       "RAM workspace: M008 / Multi-file queue: M009 / queue-add PATH ..." block overlapped the labels and the
       gaps between button rows. M041 owns the whole body, so the window itself must carry no text. */
    CHECK(wi.text[0] == 0);
    printf("  %dx%d -> Recovery Manager window %dx%d at (%d,%d)\n", W, H, wi.width, wi.height, wi.x, wi.y);

    /* every widget lies inside the client area, and the 13 buttons do not overlap each other */
    int32_t cw, chh;
    CHECK(psre_m038_get_client_size(rm->container, &cw, &chh));
    int32_t bx[16], by[16], bw[16], bh[16];
    for (unsigned id = 0; id < 16u; ++id) {
        CHECK(psre_m038_get_widget_geometry(rm->container, (psre_m038_widget_id_t)id, &bx[id], &by[id],
                                            &bw[id], &bh[id]));
        CHECK(bx[id] >= 0 && by[id] >= 0 && bx[id] + bw[id] <= cw && by[id] + bh[id] <= chh);
    }
    for (unsigned a = 3; a < 16u; ++a) {
        for (unsigned b = a + 1; b < 16u; ++b) {
            CHECK(bx[a] + bw[a] <= bx[b] || bx[b] + bw[b] <= bx[a] || by[a] + bh[a] <= by[b] ||
                  by[b] + bh[b] <= by[a]);
        }
    }
    /* the longest caption (18 chars = 161px of text) keeps padding inside its button */
    for (unsigned a = 3; a < 16u; ++a) {
        CHECK(bw[a] >= 170);
    }

    /* the buttons inside the window must react too: click "Queue List" (button 6 = widget id 9) */
    CHECK(rm->actions == 0u);
    click_at(wi.x + 2 + bx[9] + bw[9] / 2, wi.y + 2 + 22 + by[9] + bh[9] / 2);
    CHECK(rm->actions == 1u && rm->last_action == PSRE_M041_ACTION_QUEUE_LIST && rm->successes == 1u);

    /* resizing the window and calling relayout re-flows the widgets: still inside, still not overlapping */
    const int32_t resize[3][2] = {{W - 60, H - 120}, {600, 330}, {520, 300}};
    for (unsigned k = 0; k < 3u; ++k) {
        int32_t nw = resize[k][0] < W ? resize[k][0] : W, nh = resize[k][1] < H - 30 ? resize[k][1] : H - 30;
        CHECK(psre_m034_set_size(ci.window, nw, nh));
        CHECK(psre_m041_relayout());
        CHECK(psre_m038_get_client_size(rm->container, &cw, &chh));
        for (unsigned id = 0; id < 16u; ++id) {
            CHECK(psre_m038_get_widget_geometry(rm->container, (psre_m038_widget_id_t)id, &bx[id], &by[id],
                                                &bw[id], &bh[id]));
            CHECK(bx[id] >= 0 && by[id] >= 0 && bx[id] + bw[id] <= cw && by[id] + bh[id] <= chh);
        }
        for (unsigned a = 3; a < 16u; ++a) {
            for (unsigned b = a + 1; b < 16u; ++b) {
                CHECK(bx[a] + bw[a] <= bx[b] || bx[b] + bw[b] <= bx[a] || by[a] + bh[a] <= by[b] ||
                      by[b] + bh[b] <= by[a]);
            }
        }
    }

    printf("M041 GUI launch %dx%d: PASS (Recovery Manager opens from the PSRE menu)\n", W, H);
    return 0;
}
