/* Host test for the PS/2 driver against a fake i8042 with a keyboard and an IntelliMouse. */
#include <psre/m068/ps2.h>
#include <psre/m025/input.h>
#include <psre/m029/layout.h>
#include <psre/serial.h>
#include <stdio.h>
#include <string.h>

/* ---- fake i8042 ---- */
typedef struct {
    uint8_t b;
    bool aux;
} qb_t;

static qb_t q[256];
static int qh, qt;
static bool no_controller, kbd_dev, mouse_dev, wheel_capable = true;
static uint8_t cfg = 0x45, cfg_written;
static bool expect_cfg, expect_mouse_byte, expect_rate;
static uint8_t rates[3];
static int nrates;
static bool mouse_wheel_id, mouse_reporting, kbd_scanning;
static bool port1_enabled, port2_enabled;
static int ctl_log[32], ctl_n;

static void push(uint8_t b, bool aux) {
    q[qt++ & 255] = (qb_t){b, aux};
}

uint8_t psre_m068_port_in(uint16_t p) {
    if (p == 0x64) {
        if (no_controller) {
            return 0xFF;
        }
        return (qh != qt) ? (uint8_t)(0x01 | (q[qh & 255].aux ? 0x20 : 0)) : 0;
    }
    if (p == 0x60) {
        if (qh == qt) {
            return 0;
        }
        return q[qh++ & 255].b;
    }
    return 0xFF;
}

static void mouse_cmd(uint8_t b) {
    if (expect_rate) {
        expect_rate = false;
        rates[nrates++ % 3] = b;
        push(0xFA, true);
        if (nrates >= 3 && rates[(nrates - 3) % 3] == 200 && rates[(nrates - 2) % 3] == 100 &&
            rates[(nrates - 1) % 3] == 80) {
            mouse_wheel_id = wheel_capable;
        }
        return;
    }
    switch (b) {
        case 0xFF:
            push(0xFA, true);
            push(0xAA, true);
            push(0x00, true);
            break;
        case 0xF6:
            push(0xFA, true);
            break;
        case 0xF3:
            expect_rate = true;
            push(0xFA, true);
            break;
        case 0xF2:
            push(0xFA, true);
            push(mouse_wheel_id ? 3 : 0, true);
            break;
        case 0xF4:
            mouse_reporting = true;
            push(0xFA, true);
            break;
        default:
            push(0xFA, true);
    }
}

static void kbd_cmd(uint8_t b) {
    if (b == 0xFF) {
        push(0xFA, false);
        push(0xAA, false);
    } else if (b == 0xF4) {
        kbd_scanning = true;
        push(0xFA, false);
    } else {
        push(0xFA, false);
    }
}

void psre_m068_port_out(uint16_t p, uint8_t v) {
    if (p == 0x64) {
        if (ctl_n < 32) {
            ctl_log[ctl_n++] = v;
        }
        switch (v) {
            case 0x20:
                push(cfg, false);
                break;
            case 0x60:
                expect_cfg = true;
                break;
            case 0xAA:
                push(0x55, false);
                break;
            case 0xAB:
            case 0xA9:
                push(0x00, false);
                break;
            case 0xAD:
                port1_enabled = false;
                break;
            case 0xAE:
                port1_enabled = true;
                break;
            case 0xA7:
                port2_enabled = false;
                break;
            case 0xA8:
                port2_enabled = true;
                break;
            case 0xD4:
                expect_mouse_byte = true;
                break;
            default:
                break;
        }
        return;
    }
    if (p == 0x60) {
        if (expect_cfg) {
            expect_cfg = false;
            cfg = v;
            cfg_written = v;
            return;
        }
        if (expect_mouse_byte) {
            expect_mouse_byte = false;
            if (mouse_dev && port2_enabled) {
                mouse_cmd(v);
            }
            return;
        }
        if (kbd_dev && port1_enabled) {
            kbd_cmd(v);
        }
    }
}

/* ---- M025 / M029 / serial stubs ---- */
static bool ext_kb, ext_ms;
static bool (*hook)(void);

typedef struct {
    uint8_t usage, kind, mods, leds;
} key_t_;

