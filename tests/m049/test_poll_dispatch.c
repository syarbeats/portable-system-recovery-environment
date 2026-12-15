/* Regression: clicking the PSRE (Start) button appeared to do nothing.
   psre_m049_poll() let M030 deliver every event to the shell through its subscription and then
   drained the M030 FIFO and handed the very same event to the shell a second time. One click
   toggled the Start menu open and immediately closed again.

   This test links the REAL M030 router, M034 window manager, M035 shell and psre_m049_poll()
   (usb_gui.c is #included so the test can mark the USB/GUI layer ready). Only the HID event source
   (M025) and the xHCI/USB enumeration back end are stubbed. A fake framebuffer is used. */
#include <psre/m031/framebuffer.h>
#include <psre/m033/font.h>
#include <psre/m034/window.h>
#include <psre/m035/shell.h>
#include <psre/m036/app.h>
#include <psre/m038/container.h>
#include <psre/m061/terminal.h>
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

bool psre_m041_initialize(psre_m038_container_id_t c) {
    (void)c;
    return true;
}

bool psre_m041_preferred_window_size(uint32_t sw, uint32_t sh, int32_t avail, int32_t *w, int32_t *h) {
    (void)sw;
    (void)sh;
    (void)avail;
    (void)w;
    (void)h;
    return false;
} /* shell falls back to its default size */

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

#define CHECK(c)                                        \
    do {                                                \
        if (!(c)) {                                     \
            printf("FAIL line %d: %s\n", __LINE__, #c); \
            return 1;                                   \
        }                                               \
    } while (0)

int main(void) {
    const int W = 1024, H = 768;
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
    CHECK(psre_m030_initialize_headless()); /* real router; M034 and M035 subscribe to it */
    CHECK(psre_m034_initialize());
    CHECK(psre_m035_initialize());
    st.initialized = true;
    st.gui_ready = true; /* as after a successful USB bring-up */
    CHECK(!psre_m035_get_status()->start_menu_open);

    /* park the pointer on the PSRE button (x 7..84, y = H-27..H-4) */
    psre_m034_status_t *wm = (psre_m034_status_t *)psre_m034_get_status();
    wm->cursor_x = 40;
    wm->cursor_y = H - 15;

    click_through_poll();
    CHECK(psre_m035_get_status()->start_menu_open); /* the bug: it was closed again here */

    click_through_poll();
    CHECK(!psre_m035_get_status()
               ->start_menu_open); /* a second click closes it: exactly one toggle per click */

    click_through_poll();
    CHECK(psre_m035_get_status()->start_menu_open);

    /* the FIFO must still be drained so it can never fill up and drop input */
    CHECK(psre_m030_get_status()->queue_count == 0u);
    CHECK(st.events_dispatched == 6u);

    printf("M049 poll dispatch: PASS (PSRE button toggles once per click)\n");
    return 0;
}
