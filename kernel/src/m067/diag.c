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
#include <psre/m062/ui3d.h>
#include <psre/m068/ps2.h>

static bool user_hidden, user_shown;

/* ---- tiny formatter (no libc) -------------------------------------------- */
typedef struct {
    char *d;
    uint8_t n;
} buf_t;

static void put_s(buf_t *b, const char *s) {
    while (*s && b->n < PSRE_M067_LINE_CHARS) {
        b->d[b->n++] = *s++;
    }
    b->d[b->n] = 0;
}

static void put_u(buf_t *b, uint32_t v) {
    char t[11];
    uint8_t k = 0;
    do {
        t[k++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v && k < 10u);
    while (k) {
        if (b->n < PSRE_M067_LINE_CHARS) {
            b->d[b->n++] = t[--k];
        }
    }
    b->d[b->n] = 0;
}

static void put_i(buf_t *b, int32_t v) {
    if (v < 0) {
        put_s(b, "-");
        put_u(b, (uint32_t)(-(int64_t)v));
    } else {
        put_u(b, (uint32_t)v);
    }
}

static void put_h4(buf_t *b, uint16_t v) {
    static const char H[] = "0123456789ABCDEF";
    for (int s = 12; s >= 0; s -= 4) {
        if (b->n < PSRE_M067_LINE_CHARS) {
            b->d[b->n++] = H[(v >> s) & 15u];
        }
    }
    b->d[b->n] = 0;
}

static buf_t line(psre_m067_report_t *r) {
    buf_t b = {0, 0};
    if (r->count < PSRE_M067_MAX_LINES) {
        b.d = r->text[r->count++];
        b.d[0] = 0;
    } else {
        b.d = r->text[PSRE_M067_MAX_LINES - 1u];
        b.d[0] = 0;
    }
    return b;
}

static const char *speed_name(uint8_t s) {
    return s == 1 ? "FS" : s == 2 ? "LS" : s == 3 ? "HS" : s == 4 ? "SS" : s >= 5 ? "SS+" : "??";
}

static const char *cc_name(uint8_t c) {
    switch (c) {
        case 3:
            return "babble";
        case 4:
            return "USB transaction error";
        case 5:
            return "TRB error";
        case 6:
            return "stall";
        case 8:
            return "no bandwidth";
        case 9:
            return "no slot";
        case 17:
            return "parameter error";
        case 19:
            return "context state error";
        case 21:
            return "command ring stopped";
        case 24:
            return "command timeout";
        default:
            return "";
    }
}

static const char *result_name(const psre_m049_port_info_t *i) {
    switch ((psre_m049_port_result_t)i->result) {
        case PSRE_M049_PORT_INPUT:
            return i->keyboard && i->mouse ? "OK keyboard+mouse" : i->keyboard ? "OK keyboard" : "OK mouse";
        case PSRE_M049_PORT_NOT_HID:
            return "not a keyboard/mouse";
        case PSRE_M049_PORT_STORAGE:
            return "OK USB drive";
        case PSRE_M049_PORT_FAIL_RESET:
            return "FAIL port reset";
        case PSRE_M049_PORT_FAIL_SLOT:
            return "FAIL enable slot";
        case PSRE_M049_PORT_FAIL_ADDRESS:
            return "FAIL address device";
        case PSRE_M049_PORT_FAIL_CONFIG:
            return "FAIL configuration";
        case PSRE_M049_PORT_FAIL_HID:
            return "FAIL HID descriptors";
        default:
            return "";
    }
}

/* ---- state ---------------------------------------------------------------- */
static bool any_fail(void) {
    uint8_t n = psre_m049_port_count();
    for (uint8_t p = 1; p <= n; ++p) {
        const psre_m049_port_info_t *i = psre_m049_get_port_info(p);
        if (i && i->result >= PSRE_M049_PORT_FAIL_RESET) {
            return true;
        }
    }
    return false;
}

bool psre_m067_problem(void) {
    const psre_m025_status_t *in = psre_m025_get_status();
    bool kb = in && (in->keyboard_active || in->external_keyboard),
         ms = in && (in->mouse_active || in->external_mouse);
    if (!kb || !ms) {
        return true;
    }
    return in->mouse_polls == 0u; /* configured, but no report ever arrived */
}

bool psre_m067_visible(void) {
    return user_shown || (!user_hidden && psre_m067_problem());
}

void psre_m067_toggle(void) {
    if (psre_m067_visible()) {
        user_hidden = true;
        user_shown = false;
    } else {
        user_shown = true;
        user_hidden = false;
    }
}

void psre_m067_hide(void) {
    user_hidden = true;
    user_shown = false;
}

void psre_m067_build(psre_m067_report_t *out) {
    if (!out) {
        return;
    }
    out->count = 0;
    out->hint_from = 0;
    const psre_m015_status_t *hc = psre_m015_get_status();
    const psre_m025_status_t *in = psre_m025_get_status();
    const psre_m022_status_t *ep = psre_m022_get_status();
    const psre_m030_status_t *ip = psre_m030_get_status();
    const psre_m034_status_t *wm = psre_m034_get_status();
    buf_t b = line(out);
    put_s(&b, "USB / INPUT DIAGNOSTICS              F12 or Esc: hide");
    b = line(out);
    if (hc && hc->controller_found) {
        put_s(&b, "xHCI ");
        put_h4(&b, hc->vendor_id);
        put_s(&b, ":");
        put_h4(&b, hc->device_id);
        put_s(&b, hc->controller_running ? "  running" : "  NOT running");
        put_s(&b, "  ports=");
        put_u(&b, hc->max_ports);
        put_s(&b, " slots=");
        put_u(&b, hc->max_slots);
        put_s(&b, " scratch=");
        put_u(&b, hc->scratchpad_count);
    } else {
        put_s(&b, "xHCI controller: not found");
    }
    /* ports connected right now */
    uint8_t ports = psre_m049_port_count(), connected = 0;
    b = line(out);
    put_s(&b, "Root ports with a device now: ");
    for (uint8_t p = 1; p <= ports; ++p) {
        uint32_t sc = 0;
        if (psre_m016_read_port_status(p, &sc) && (sc & 1u)) {
            ++connected;
            put_u(&b, p);
            put_s(&b, " ");
        }
    }
    if (!connected) {
        put_s(&b, "none");
    }
    put_s(&b, " (of ");
    put_u(&b, ports);
    put_s(&b, ")");
    /* what was found on each of them */
    uint8_t shown = 0;
    for (uint8_t p = 1; p <= ports && shown < 5u; ++p) {
        const psre_m049_port_info_t *i = psre_m049_get_port_info(p);
        if (!i || i->result == PSRE_M049_PORT_EMPTY) {
            continue;
        }
        b = line(out);
        put_s(&b, "  P");
        put_u(&b, p);
        put_s(&b, " ");
        put_s(&b, speed_name(i->speed_id));
        if (i->vendor_id || i->product_id) {
            put_s(&b, " ");
            put_h4(&b, i->vendor_id);
            put_s(&b, ":");
            put_h4(&b, i->product_id);
        }
        put_s(&b, "  ");
        if (i->result == PSRE_M049_PORT_FAIL_ADDRESS && i->fail_stage == 4u) {
            put_s(&b, "FAIL Address Device command");
        } else if (i->result == PSRE_M049_PORT_FAIL_ADDRESS && i->fail_stage == 5u) {
            put_s(&b, "FAIL reading device descriptor");
        } else {
            put_s(&b, result_name(i));
        }
        if (i->result >= PSRE_M049_PORT_FAIL_RESET && i->completion_code) {
            put_s(&b, ", ");
            if (cc_name(i->completion_code)[0]) {
                put_s(&b, cc_name(i->completion_code));
                put_s(&b, " ");
            }
            put_s(&b, "(cc ");
            put_u(&b, i->completion_code);
            put_s(&b, ")");
        }
        if (i->result >= PSRE_M049_PORT_FAIL_RESET) {
            put_s(&b, " tries ");
            put_u(&b, i->tries);
        }
        ++shown;
    }
    bool ukb = in && in->keyboard_active, ums = in && in->mouse_active;
    bool kb = ukb || (in && in->external_keyboard), ms = ums || (in && in->external_mouse);
    b = line(out);
    put_s(&b, "USB keyboard: ");
    put_s(&b, ukb ? "active" : "no");
    put_s(&b, "     USB mouse: ");
    put_s(&b, ums ? "active" : "no");
    const psre_m068_status_t *ps2 = psre_m068_get_status();
    b = line(out);
    put_s(&b, "PS/2 keyboard: ");
    put_s(&b, ps2 && ps2->keyboard_present ? "yes" : "no");
    put_s(&b, "     PS/2 mouse: ");
    put_s(&b, ps2 && ps2->mouse_present ? (ps2->mouse_wheel ? "yes (wheel)" : "yes") : "no");
    if (ps2 && !ps2->controller_present) {
        put_s(&b, "   (no PS/2 controller)");
    }
    b = line(out);
    put_s(&b, "Reports  mouse=");
    put_u(&b, in ? in->mouse_polls : 0u);
    put_s(&b, "  keyboard=");
    put_u(&b, in ? in->keyboard_polls : 0u);
    put_s(&b, "  cursor=");
    put_i(&b, wm ? wm->cursor_x : 0);
    put_s(&b, ",");
    put_i(&b, wm ? wm->cursor_y : 0);
    put_s(&b, "  events=");
    put_u(&b, ip ? ip->events_received : 0u);
    b = line(out);
    put_s(&b, "Endpoints  transfers=");
    put_u(&b, ep ? ep->transfer_count : 0u);
    put_s(&b, " timeouts=");
    put_u(&b, ep ? ep->timeout_count : 0u);
    put_s(&b, " errors=");
    put_u(&b, ep ? ep->completion_errors : 0u);
    put_s(&b, " recovered=");
    put_u(&b, ep ? ep->recoveries : 0u);
    /* hints */
    out->hint_from = out->count;
    if (!connected && !shown) {
        b = line(out);
        put_s(&b, "No device is visible to the xHCI controller. Try another USB port on the PC.");
        b = line(out);
        put_s(&b, "USB hubs are not supported yet; plug the mouse straight into the PC.");
    } else if (any_fail()) {
        b = line(out);
        put_s(&b, "A device was found but could not be set up (see FAIL above); replug it,");
        b = line(out);
        put_s(&b, "or try another port. Ports are rescanned every 2 seconds.");
    } else if (kb && !ms) {
        b = line(out);
        put_s(&b, "No mouse found. Plug it straight into the PC (not via a hub or keyboard).");
    } else if (ms && in && in->mouse_polls == 0u) {
        b = line(out);
        put_s(&b, "Mouse is set up but has sent no data yet: move it, or try another port.");
    } else if (!kb) {
        b = line(out);
        put_s(&b, "No keyboard found. Plug it straight into the PC (not via a hub).");
    }
}

/* ---- drawing ---------------------------------------------------------------- */
static void geometry(int32_t *x, int32_t *y, int32_t *w, int32_t *h, uint8_t lines, int32_t *pitch) {
    const psre_m031_framebuffer_t *fb = psre_m031_get();
    int32_t sw = fb ? (int32_t)fb->width : 1024;
    *pitch = (int32_t)psre_m033_ui_line_height() + 2;
    *w = PSRE_M067_LINE_CHARS * 9 + 28;
    if (*w > sw - 16) {
        *w = sw - 16;
    }
    *h = lines * (*pitch) + 30;
    *x = sw - *w - 10;
    if (*x < 4) {
        *x = 4;
    }
    *y = 34;
}

bool psre_m067_hit_title(int32_t px, int32_t py) {
    if (!psre_m067_visible()) {
        return false;
    }
    psre_m067_report_t r;
    psre_m067_build(&r);
    int32_t x, y, w, h, pitch;
    geometry(&x, &y, &w, &h, r.count, &pitch);
    return px >= x && px < x + w && py >= y && py < y + 22;
}

bool psre_m067_render(void) {
    if (!psre_m067_visible()) {
        return true;
    }
    psre_m067_report_t r;
    psre_m067_build(&r);
    int32_t x, y, w, h, pitch;
    geometry(&x, &y, &w, &h, r.count, &pitch);
    psre_m032_color_t rim = {96, 150, 225}, top = {22, 34, 62}, bot = {10, 16, 34}, white = {238, 244, 252},
                      cyan = {120, 215, 245}, amber = {255, 214, 110};
    bool ok = psre_m062_shadow(x, y, w, h, 8, 3, 5, 120);
    ok = psre_m062_round_gradient(x, y, w, h, 8, PSRE_M062_CORNER_ALL, rim, rim) && ok;
    ok = psre_m062_round_gradient(x + 1, y + 1, w - 2, h - 2, 7, PSRE_M062_CORNER_ALL, top, bot) && ok;
    ok = psre_m062_round_blend(x + 2, y + 2, w - 4, 20, 6, PSRE_M062_CORNER_TOP, white, 30) && ok;
    int32_t ty = y + 7;
    for (uint8_t i = 0; i < r.count; ++i) {
        psre_m032_color_t c = i == 0 ? cyan : (i >= r.hint_from) ? amber : white;
        if (i >= 1) {
            ty = y + 14 + i * pitch;
        }
        ok = psre_m062_text(r.text[i], x + 12, ty, (uint32_t)(w - 20), c) && ok;
    }
    return ok;
}
