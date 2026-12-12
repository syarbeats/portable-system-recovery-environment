/* Host test for the on-screen USB/input diagnostics (M067). */
#include <psre/m067/diag.h>
#include <psre/m015/xhci_init.h>
#include <psre/m016/usb_ports.h>
#include <psre/m022/interrupt.h>
#include <psre/m025/input.h>
#include <psre/m030/input.h>
#include <psre/m031/framebuffer.h>
#include <psre/m033/font.h>
#include <psre/m034/window.h>
#include <psre/m049/usb_gui.h>
#include "../common/m062_stub.h"
#include <psre/m068/ps2.h>
static psre_m068_status_t ps2s;

const psre_m068_status_t *psre_m068_get_status(void) {
    return &ps2s;
}

#include <stdio.h>
#include <string.h>

static psre_m015_status_t hc;
static psre_m025_status_t in25;
static psre_m022_status_t ep;
static psre_m030_status_t ip;
static psre_m034_status_t wm;
static psre_m031_framebuffer_t fb = {.available = true, .width = 1024, .height = 768};
static psre_m049_port_info_t ports[9];
static uint8_t connected_mask;

const psre_m015_status_t *psre_m015_get_status(void) {
    return &hc;
}

const psre_m025_status_t *psre_m025_get_status(void) {
    return &in25;
}

const psre_m022_status_t *psre_m022_get_status(void) {
    return &ep;
}

const psre_m030_status_t *psre_m030_get_status(void) {
    return &ip;
}

const psre_m034_status_t *psre_m034_get_status(void) {
    return &wm;
}

const psre_m031_framebuffer_t *psre_m031_get(void) {
    return &fb;
}

uint8_t psre_m049_port_count(void) {
    return 8;
}

const psre_m049_port_info_t *psre_m049_get_port_info(uint8_t p) {
    return p >= 1 && p <= 8 ? &ports[p] : 0;
}

bool psre_m016_read_port_status(uint8_t p, uint32_t *sc) {
    *sc = (connected_mask & (1u << p)) ? 1u : 0u;
    return true;
}

uint8_t psre_m033_ui_line_height(void) {
    return 14;
}

