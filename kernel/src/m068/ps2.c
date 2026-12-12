#include <psre/m068/ps2.h>
#include <psre/m025/input.h>
#include <psre/m029/layout.h>
#include <psre/serial.h>

#define PS2_DATA 0x60u
#define PS2_CMD  0x64u
#define ST_OUT   0x01u
#define ST_IN    0x02u
#define ST_AUX   0x20u
#define ACK      0xFAu
#define SPINS    200000u

static psre_m068_status_t st;
static uint8_t modifiers, leds; /* HID modifier bits, caps-lock LED mask */
static bool down[256], ext_prefix;
static uint8_t skip_bytes; /* rest of the Pause key sequence */
static uint8_t pkt[4], pkt_len, pkt_size;

static uint8_t in(uint16_t p) {
    return psre_m068_port_in(p);
}

static void out(uint16_t p, uint8_t v) {
    psre_m068_port_out(p, v);
}

/* ---- scan set 1 -> HID usage ---------------------------------------------- */
static const uint8_t SET1[0x59] = {
    0,    0x29, 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x2D, 0x2E, 0x2A,
    0x2B, 0x14, 0x1A, 0x08, 0x15, 0x17, 0x1C, 0x18, 0x0C, 0x12, 0x13, 0x2F, 0x30, 0x28, 0xE0,
    0x04, 0x16, 0x07, 0x09, 0x0A, 0x0B, 0x0D, 0x0E, 0x0F, 0x33, 0x34, 0x35, 0xE1, 0x31, 0x1D,
    0x1B, 0x06, 0x19, 0x05, 0x11, 0x10, 0x36, 0x37, 0x38, 0xE5, 0x55, 0xE2, 0x2C, 0x39, 0x3A,
    0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42, 0x43, 0x53, 0x47, 0x5F, 0x60, 0x61, 0x56,
    0x5C, 0x5D, 0x5E, 0x57, 0x59, 0x5A, 0x5B, 0x62, 0x63, 0,    0,    0x64, 0x44, 0x45};

uint8_t psre_m068_scancode_to_usage(uint8_t code, bool ext) {
    if (!ext) {
        return code < sizeof SET1 ? SET1[code] : 0;
    }
    switch (code) {
        case 0x1C:
            return 0x58; /* keypad Enter */
        case 0x1D:
            return 0xE4; /* right Ctrl  */
        case 0x35:
            return 0x54; /* keypad /     */
        case 0x38:
            return 0xE6; /* right Alt   */
        case 0x47:
            return 0x4A; /* Home */
        case 0x48:
            return 0x52; /* Up   */
        case 0x49:
            return 0x4B; /* PgUp */
        case 0x4B:
            return 0x50; /* Left */
        case 0x4D:
            return 0x4F; /* Right*/
        case 0x4F:
            return 0x4D; /* End  */
        case 0x50:
            return 0x51; /* Down */
        case 0x51:
            return 0x4E; /* PgDn */
        case 0x52:
            return 0x49; /* Ins  */
        case 0x53:
            return 0x4C; /* Del  */
        case 0x5B:
            return 0xE3;
        case 0x5C:
            return 0xE7;
        case 0x5D:
            return 0x65; /* GUI keys, menu */
        default:
            return 0;
    }
}

/* ---- controller access ------------------------------------------------------ */
static bool wait_in_clear(void) {
    for (uint32_t i = 0; i < SPINS; ++i) {
        if (!(in(PS2_CMD)&ST_IN)) {
            return true;
        }
    }
    return false;
}

static bool read_byte(uint8_t *v) {
    for (uint32_t i = 0; i < SPINS; ++i) {
        if (in(PS2_CMD)&ST_OUT) {
            *v = in(PS2_DATA);
            return true;
        }
    }
    return false;
}

static bool ctl(uint8_t c) {
    if (!wait_in_clear()) {
        return false;
    }
    out(PS2_CMD, c);
    return true;
}

static bool data(uint8_t d) {
    if (!wait_in_clear()) {
        return false;
    }
    out(PS2_DATA, d);
    return true;
}

static void flush(void) {
    for (uint8_t i = 0; i < 64u && (in(PS2_CMD)&ST_OUT); ++i) {
        (void)in(PS2_DATA);
    }
}

static bool dev_cmd(bool mouse, uint8_t c) { /* send one byte to a device and wait for ACK */
    for (uint8_t retry = 0; retry < 3u; ++retry) {
        if (mouse && !ctl(0xD4u)) {
            return false;
        }
        if (!data(c)) {
            return false;
        }
        uint8_t r;
        if (!read_byte(&r)) {
            return false;
        }
        if (r == ACK) {
            return true;
        }
        if (r != 0xFEu) {
            return false; /* 0xFE = resend */
        }
    }
    return false;
}

static bool mouse_rate(uint8_t r) {
    return dev_cmd(true, 0xF3u) && dev_cmd(true, r);
}