static key_t_ keys[64];
static int nkeys;

typedef struct {
    uint8_t buttons;
    int16_t dx, dy;
    int8_t wheel;
} mouse_t_;

static mouse_t_ mice[64];
static int nmice;

void psre_m025_set_external_sources(bool k, bool m) {
    ext_kb = k;
    ext_ms = m;
}

void psre_m025_set_poll_hook(bool (*h)(void)) {
    hook = h;
}

void psre_m025_inject_key(uint8_t u, uint8_t k, uint8_t m, uint8_t l) {
    if (nkeys < 64) {
        keys[nkeys++] = (key_t_){u, k, m, l};
    }
}

void psre_m025_inject_mouse(uint8_t b, int16_t dx, int16_t dy, int8_t w) {
    if (nmice < 64) {
        mice[nmice++] = (mouse_t_){b, dx, dy, w};
    }
}

void serial_write(const char *s) {
    (void)s;
}

void serial_write_char(char c) {
    (void)c;
}

#define CHECK(c)                                        \
    do {                                                \
        if (!(c)) {                                     \
            printf("FAIL line %d: %s\n", __LINE__, #c); \
            return 1;                                   \
        }                                               \
    } while (0)

static void reset_world(bool k, bool m) {
    qh = qt = 0;
    kbd_dev = k;
    mouse_dev = m;
    no_controller = false;
    cfg = 0x45;
    cfg_written = 0;
    expect_cfg = expect_mouse_byte = expect_rate = false;
    nrates = 0;
    mouse_wheel_id = mouse_reporting = kbd_scanning = false;
    ctl_n = 0;
    nkeys = nmice = 0;
    ext_kb = ext_ms = false;
    hook = 0;
}

static void scan(uint8_t b) {
    push(b, false);
}

static void pkt(uint8_t b0, uint8_t b1, uint8_t b2, int has_z, uint8_t z) {
    push(b0, true);
    push(b1, true);
    push(b2, true);
    if (has_z) {
        push(z, true);
    }
}

int main(void) {
    /* ---- no controller on this PC ---- */
    reset_world(true, true);
    no_controller = true;
    CHECK(!psre_m068_initialize() && !psre_m068_get_status()->controller_present && !hook);
    /* ---- keyboard + wheel mouse ---- */
    reset_world(true, true);
    CHECK(psre_m068_initialize());
    const psre_m068_status_t *s = psre_m068_get_status();
    CHECK(s->controller_present && s->keyboard_present && s->mouse_present && s->mouse_wheel);
    CHECK(ext_kb && ext_ms && hook == psre_m068_poll);
    CHECK((cfg_written & 0x40) && !(cfg_written & 0x03) &&
          !(cfg_written & 0x30)); /* translation on, IRQs off, clocks on */
    CHECK(kbd_scanning && mouse_reporting && port1_enabled && port2_enabled);
    CHECK(ctl_log[0] == 0xAD && ctl_log[1] == 0xA7); /* ports disabled first */
    CHECK(!psre_m068_poll());                        /* nothing pending */
    /* typing: a down, repeat, release */
    scan(0x1E);
    scan(0x1E);
    scan(0x9E);
    CHECK(psre_m068_poll() && nkeys == 3);
    CHECK(keys[0].usage == 0x04 && keys[0].kind == 0 && keys[1].kind == 2 && keys[2].kind == 1);
    /* shift + a: modifier recorded, no event for the modifier key itself; AA = LShift release, not a BAT */
    nkeys = 0;
    scan(0x2A);
    scan(0x1E);
    scan(0x9E);
    scan(0xAA);
    psre_m068_poll();
    CHECK(nkeys == 2 && keys[0].mods == 0x02 && keys[1].mods == 0x02);
    nkeys = 0;
    scan(0x1E);
    psre_m068_poll();
    CHECK(nkeys == 1 && keys[0].mods == 0x00); /* shift released by 0xAA */
    /* caps lock toggles the LED mask used for the character */
    nkeys = 0;
    scan(0xBA);
    scan(0x3A);
    scan(0xBA);
    scan(0x1E);
    psre_m068_poll();
    CHECK(keys[nkeys - 1].leds == PSRE_M029_LED_CAPS_LOCK);
    nkeys = 0;
    scan(0x3A);
    scan(0xBA);
    psre_m068_poll();
    scan(0x1E);
    psre_m068_poll();
    CHECK(keys[nkeys - 1].leds == 0);
    /* extended keys and Ctrl */
    nkeys = 0;
    scan(0xE0);
    scan(0x48);
    scan(0xE0);
    scan(0xC8);
    psre_m068_poll();
    CHECK(nkeys == 2 && keys[0].usage == 0x52 && keys[1].kind == 1); /* Up arrow */
    nkeys = 0;
    scan(0x1D);
    scan(0x2E);
    psre_m068_poll();
    CHECK(keys[0].usage == 0x06 && keys[0].mods == 0x01); /* Ctrl+C */
    scan(0x9D);
    scan(0xAE);
    psre_m068_poll();
    /* the Pause key sequence produces nothing */
    nkeys = 0;
    scan(0xE1);
    scan(0x1D);
    scan(0x45);
    scan(0xE1);
    scan(0x9D);
    scan(0xC5);
    psre_m068_poll();
    CHECK(nkeys == 0);
    /* mouse: left button, +5 right, +3 up (PS/2 up = screen up = negative y) */
    nmice = 0;
    pkt(0x09, 5, 3, 1, 0);
    psre_m068_poll();
    CHECK(nmice == 1 && mice[0].buttons == 1 && mice[0].dx == 5 && mice[0].dy == -3 && mice[0].wheel == 0);
    /* negative movement: dx=-3 (sign bit 4), dy=-2 (sign bit 5) */
    nmice = 0;
    pkt(0x08 | 0x10 | 0x20, 0xFD, 0xFE, 1, 0);
    psre_m068_poll();
    CHECK(mice[0].dx == -3 && mice[0].dy == 2);
    /* wheel: z=1 -> -1 (scroll down), z=0xF (=-1) -> +1 (scroll up); right+middle buttons */
    nmice = 0;
    pkt(0x08 | 0x02 | 0x04, 0, 0, 1, 0x01);
    pkt(0x08, 0, 0, 1, 0x0F);
    psre_m068_poll();
    CHECK(nmice == 2 && mice[0].buttons == 6 && mice[0].wheel == -1 && mice[1].wheel == 1);
    /* resynchronisation: a stray byte without bit 3 is dropped and the next packet is read correctly */
    nmice = 0;
    push(0x00, true);
    pkt(0x09, 7, 0, 1, 0);
    psre_m068_poll();
    CHECK(nmice == 1 && mice[0].dx == 7 && psre_m068_get_status()->resyncs == 1);
    /* keyboard bytes and mouse bytes interleaved */
    nkeys = nmice = 0;
    scan(0x1E);
    pkt(0x08, 1, 1, 1, 0);
    scan(0x9E);
    psre_m068_poll();
    CHECK(nkeys == 2 && nmice == 1);
    /* ---- mouse only (touchpad PC, no PS/2 keyboard answers) ---- */
    reset_world(false, true);
    CHECK(psre_m068_initialize());
    CHECK(!psre_m068_get_status()->keyboard_present && psre_m068_get_status()->mouse_present && !ext_kb &&
          ext_ms);
    nkeys = 0;
    scan(0x1E);
    psre_m068_poll();
    CHECK(nkeys == 0); /* no keyboard: bytes ignored */
    /* ---- a mouse without wheel: 3-byte packets (the fake ignores the IntelliMouse handshake) ---- */
    reset_world(true, true);
    wheel_capable = false;
    CHECK(psre_m068_initialize() && !psre_m068_get_status()->mouse_wheel);
    nmice = 0;
    pkt(0x09, 2, 2, 0, 0);
    pkt(0x08, 3, 0, 0, 0);
    psre_m068_poll();
    CHECK(nmice == 2 && mice[0].dx == 2 && mice[1].dx == 3 && mice[1].buttons == 0);
    puts("M068 PS/2 host test: PASS");
    return 0;
}
