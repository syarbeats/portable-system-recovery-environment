/* Host test: USB hot-plug (wireless receiver plugged in after boot), unplug and replug. */
#include <psre/m049/usb_gui.h>
#include <psre/m015/xhci_init.h>
#include <psre/m016/usb_ports.h>
#include <psre/m017/usb_enum.h>
#include <psre/m018/usb_enumerate.h>
#include <psre/m019/usb_config.h>
#include <psre/m020/usb_device.h>
#include <psre/m021/hid.h>
#include <psre/m022/interrupt.h>
#include <psre/m025/input.h>
#include <psre/m030/input.h>
#include <psre/m031/framebuffer.h>
#include <psre/m034/window.h>
#include <psre/m035/shell.h>
#include <psre/m054/boot_ui.h>
#include <psre/m003/pit.h>
#include <psre/m068/ps2.h>
static psre_m025_status_t in25;
static psre_m068_status_t ps2_stub_status;
static bool ps2_stub_found;
static int ps2_init_calls;

bool psre_m068_initialize(void) {
    ++ps2_init_calls;
    if (ps2_stub_found) {
        in25.external_keyboard = in25.external_mouse = true;
        in25.initialized = true;
    }
    return ps2_stub_found;
}

const psre_m068_status_t *psre_m068_get_status(void) {
    return &ps2_stub_status;
}

#include <stdio.h>
#include <string.h>

enum {
    NONE = 0,
    KBD,
    MOUSE,
    FLASH
};

static uint8_t dev[16];
static int enum_calls, boot_steps, disable_calls, removed_slot_m25, removed_slot_m22, attach_calls;
static uint8_t last_enum_type;
static uint8_t slot_of_kbd, slot_of_mouse;
static uint8_t fail_count[16];
static uint64_t fake_ticks;
static psre_m019_status_t cfg19;

uint64_t psre_pit_ticks(void) {
    return ++fake_ticks;
}

const psre_m019_status_t *psre_m019_get_status(void) {
    return &cfg19;
}

static psre_m015_status_t hc = {.state = PSRE_M015_STATE_RUNNING, .max_ports = 8};
static psre_m018_status_t m18;
static psre_m035_status_t gui = {.initialized = true};
static psre_m031_framebuffer_t fb = {.available = true};

void serial_write(const char *s) {
    (void)s;
}

void serial_write_char(char c) {
    (void)c;
}

bool psre_m015_initialize(void) {
    return true;
}

const psre_m015_status_t *psre_m015_get_status(void) {
    return &hc;
}

bool psre_m016_reset_port(uint8_t p) {
    return p < 16 && dev[p] != NONE;
}

bool psre_m016_read_port_status(uint8_t p, uint32_t *sc) {
    *sc = (p < 16 && dev[p] != NONE) ? 1u : 0u;
    return true;
}

static psre_m017_status_t m17s;

const psre_m017_status_t *psre_m017_get_status(void) {
    return &m17s;
}

bool psre_m017_enable_slot(uint8_t p) {
    (void)p;
    return true;
}

bool psre_m017_disable_slot(uint8_t s) {
    (void)s;
    ++disable_calls;
    return true;
}

bool psre_m018_enumerate(uint8_t p) {
    ++enum_calls;
    if (fail_count[p]) {
        --fail_count[p];
        m18.failure_stage = 5;
        m18.completion_code = 5;
        return false;
    }
    last_enum_type = dev[p];
    m18.slot_id = p;
    m18.port = p;
    m18.address_assigned = true;
    m18.descriptor_read = true;
    m18.speed_id = 2;
    m18.vendor_id = (uint16_t)(0x1000 + p);
    m18.product_id = (uint16_t)(0x2000 + dev[p]);
    memset(&cfg19, 0, sizeof cfg19);
    cfg19.interface_count = 1;
    cfg19.interfaces[0].class_code = (dev[p] == FLASH) ? 8 : 3;
    return true;
}

const psre_m018_status_t *psre_m018_get_status(void) {
    return &m18;
}

bool psre_m019_read_configuration(void) {
    return true;
}

bool psre_m020_activate_configuration(void) {
    return true;
}