bool psre_m068_initialize(void) {
    st = (psre_m068_status_t){0};
    uint8_t s = in(PS2_CMD);
    if (s == 0xFFu) {
        return false;
    } /* floating bus: no controller */
    st.controller_present = true;
    if (!ctl(0xADu) || !ctl(0xA7u)) {
        ++st.init_errors;
        return false;
    } /* disable both ports */
    flush();
    uint8_t cfg = 0;
    if (!ctl(0x20u) || !read_byte(&cfg)) {
        ++st.init_errors;
        return false;
    }
    cfg = (uint8_t)((cfg | 0x40u) &
                    ~(0x01u | 0x02u | 0x10u | 0x20u)); /* translation on, IRQs off (polling), clocks on */
    if (!ctl(0x60u) || !data(cfg)) {
        ++st.init_errors;
        return false;
    }
    uint8_t r;
    if (ctl(0xAAu) && read_byte(&r) && r == 0x55u) { /* self test may reset the config byte */
        (void)ctl(0x60u);
        (void)data(cfg);
    }
    /* port tests are informative only: some controllers fail them but work */
    if (ctl(0xABu)) {
        (void)read_byte(&r);
    }
    if (ctl(0xA9u)) {
        (void)read_byte(&r);
    }
    (void)ctl(0xAEu); /* enable keyboard port */
    (void)ctl(0xA8u); /* enable mouse port */
    flush();
    /* keyboard */
    if (dev_cmd(false, 0xFFu)) {
        st.keyboard_present = true;
        if (read_byte(&r)) { /* 0xAA self-test pass */
        }
        flush();
        (void)dev_cmd(false, 0xF4u); /* enable scanning */
    }
    /* mouse */
    if (dev_cmd(true, 0xFFu)) {
        st.mouse_present = true;
        if (read_byte(&r)) {
            if (r == 0xAAu) {
                (void)read_byte(&r);
            }
        } /* self-test + device id 0x00 */
        flush();
        (void)dev_cmd(true, 0xF6u); /* defaults */
        if (mouse_rate(200) && mouse_rate(100) && mouse_rate(80) &&
            dev_cmd(true, 0xF2u)) { /* IntelliMouse handshake */
            if (read_byte(&r) && r == 3u) {
                st.mouse_wheel = true;
            }
        }
        (void)mouse_rate(100);
        (void)dev_cmd(true, 0xF4u); /* enable reporting */
    }
    pkt_size = st.mouse_wheel ? 4u : 3u;
    pkt_len = 0;
    flush();
    if (!st.keyboard_present && !st.mouse_present) {
        return false;
    }
    psre_m025_set_external_sources(st.keyboard_present, st.mouse_present);
    psre_m025_set_poll_hook(psre_m068_poll);
    serial_write("[M068] PS/2 input: ");
    serial_write(st.keyboard_present ? "keyboard " : "");
    serial_write(st.mouse_present ? (st.mouse_wheel ? "mouse(wheel)" : "mouse") : "");
    serial_write("\n");
    return true;
}

/* ---- run time -------------------------------------------------------------- */
static bool key_byte(uint8_t b) {
    if (skip_bytes) {
        --skip_bytes;
        return false;
    }
    if (b == 0xE0u) {
        ext_prefix = true;
        return false;
    }
    if (b == 0xE1u) {
        skip_bytes = 5;
        return false;
    } /* Pause key */
    if (b == 0xFAu || b == 0xFEu || b == 0x00u || b == 0xFFu) {
        ext_prefix = false;
        return false;
    }
    bool released = (b & 0x80u) != 0;
    uint8_t usage = psre_m068_scancode_to_usage((uint8_t)(b & 0x7Fu), ext_prefix);
    ext_prefix = false;
    if (!usage) {
        return false;
    }
    if (usage >= 0xE0u) { /* modifier keys only update the modifier byte */
        uint8_t bit = (uint8_t)(1u << (usage - 0xE0u));
        if (released) {
            modifiers = (uint8_t)(modifiers & ~bit);
        } else {
            modifiers = (uint8_t)(modifiers | bit);
        }
        return false;
    }
    ++st.key_events;
    if (released) {
        down[usage] = false;
        psre_m025_inject_key(usage, 1u, modifiers, leds);
        return true;
    }
    if (down[usage]) {
        psre_m025_inject_key(usage, 2u, modifiers, leds);
        return true;
    } /* typematic repeat */
    down[usage] = true;
    if (usage == 0x39u) {
        leds = (uint8_t)(leds ^ PSRE_M029_LED_CAPS_LOCK); /* Caps Lock toggles */
    }
    psre_m025_inject_key(usage, 0u, modifiers, leds);
    return true;
}

static bool mouse_byte(uint8_t b) {
    if (pkt_len == 0 && !(b & 0x08u)) {
        ++st.resyncs;
        return false;
    } /* first byte always has bit 3 set */
    pkt[pkt_len++] = b;
    if (pkt_len < pkt_size) {
        return false;
    }
    pkt_len = 0;
    int16_t dx = (int16_t)pkt[1] - (int16_t)((pkt[0] << 4) & 0x100u);
    int16_t dy = (int16_t)pkt[2] - (int16_t)((pkt[0] << 3) & 0x100u);
    int8_t wheel = 0;
    if (st.mouse_wheel) {
        int8_t z = (int8_t)(pkt[3] & 0x0Fu);
        if (z & 8) {
            z = (int8_t)(z | 0xF0);
        }
        wheel = (int8_t)-z;
    }
    ++st.mouse_packets;
    psre_m025_inject_mouse((uint8_t)(pkt[0] & 7u), dx, (int16_t)-dy,
                           wheel); /* PS/2 Y grows upwards, the screen's downwards */
    return true;
}

bool psre_m068_poll(void) {
    bool any = false;
    for (uint8_t i = 0; i < 64u; ++i) {
        uint8_t s = in(PS2_CMD);
        if (!(s & ST_OUT)) {
            break;
        }
        uint8_t b = in(PS2_DATA);
        if (s & 0xC0u) {
            continue; /* parity / timeout error */
        }
        if (s & ST_AUX) {
            if (st.mouse_present && mouse_byte(b)) {
                any = true;
            }
        } else if (st.keyboard_present && key_byte(b)) {
            any = true;
        }
    }
    return any;
}

const psre_m068_status_t *psre_m068_get_status(void) {
    return &st;
}
