/* Integration regression: the real GUI stack (M031-M040, M061, M062) on a fake framebuffer.
   Catches (1) GUI init reporting failure because a drawing primitive returned false (this made M049
   discard working USB input), (2) out-of-bounds drawing at unusual resolutions (run under ASan). */
#include <psre/m031/framebuffer.h>
#include <psre/m033/font.h>
#include <psre/m034/window.h>
#include <psre/m035/shell.h>
#include <psre/m036/app.h>
#include <psre/m038/container.h>
#include <psre/m061/terminal.h>
#include <psre/m062/ui3d.h>
#include <psre/m067/diag.h>
#include <psre/m015/xhci_init.h>
#include <psre/m022/interrupt.h>
#include <psre/m025/input.h>
#include <psre/m049/usb_gui.h>
#include <psre/m030/input.h>
#include <psre/limine.h>
#include <psre/serial.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static uint64_t fake_ticks = 123456;

uint64_t psre_pit_ticks(void) {
    return fake_ticks;
}

const char *psre_m007_get_cwd(void) {
    return "/";
}

void psre_m006_execute(const char *l) {
    serial_write(l[0] == 'l' ? "A.TXT  B.TXT\n" : "Unknown command.\n");
}

static psre_m030_status_t in = {.initialized = true};

const psre_m030_status_t *psre_m030_get_status(void) {
    return &in;
}

bool psre_m030_subscribe(uint8_t m, psre_m030_event_callback_t cb, void *c, psre_m030_subscription_t *id) {
    (void)m;
    (void)cb;
    (void)c;
    *id = 0;
    return true;
}

bool psre_m030_unsubscribe(psre_m030_subscription_t id) {
    (void)id;
    return true;
}

static psre_m015_status_t s15 = {.controller_found = true,
                                 .controller_running = true,
                                 .vendor_id = 0x8086,
                                 .device_id = 0x1E31,
                                 .max_ports = 8,
                                 .max_slots = 32};
static psre_m025_status_t s25;
static psre_m022_status_t s22;
static psre_m049_port_info_t pinfo[9];

const psre_m015_status_t *psre_m015_get_status(void) {
    return &s15;
}

const psre_m025_status_t *psre_m025_get_status(void) {
    return &s25;
}

const psre_m022_status_t *psre_m022_get_status(void) {
    return &s22;
}

uint8_t psre_m049_port_count(void) {
    return 8;
}

const psre_m049_port_info_t *psre_m049_get_port_info(uint8_t p) {
    return p >= 1 && p <= 8 ? &pinfo[p] : 0;
}

bool psre_m016_read_port_status(uint8_t p, uint32_t *sc) {
    *sc = (p == 3) ? 1u : 0u;
    return true;
}

#include <psre/m068/ps2.h>
static psre_m068_status_t s68;

const psre_m068_status_t *psre_m068_get_status(void) {
    return &s68;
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

#define CHECK(c)                                                        \
    do {                                                                \
        if (!(c)) {                                                     \
            printf("FAIL line %d (%s): %s\n", __LINE__, "desktop", #c); \
            return 1;                                                   \
        }                                                               \
    } while (0)

int main(int argc, char **argv) {
    int W = argc > 2 ? atoi(argv[1]) : 1024, H = argc > 2 ? atoi(argv[2]) : 768;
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
    CHECK(psre_m034_initialize());
    CHECK(psre_m035_initialize()); /* regression: used to fail on a primitive returning false */
    CHECK(psre_m035_get_status()->initialized);
    CHECK(psre_m035_render());
    CHECK(psre_m031_enable_backbuffer()); /* as the kernel does at desktop handoff */
    CHECK(psre_m035_render());
    CHECK(psre_m031_present());
    if (W >= 640 && H >= 480) {
        for (int a = 0; a < PSRE_M035_APP_COUNT; ++a) {
            CHECK(psre_m035_launch_app((psre_m035_app_t)a));
        }
    }
    CHECK(psre_m067_visible()); /* no input devices: diagnostics open by themselves */
    CHECK(psre_m035_render());
    psre_m035_toggle_start_menu();
    CHECK(psre_m035_render());
    psre_m035_toggle_start_menu();
    psre_m034_status_t *wm = (psre_m034_status_t *)psre_m034_get_status();
    int xs[] = {0, 1, W / 2, W - 1, W - 6, 3}, ys[] = {0, H - 1, H / 2, 0, H - 30, H - 1};
    for (int i = 0; i < 6; ++i) {
        wm->cursor_x = xs[i];
        wm->cursor_y = ys[i];
        CHECK(psre_m034_render());
    } /* pointer at every edge */
    if (W >= 640 && H >= 480) {
        psre_m061_run_line("ls");
        psre_m061_run_line("help");
    }
    CHECK(psre_m034_render());
    CHECK(psre_m031_present());
    psre_m033_set_ui_large(false);
    CHECK(psre_m034_render());
    psre_m033_set_ui_large(true);
    if (W >= 640 && H >= 480) {
        /* the clock must advance with no input at all */
        int cx = W - 98, cy = H - 30, cw = 90, ch = 22;
        (void)psre_m034_render();
        (void)psre_m031_present();
        uint8_t *snap = malloc((size_t)cw * ch * 4);
        for (int y = 0; y < ch; ++y) {
            memcpy(snap + (size_t)y * cw * 4, vram + ((size_t)(cy + y) * W + cx) * 4, (size_t)cw * 4);
        }
        CHECK(!psre_m035_refresh_clock()); /* same second */
        fake_ticks += 100;
        CHECK(psre_m035_refresh_clock()); /* new second: redraw */
        (void)psre_m031_present();        /* the main loop presents after every task run */
        int changed = 0;
        for (int y = 0; y < ch; ++y) {
            for (int x = 0; x < cw; ++x) {
                if (memcmp(snap + ((size_t)y * cw + x) * 4, vram + ((size_t)(cy + y) * W + cx + x) * 4, 4)) {
                    ++changed;
                }
            }
        }
        CHECK(changed > 10); /* the digits really changed on screen */
        CHECK(!psre_m035_refresh_clock());
        free(snap);
    }
    printf("desktop %dx%d: PASS (draw warnings=%u)\n", W, H, (unsigned)psre_m034_get_status()->draw_warnings);
    return 0;
}