bool psre_m021_probe_hid(void) {
    return last_enum_type == KBD || last_enum_type == MOUSE;
}

bool psre_m025_add_device(void) {
    if (last_enum_type == KBD && !in25.keyboard_active) {
        in25.keyboard_active = true;
        slot_of_kbd = m18.slot_id;
    }
    if (last_enum_type == MOUSE && !in25.mouse_active) {
        in25.mouse_active = true;
        slot_of_mouse = m18.slot_id;
    }
    in25.initialized = in25.keyboard_active || in25.mouse_active;
    return in25.initialized;
}

void psre_m025_remove_slot(uint8_t s) {
    removed_slot_m25 = s;
    if (in25.keyboard_active && slot_of_kbd == s) {
        in25.keyboard_active = false;
    }
    if (in25.mouse_active && slot_of_mouse == s) {
        in25.mouse_active = false;
    }
}

const psre_m025_status_t *psre_m025_get_status(void) {
    return &in25;
}

void psre_m022_remove_slot(uint8_t s) {
    removed_slot_m22 = s;
}

bool psre_m030_initialize(void) {
    return in25.initialized;
}

bool psre_m030_attach_source(void) {
    ++attach_calls;
    return in25.initialized;
}

const psre_m031_framebuffer_t *psre_m031_get(void) {
    return &fb;
}

bool psre_m034_initialize(void) {
    return true;
}

bool psre_m035_initialize(void) {
    return true;
}

const psre_m035_status_t *psre_m035_get_status(void) {
    return &gui;
}

bool psre_m035_handle_event(const psre_input_event_t *e) {
    (void)e;
    return false;
}

bool psre_m030_poll(uint32_t t) {
    (void)t;
    return false;
}

bool psre_m030_next_event(psre_input_event_t *e) {
    (void)e;
    return false;
}

void psre_m054_boot_ui_step(const char *t, const char *s) {
    (void)t;
    (void)s;
    ++boot_steps;
}