#define CHECK(c)                                        \
    do {                                                \
        if (!(c)) {                                     \
            printf("FAIL line %d: %s\n", __LINE__, #c); \
            return 1;                                   \
        }                                               \
    } while (0)

static bool has(const psre_m067_report_t *r, const char *needle) {
    for (uint8_t i = 0; i < r->count; ++i) {
        if (strstr(r->text[i], needle)) {
            return true;
        }
    }
    return false;
}

static bool hint_has(const psre_m067_report_t *r, const char *needle) {
    for (uint8_t i = r->hint_from; i < r->count; ++i) {
        if (strstr(r->text[i], needle)) {
            return true;
        }
    }
    return false;
}

int main(void) {
    psre_m067_report_t r;
    hc = (psre_m015_status_t){.controller_found = true,
                              .controller_running = true,
                              .vendor_id = 0x8086,
                              .device_id = 0x1E31,
                              .max_ports = 8,
                              .max_slots = 32,
                              .scratchpad_count = 4};
    /* ---- nothing connected ---- */
    psre_m067_build(&r);
    CHECK(r.count >= 6 && r.count <= PSRE_M067_MAX_LINES);
    CHECK(has(&r, "xHCI 8086:1E31") && has(&r, "running") && has(&r, "ports=8 slots=32 scratch=4"));
    CHECK(has(&r, "none (of 8)") && has(&r, "USB keyboard: no") && has(&r, "USB mouse: no"));
    CHECK(hint_has(&r, "No device is visible"));
    CHECK(r.hint_from > 0 && r.hint_from < r.count);
    for (uint8_t i = 0; i < r.count; ++i) {
        CHECK(strlen(r.text[i]) <= PSRE_M067_LINE_CHARS);
    }
    CHECK(psre_m067_problem() && psre_m067_visible()); /* opens by itself */
    /* ---- a device that failed ---- */
    connected_mask = 1u << 3;
    ports[3] = (psre_m049_port_info_t){.result = PSRE_M049_PORT_FAIL_ADDRESS,
                                       .speed_id = 2,
                                       .tries = 4,
                                       .vendor_id = 0x046D,
                                       .product_id = 0xC077};
    psre_m067_build(&r);
    CHECK(has(&r, "ports with a device now: 3 (of 8)") || has(&r, "with a device now: 3 "));
    CHECK(has(&r, "P3 LS 046D:C077  FAIL address device tries 4"));
    CHECK(hint_has(&r, "could not be set up"));
    /* the failing stage and xHCI completion code are shown (what the real-PC photo needed) */
    ports[3] = (psre_m049_port_info_t){.result = PSRE_M049_PORT_FAIL_ADDRESS,
                                       .speed_id = 3,
                                       .tries = 2,
                                       .fail_stage = 5,
                                       .completion_code = 5};
    psre_m067_build(&r);
    CHECK(has(&r, "P3 HS  FAIL reading device descriptor, TRB error (cc 5) tries 2"));
    ports[3] = (psre_m049_port_info_t){.result = PSRE_M049_PORT_FAIL_ADDRESS,
                                       .speed_id = 2,
                                       .tries = 2,
                                       .fail_stage = 4,
                                       .completion_code = 17};
    psre_m067_build(&r);
    CHECK(has(&r, "P3 LS  FAIL Address Device command, parameter error (cc 17) tries 2"));
    for (uint8_t i = 0; i < r.count; ++i) {
        CHECK(strlen(r.text[i]) <= PSRE_M067_LINE_CHARS);
    }
    ports[3] = (psre_m049_port_info_t){0};
    /* ---- keyboard works, mouse missing ---- */
    ports[3] = (psre_m049_port_info_t){0};
    ports[5] = (psre_m049_port_info_t){.result = PSRE_M049_PORT_INPUT,
                                       .speed_id = 3,
                                       .vendor_id = 0x0627,
                                       .product_id = 1,
                                       .keyboard = true};
    connected_mask = 1u << 5;
    in25.keyboard_active = true;
    in25.mouse_active = false;
    in25.keyboard_polls = 12;
    psre_m067_build(&r);
    CHECK(has(&r, "P5 HS 0627:0001  OK keyboard") && has(&r, "USB keyboard: active") &&
          hint_has(&r, "No mouse found"));
    /* ---- both configured, but the mouse never reported ---- */
    in25.mouse_active = true;
    in25.mouse_polls = 0;
    ports[6] = (psre_m049_port_info_t){.result = PSRE_M049_PORT_INPUT,
                                       .speed_id = 2,
                                       .vendor_id = 0x046D,
                                       .product_id = 0xC077,
                                       .mouse = true};
    connected_mask |= 1u << 6;
    psre_m067_build(&r);
    CHECK(psre_m067_problem() && hint_has(&r, "no data yet") && has(&r, "P6 LS 046D:C077  OK mouse"));
    /* ---- PS/2 devices count as working input ---- */
    in25.keyboard_active = false;
    in25.mouse_active = false;
    in25.external_keyboard = true;
    in25.external_mouse = true;
    in25.mouse_polls = 5;
    ps2s = (psre_m068_status_t){
        .controller_present = true, .keyboard_present = true, .mouse_present = true, .mouse_wheel = true};
    psre_m067_build(&r);
    CHECK(!psre_m067_problem() && has(&r, "PS/2 keyboard: yes") && has(&r, "PS/2 mouse: yes (wheel)") &&
          has(&r, "USB keyboard: no"));
    in25.mouse_polls = 0;
    CHECK(psre_m067_problem()); /* PS/2 mouse silent */
    ps2s = (psre_m068_status_t){0};
    in25.external_keyboard = in25.external_mouse = false;
    in25.keyboard_active = true;
    in25.mouse_active = true;
    psre_m067_build(&r);
    CHECK(has(&r, "PS/2 keyboard: no") && has(&r, "(no PS/2 controller)"));
    /* ---- everything works: panel stays closed, F12 can still open it ---- */
    in25.mouse_polls = 250;
    ep.transfer_count = 300;
    ep.timeout_count = 10;
    wm.cursor_x = -5;
    wm.cursor_y = 77;
    ip.events_received = 42;
    psre_m067_build(&r);
    CHECK(!psre_m067_problem());
    CHECK(r.hint_from == r.count);
    CHECK(has(&r, "mouse=250") && has(&r, "cursor=-5,77") && has(&r, "events=42") &&
          has(&r, "transfers=300 timeouts=10"));
    /* the user closed the auto-opened panel earlier: stays closed even if a problem returns */
    psre_m067_hide();
    CHECK(!psre_m067_visible());
    in25.mouse_polls = 0;
    CHECK(psre_m067_problem() && !psre_m067_visible());
    in25.mouse_polls = 250;
    psre_m067_toggle();
    CHECK(psre_m067_visible()); /* F12 opens it although all is well */
    psre_m067_toggle();
    CHECK(!psre_m067_visible()); /* ... and closes it */
    /* ---- drawing and hit test ---- */
    unsigned c0 = m062_stub_calls;
    CHECK(psre_m067_render());
    CHECK(m062_stub_calls == c0); /* hidden: nothing drawn */
    psre_m067_toggle();
    c0 = m062_stub_calls;
    CHECK(psre_m067_render());
    CHECK(m062_stub_calls > c0 + 8);
    psre_m067_build(&r);
    int32_t w = PSRE_M067_LINE_CHARS * 9 + 28, x = 1024 - w - 10;
    CHECK(psre_m067_hit_title(x + 20, 40)); /* title bar */
    CHECK(!psre_m067_hit_title(x + 20, 40 + 60) && !psre_m067_hit_title(x - 30, 40) &&
          !psre_m067_hit_title(5, 5));
    psre_m067_hide();
    CHECK(!psre_m067_hit_title(x + 20, 40)); /* closed panel is not clickable */
    puts("M067 diagnostics host test: PASS");
    return 0;
}