#define CHECK(c)                                        \
    do {                                                \
        if (!(c)) {                                     \
            printf("FAIL line %d: %s\n", __LINE__, #c); \
            return 1;                                   \
        }                                               \
    } while (0)
#ifdef PS2_ONLY
int main(void) {
    /* a PC with NO usable USB input but a PS/2 keyboard and mouse: the desktop must start with input */
    ps2_stub_found = true;
    ps2_stub_status =
        (psre_m068_status_t){.controller_present = true, .keyboard_present = true, .mouse_present = true};
    CHECK(psre_m049_initialize());
    CHECK(ps2_init_calls == 1);
    CHECK(psre_m049_get_status()->initialized && psre_m049_get_status()->gui_ready);
    CHECK(psre_m049_get_status()->keyboard_ready && psre_m049_get_status()->mouse_ready);
    puts("M049 PS/2-only host test: PASS");
    return 0;
}
#else
int main(void) {
    /* boot with no USB input device at all: desktop would start headless */
    CHECK(!psre_m049_initialize());
    CHECK(ps2_init_calls == 1); /* USB found nothing: PS/2 was checked once */
    CHECK(psre_m049_get_status()->controller_ready && !psre_m049_get_status()->initialized);
    int steps_after_boot = boot_steps;
    CHECK(steps_after_boot > 0);
    CHECK(!psre_m049_rescan() && enum_calls == 0);

    /* wireless receiver (mouse) plugged in after boot */
    dev[3] = MOUSE;
    CHECK(psre_m049_rescan());
    CHECK(enum_calls == 1 && attach_calls == 1);
    CHECK(psre_m049_get_status()->initialized && psre_m049_get_status()->gui_ready &&
          psre_m049_get_status()->mouse_ready);
    CHECK(!psre_m049_get_status()->keyboard_ready);
    CHECK(boot_steps == steps_after_boot); /* nothing drawn over the running desktop */
    CHECK(psre_m049_get_status()->hotplug_added == 1);

    /* an examined connection is not enumerated again */
    CHECK(!psre_m049_rescan() && !psre_m049_rescan() && enum_calls == 1);

    /* a flash drive: examined once, not retried every rescan */
    dev[4] = FLASH;
    CHECK(!psre_m049_rescan());
    CHECK(enum_calls == 2);
    CHECK(!psre_m049_rescan() && !psre_m049_rescan() && enum_calls == 2);

    /* keyboard dongle plugged in: now both are active */
    dev[5] = KBD;
    CHECK(psre_m049_rescan());
    CHECK(enum_calls == 3);
    CHECK(psre_m049_get_status()->keyboard_ready && psre_m049_get_status()->mouse_ready);
    /* with both present but no USB drive yet, a new device is still examined once (it could be a stick);
       a second keyboard adds nothing and is not looked at again */
    dev[6] = KBD;
    CHECK(!psre_m049_rescan());
    CHECK(enum_calls == 4);
    CHECK(!psre_m049_rescan() && enum_calls == 4);

    /* unplug the mouse receiver: its endpoints are dropped and the slot freed */
    dev[3] = NONE;
    CHECK(!psre_m049_rescan());
    CHECK(removed_slot_m25 == 3 && removed_slot_m22 == 3 && disable_calls == 1);
    CHECK(!psre_m049_get_status()->mouse_ready && psre_m049_get_status()->keyboard_ready);
    CHECK(psre_m049_get_status()->hotplug_removed == 1);

    /* plug a (different) mouse into the same port: picked up again */
    dev[3] = MOUSE;
    CHECK(psre_m049_rescan());
    CHECK(psre_m049_get_status()->mouse_ready);
    CHECK(attach_calls == 1); /* router attached only once */
    CHECK(boot_steps == steps_after_boot);
    /* ---- per-port records ---- */
    const psre_m049_port_info_t *pi = psre_m049_get_port_info(3);
    CHECK(pi && pi->result == PSRE_M049_PORT_INPUT && pi->mouse && !pi->keyboard && pi->speed_id == 2 &&
          pi->vendor_id == 0x1003);
    CHECK(psre_m049_get_port_info(4)->result == PSRE_M049_PORT_NOT_HID); /* the flash drive */
    CHECK(psre_m049_get_port_info(5)->keyboard && psre_m049_get_port_info(0) == 0 &&
          psre_m049_port_count() == 8);

    /* ---- a device that fails the first attempts (typical for low-speed devices after reset) ---- */
    dev[3] = NONE;
    CHECK(!psre_m049_rescan()); /* mouse unplugged: mouse missing again */
    dev[7] = MOUSE;
    fail_count[7] = 3;
    int e0 = enum_calls;
    CHECK(!psre_m049_rescan()); /* attempts 1+2 fail */
    CHECK(enum_calls == e0 + 2 && psre_m049_get_port_info(7)->result == PSRE_M049_PORT_FAIL_ADDRESS &&
          psre_m049_get_port_info(7)->tries == 2);
    CHECK(psre_m049_rescan()); /* attempt 3 fails, attempt 4 works */
    CHECK(psre_m049_get_port_info(7)->result == PSRE_M049_PORT_INPUT &&
          psre_m049_get_port_info(7)->tries == 4);
    CHECK(psre_m049_get_status()->mouse_ready);
    /* ---- a device that never works: tried four times in total, then left alone ---- */
    dev[7] = NONE;
    CHECK(!psre_m049_rescan()); /* mouse missing again */
    dev[8] = MOUSE;
    fail_count[8] = 99;
    e0 = enum_calls;
    for (int i = 0; i < 6; ++i) {
        (void)psre_m049_rescan();
    }
    CHECK(enum_calls == e0 + 4 && psre_m049_get_port_info(8)->tries == 4);
    CHECK(psre_m049_get_port_info(8)->result == PSRE_M049_PORT_FAIL_ADDRESS);
    CHECK(psre_m049_get_port_info(8)->fail_stage == 5 &&
          psre_m049_get_port_info(8)->completion_code == 5); /* why it failed is kept */
    dev[8] = NONE;
    (void)psre_m049_rescan();
    CHECK(psre_m049_get_port_info(8)->result == PSRE_M049_PORT_EMPTY &&
          psre_m049_get_port_info(8)->tries == 0);
    puts("M049 hot-plug host test: PASS");
    return 0;
}
#endif
