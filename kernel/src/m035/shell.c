#include <psre/m035/shell.h>
#include <psre/m036/app.h>
#include <psre/m037/widget.h>
#include <psre/m038/container.h>
#include <psre/m039/layout.h>
#include <psre/m040/controls.h>
#include <psre/m041/recovery_manager.h>
#include <psre/m042/file_explorer.h>
#include <psre/m061/terminal.h>
#include <psre/m062/ui3d.h>
#include <psre/m067/diag.h>
#include <psre/m030/input.h>
#include <psre/m031/framebuffer.h>
#include <psre/m032/graphics.h>
#include <psre/m033/font.h>
#include <psre/m003/pit.h>
#include <psre/serial.h>

#define TASKBAR_HEIGHT  30
#define START_WIDTH     78
#define MENU_WIDTH      224
#define MENU_ROW_HEIGHT 30
#define MENU_ITEMS      6u

static psre_m035_status_t status;
static psre_m030_subscription_t subscription;
static psre_m036_app_id_t app_ids[PSRE_M035_APP_COUNT];
static psre_m038_container_id_t app_containers[PSRE_M035_APP_COUNT];
static uint32_t widget_action_count;

static void shell_widget_action(psre_m038_container_id_t container, psre_m038_widget_id_t widget,
                                void *context) {
    (void)container;
    (void)widget;
    (void)context;
    ++widget_action_count;
}

static const char *app_titles[PSRE_M035_APP_COUNT] = {"PSRE Recovery Manager", "System Information",
                                                      "USB Device Manager",    "PSRE Settings",
                                                      "PSRE File Explorer",    "PSRE Terminal"};
static const char *app_contents[PSRE_M035_APP_COUNT] = {
    "", /* Recovery Manager: M041 owns the whole body (path box, labels, buttons). Window body text would be
           painted underneath those widgets and show through their transparent backgrounds. */
    "SYSTEM INFORMATION\n\nArchitecture: x86_64\nBoot: UEFI / Limine\nGraphics: M031-M033\nWindow Manager: "
    "M034\nGUI Shell: M035\nApplication Framework: M036\n\nClock: system uptime",
    "USB DEVICE MANAGER\n\nHost controller: xHCI foundation\nHID keyboard/mouse: M023-M030\n\nUSB Mass "
    "Storage: NOT IMPLEMENTED\nDevice inventory UI: foundation only",
    "PSRE SETTINGS\n\nDisplay: Limine framebuffer\nTheme: Dark blue\nInput: USB HID via M030\nWindow system: "
    "M034\nApplication Framework: M036\n\nConfiguration persistence: planned",
    "", /* File Explorer: M042 owns the whole body (see the Recovery Manager entry above). */
    ""};

static psre_m032_color_t color(uint8_t r, uint8_t g, uint8_t b) {
    psre_m032_color_t c = {r, g, b};
    return c;
}

static bool text(const char *s, int32_t x, int32_t y, uint32_t w, uint32_t h, psre_m032_color_t fg) {
    psre_m033_text_style_t st = {.x = x,
                                 .y = y,
                                 .width = w,
                                 .height = h,
                                 .spacing = 1,
                                 .font = PSRE_M033_FONT_8X8,
                                 .foreground = fg,
                                 .background = {0, 0, 0},
                                 .opaque_background = false};
    return psre_m033_draw_string(s, &st);
}

static uint32_t screen_width(void) {
    const psre_m031_framebuffer_t *fb = psre_m031_get();
    return fb && fb->available ? (uint32_t)fb->width : 0u;
}

static uint32_t screen_height(void) {
    const psre_m031_framebuffer_t *fb = psre_m031_get();
    return fb && fb->available ? (uint32_t)fb->height : 0u;
}

static void make_clock(char out[9]) {
    uint64_t seconds = psre_pit_ticks() / 100u;
    uint32_t h = (uint32_t)((seconds / 3600u) % 100u);
    uint32_t m = (uint32_t)((seconds / 60u) % 60u);
    uint32_t s = (uint32_t)(seconds % 60u);
    out[0] = (char)('0' + h / 10u);
    out[1] = (char)('0' + h % 10u);
    out[2] = ':';
    out[3] = (char)('0' + m / 10u);
    out[4] = (char)('0' + m % 10u);
    out[5] = ':';
    out[6] = (char)('0' + s / 10u);
    out[7] = (char)('0' + s % 10u);
    out[8] = 0;
    status.uptime_seconds = seconds;
}

/* ---- 3D desktop drawing (M062 theme) ------------------------------------ */
static psre_m032_color_t kind_color(uint8_t kind) {
    switch (kind) {
        case 0:
            return color(35, 140, 215); /* recovery: blue   */
        case 1:
            return color(45, 175, 120); /* system:   green  */
        case 2:
            return color(235, 150, 45); /* usb:      orange */
        case 3:
            return color(135, 105, 225); /* settings: purple */
        case 4:
            return color(44, 50, 66); /* terminal: slate  */
        default:
            return color(240, 190, 60); /* files:    yellow */
    }
}

#define P(v) ((int32_t)((size) * (v) / 100))

/* Glyph geometry is expressed in percent of the tile size, so the same code draws the 44 px desktop
   icons, the 22 px taskbar buttons and the 20 px menu icons. */
static bool draw_glyph(uint8_t kind, int32_t x, int32_t y, int32_t size) {
    bool ok = true;
    int32_t t = P(5) < 1 ? 1 : P(5); /* line thickness */
    psre_m032_color_t white = color(246, 249, 252), shade = color(0, 0, 0);
    if (kind == 0) { /* document + restore badge */
        int32_t px = x + P(26), py = y + P(14), pw = P(44), ph = P(60);
        ok = psre_m062_blend(px + 1, py + 2, pw, ph, shade, 90) && ok;
        ok = psre_m062_fill(px, py, pw, ph, white) && ok;
        ok = psre_m032_fill_triangle(px + pw - P(14), py, px + pw, py + P(14), px + pw - P(14), py + P(14),
                                     color(196, 208, 226)) &&
             ok;
        for (int32_t i = 0; i < 3; ++i) {
            ok = psre_m062_fill(px + P(7), py + P(27) + i * P(11), pw - P(14), t, color(55, 135, 205)) && ok;
        }
        if (size >= 30) {
            ok = psre_m062_orb(px + pw - P(3), py + ph - P(5), P(13), color(60, 200, 120)) && ok;
            ok = psre_m032_draw_line(px + pw - P(9), py + ph - P(5), px + pw - P(5), py + ph - P(1), white) &&
                 ok;
            ok =
                psre_m032_draw_line(px + pw - P(5), py + ph - P(1), px + pw + P(2), py + ph - P(10), white) &&
                ok;
        }
    } else if (kind == 1) { /* monitor with a chart */
        int32_t mx = x + P(17), my = y + P(20), mw = P(66), mh = P(44), b = P(5) < 2 ? 2 : P(5);
        ok = psre_m062_blend(mx + 1, my + 2, mw, mh, shade, 90) && ok;
        ok = psre_m062_fill(mx, my, mw, mh, color(226, 233, 241)) && ok;
        ok = psre_m062_gradient_v(mx + b, my + b, mw - 2 * b, mh - 2 * b, color(32, 76, 120),
                                  color(10, 26, 48)) &&
             ok;
        int32_t bw = (mw - 2 * b - 4) / 5;
        if (bw < 1) {
            bw = 1;
        }
        int32_t hs[3] = {40, 72, 55};
        psre_m032_color_t bc[3] = {color(70, 210, 230), color(95, 225, 140), color(250, 215, 90)};
        for (int32_t i = 0; i < 3; ++i) {
            int32_t bh = (mh - 2 * b - 4) * hs[i] / 100;
            if (bh < 1) {
                bh = 1;
            }
            ok = psre_m062_fill(mx + b + 2 + i * (bw + 1) * 5 / 3 + i, my + mh - b - 2 - bh, bw, bh, bc[i]) &&
                 ok;
        }
        ok = psre_m062_fill(x + P(40), my + mh, P(20), P(8), color(196, 204, 216)) && ok;
        ok =
            psre_m062_fill(x + P(30), my + mh + P(8), P(40), P(4) < 1 ? 1 : P(4), color(220, 227, 236)) && ok;
    } else if (kind == 2) { /* USB flash drive */
        ok = psre_m062_blend(x + P(32), y + P(40), P(38), P(46), shade, 80) && ok;
        ok = psre_m062_round_gradient(x + P(31), y + P(38), P(38), P(46), P(7), PSRE_M062_CORNER_ALL,
                                      color(240, 244, 249), color(160, 172, 190)) &&
             ok;
        ok = psre_m062_round_gradient(x + P(37), y + P(13), P(26), P(28), P(3), PSRE_M062_CORNER_TOP,
                                      color(214, 220, 230), color(150, 160, 176)) &&
             ok;
        ok = psre_m062_fill(x + P(42), y + P(19), P(5) < 1 ? 1 : P(5), P(9), color(40, 48, 62)) && ok;
        ok = psre_m062_fill(x + P(53), y + P(19), P(5) < 1 ? 1 : P(5), P(9), color(40, 48, 62)) && ok;
        ok = psre_m062_fill(x + P(37), y + P(52), P(26), P(9), color(45, 120, 205)) && ok;
    } else if (kind == 3) { /* gear */
        int32_t cx = x + size / 2, cy = y + size / 2;
        ok = psre_m062_blend(cx - P(24) + 1, cy - P(24) + 2, P(48), P(48), shade, 60) && ok;
        ok = psre_m062_fill(cx - P(30), cy - P(8), P(60), P(16), white) && ok;
        ok = psre_m062_fill(cx - P(8), cy - P(30), P(16), P(60), white) && ok;
        ok = psre_m032_fill_circle(cx - P(20), cy - P(20), P(9), white) && ok;
        ok = psre_m032_fill_circle(cx + P(20), cy - P(20), P(9), white) && ok;
        ok = psre_m032_fill_circle(cx - P(20), cy + P(20), P(9), white) && ok;
        ok = psre_m032_fill_circle(cx + P(20), cy + P(20), P(9), white) && ok;
        ok = psre_m032_fill_circle(cx, cy, P(25), white) && ok;
        ok = psre_m032_fill_circle(cx, cy, P(12), color(118, 92, 205)) && ok;
    } else if (kind == 4) { /* terminal prompt  >_  */
        psre_m032_color_t g = color(120, 240, 160);
        int32_t x0 = x + P(26), x1 = x + P(46), ym = y + P(48), dy = P(15);
        for (int32_t i = 0; i < (t < 2 ? 1 : 2); ++i) {
            ok = psre_m032_draw_line(x0, ym - dy + i, x1, ym + i, g) && ok;
            ok = psre_m032_draw_line(x0, ym + dy + i, x1, ym + i, g) && ok;
        }
        ok = psre_m062_fill(x + P(52), y + P(62), P(22), t < 2 ? 2 : t, g) && ok;
    } else { /* folder */
        ok = psre_m062_blend(x + P(16), y + P(34), P(70), P(44), shade, 80) && ok;
        ok = psre_m062_round_gradient(x + P(15), y + P(24), P(32), P(18), P(4), PSRE_M062_CORNER_TOP,
                                      color(245, 205, 90), color(232, 182, 62)) &&
             ok;
        ok = psre_m062_round_gradient(x + P(13), y + P(32), P(74), P(46), P(5), PSRE_M062_CORNER_ALL,
                                      color(255, 230, 140), color(235, 178, 52)) &&
             ok;
        ok = psre_m062_blend(x + P(17), y + P(34), P(66), 1, white, 150) && ok;
    }
    return ok;
}

static bool text_shadow(const char *s, int32_t x, int32_t y, uint32_t w, uint32_t h, psre_m032_color_t fg) {
    bool ok = text(s, x + 1, y + 1, w, h, color(4, 8, 20));
    return text(s, x, y, w, h, fg) && ok;
}

static bool draw_icon(int32_t x, int32_t y, const char *label, uint8_t kind) {
    bool ok = psre_m062_tile(x, y, 44, kind_color(kind));
    ok = draw_glyph(kind, x, y, 44) && ok;
    uint32_t lw = psre_m033_measure(label, PSRE_M033_FONT_8X8, 1).width;
    int32_t lx = x + 22 - (int32_t)lw / 2;
    if (lx < 2) {
        lx = 2;
    }
    ok = text_shadow(label, lx, y + 51, lw + 10u, 12, color(248, 251, 255)) && ok;
    return ok;
}

/* Called by M034 after clearing the framebuffer and before painting windows. */
bool psre_m035_draw_desktop(void) {
    if (!status.initialized || !psre_m031_get()->available) {
        return false;
    }
    const psre_m031_framebuffer_t *fb = psre_m031_get();
    uint32_t h = (uint32_t)fb->height;
    bool ok = psre_m062_draw_background(); /* modern aurora wallpaper (cached) */
    ok = text_shadow("PORTABLE SYSTEM RECOVERY ENVIRONMENT", 18, 14, (uint32_t)fb->width - 36u, 12,
                     color(205, 222, 245)) &&
         ok;
    if (fb->width >= 180u && h > TASKBAR_HEIGHT + 70u) {
        ok = draw_icon(24, 54, "Recovery", 0) && ok;
        ok = draw_icon(24, 132, "System Info", 1) && ok;
        if (h > 260u) {
            ok = draw_icon(24, 210, "USB Devices", 2) && ok;
        }
        if (h > 340u) {
            ok = draw_icon(24, 288, "Terminal", 4) && ok;
        }
    }
    return ok;
}

static bool draw_taskbar_and_menu(void) {
    uint32_t w = screen_width(), h = screen_height();
    if (w < 100u || h < TASKBAR_HEIGHT + 20u) {
        return false;
    }
    int32_t y = (int32_t)h - TASKBAR_HEIGHT;
    bool ok = true;
    /* soft shadow cast upwards by the bar, then the frosted-glass bar itself */
    static const uint8_t fade[6] = {58, 40, 27, 17, 9, 4};
    for (int32_t i = 0; i < 6; ++i) {
        ok = psre_m062_blend(0, y - 1 - i, (int32_t)w, 1, color(0, 0, 0), fade[i]) && ok;
    }
    ok = psre_m062_blend(0, y, (int32_t)w, TASKBAR_HEIGHT, color(10, 16, 34), 214) && ok;
    ok = psre_m062_blend(0, y, (int32_t)w, TASKBAR_HEIGHT / 2, color(255, 255, 255), 20) && ok;
    ok = psre_m062_blend(0, y, (int32_t)w, 1, color(255, 255, 255), 95) && ok;
    /* Start button: raised pill, pushed in while the menu is open */
    ok = psre_m062_button(7, y + 3, START_WIDTH, 24, color(45, 120, 215),
                          status.start_menu_open ? PSRE_M062_BTN_PRESSED : PSRE_M062_BTN_NORMAL) &&
         ok;
    ok = text_shadow("PSRE", 25, y + (status.start_menu_open ? 9 : 8), 50, 12, color(255, 255, 255)) && ok;
    /* quick launch: small glossy tiles */
    ok = psre_m062_tile(94, y + 4, 22, kind_color(0)) && ok;
    ok = draw_glyph(0, 94, y + 4, 22) && ok;
    ok = psre_m062_tile(120, y + 4, 22, kind_color(1)) && ok;
    ok = draw_glyph(1, 120, y + 4, 22) && ok;
    ok = psre_m062_tile(146, y + 4, 22, kind_color(2)) && ok;
    ok = draw_glyph(2, 146, y + 4, 22) && ok;
    ok = psre_m062_tile(172, y + 4, 22, kind_color(4)) && ok;
    ok = draw_glyph(4, 172, y + 4, 22) && ok;
    /* clock in a sunken tray */
    char clock[9];
    make_clock(clock);
    ok = psre_m062_inset((int32_t)w - 98, y + 4, 90, 22, color(8, 13, 26)) && ok;
    ok = text_shadow(clock, (int32_t)w - 88, y + (psre_m033_ui_large() ? 8 : 11), 80, 12,
                     color(225, 236, 250)) &&
         ok;

    if (status.start_menu_open) {
        int32_t menu_y = y - (int32_t)(MENU_ROW_HEIGHT * MENU_ITEMS) - 8;
        if (menu_y < 4) {
            menu_y = 4;
        }
        int32_t mh = (int32_t)(MENU_ROW_HEIGHT * MENU_ITEMS + 8u);
        ok = psre_m062_shadow(8, menu_y, MENU_WIDTH, mh, 9, 3, 5, 120) && ok;
        ok = psre_m062_round_gradient(8, menu_y, MENU_WIDTH, mh, 8, PSRE_M062_CORNER_ALL, color(92, 132, 190),
                                      color(40, 62, 100)) &&
             ok;
        ok = psre_m062_round_gradient(9, menu_y + 1, MENU_WIDTH - 2, mh - 2, 7, PSRE_M062_CORNER_ALL,
                                      color(34, 48, 80), color(14, 22, 42)) &&
             ok;
        ok = psre_m062_round_blend(10, menu_y + 2, MENU_WIDTH - 4, (mh - 4) / 3, 6, PSRE_M062_CORNER_TOP,
                                   color(255, 255, 255), 16) &&
             ok;
        static const char *labels[MENU_ITEMS] = {"Recovery Manager",   "System Information",
                                                 "USB Device Manager", "Settings",
                                                 "File Explorer",      "Terminal"};
        static const uint8_t kinds[MENU_ITEMS] = {0, 1, 2, 3, 5, 4};
        for (uint8_t i = 0; i < MENU_ITEMS; ++i) {
            int32_t row_y = menu_y + 4 + (int32_t)i * MENU_ROW_HEIGHT;
            if (i == status.selected_menu_item) {
                ok =
                    psre_m062_round_gradient(13, row_y, MENU_WIDTH - 10, MENU_ROW_HEIGHT - 2, 6,
                                             PSRE_M062_CORNER_ALL, color(70, 140, 225), color(32, 88, 170)) &&
                    ok;
                ok = psre_m062_round_blend(14, row_y + 1, MENU_WIDTH - 12, (MENU_ROW_HEIGHT - 4) / 2, 5,
                                           PSRE_M062_CORNER_TOP, color(255, 255, 255), 40) &&
                     ok;
            }
            ok = psre_m062_tile(19, row_y + 3, 22, kind_color(kinds[i])) && ok;
            ok = draw_glyph(kinds[i], 19, row_y + 3, 22) && ok;
            ok = text_shadow(labels[i], 50, row_y + (psre_m033_ui_large() ? 9 : 10), MENU_WIDTH - 58, 12,
                             color(244, 248, 252)) &&
                 ok;
        }
    }
    ++status.redraws;
    return ok;
}

/* Painted by M034 before the windows on every render: layout first, so every window paints final geometry. */
static bool shell_desktop(void) {
    (void)psre_m039_reflow_all();
    (void)psre_m038_reconcile();
    return psre_m035_draw_desktop();
}

/* Painted by M034 right after each window, back to front: that window's widgets, controls and terminal text.
   A window in front is drawn afterwards and covers them, so background controls never show through. */
static bool shell_window_content(psre_m034_window_id_t window) {
    bool ok = psre_m038_render_window(window);
    ok = psre_m040_render_window(window) && ok;
    ok = psre_m061_render_window(window) && ok;
    ok = psre_m042_render_window(window) && ok; /* File Explorer is custom drawn */
    return ok;
}

/* Painted by M034 after all windows, before the pointer: things that belong on top of every window. */
static bool shell_overlay(void) {
    bool ok = psre_m040_render_modal();
    ok = psre_m067_render() && ok; /* USB/input diagnostics (opens by itself while input is missing) */
    ok = draw_taskbar_and_menu() && ok;
    return ok;
}

bool psre_m035_refresh_clock(void) {
    if (!status.initialized) {
        return false;
    }
    if (psre_pit_ticks() / 100u == status.uptime_seconds) {
        return false; /* the clock already shows this second */
    }
    return psre_m034_render(); /* draws the new time (make_clock updates uptime_seconds) */
}

bool psre_m035_render(void) {
    if (!status.initialized) {
        return false;
    }
    return psre_m034_render();
}

static void shell_input_callback(const psre_input_event_t *event, void *context) {
    (void)context;
    bool shell_handled = psre_m035_handle_event(event);
    if (!shell_handled) {
        bool advanced_handled = psre_m040_handle_event(event);
        (void)psre_m042_handle_event(event);
        if (!advanced_handled && !psre_m038_handle_event(event)) {
            (void)psre_m037_handle_event(event);
        }
    }
    (void)psre_m036_dispatch_event(event);
    (void)psre_m036_reconcile();
    (void)psre_m038_reconcile();
}

bool psre_m035_initialize(void) {
    if (status.initialized) {
        return true;
    }
    const psre_m030_status_t *input = psre_m030_get_status();
    const psre_m034_status_t *wm = psre_m034_get_status();
    const psre_m031_framebuffer_t *fb = psre_m031_get();
    if (!input || !input->initialized || !wm || !wm->initialized || !fb || !fb->available ||
        !psre_m032_initialize() || !psre_m033_initialize()) {
        serial_write("[M035] Requires initialized M030/M034 and a valid framebuffer.\n");
        return false;
    }
    status = (psre_m035_status_t){0};
    psre_m033_set_ui_large(true); /* desktop UI text: larger, easier to read */
    if (!psre_m036_initialize() || !psre_m037_initialize() || !psre_m038_initialize() ||
        !psre_m039_initialize() || !psre_m040_initialize()) {
        return false;
    }
    for (uint8_t i = 0; i < PSRE_M035_APP_COUNT; ++i) {
        app_containers[i] = PSRE_M038_INVALID_CONTAINER;
    }
    for (uint8_t i = 0; i < PSRE_M035_APP_COUNT; ++i) {
        psre_m036_app_descriptor_t d = {.title = app_titles[i],
                                        .initial_text = app_contents[i],
                                        .on_event = (i == PSRE_M035_APP_TERMINAL) ? psre_m061_on_event : 0};
        app_ids[i] = psre_m036_register(&d);
        if (app_ids[i] == PSRE_M036_INVALID_APP) {
            return false;
        }
    }
    if (!psre_m034_set_desktop_painter(shell_desktop) ||
        !psre_m034_set_window_painter(shell_window_content) ||
        !psre_m034_set_overlay_painter(shell_overlay)) {
        return false;
    }
    status.initialized = true;
    if (!psre_m030_subscribe(PSRE_M030_ANY_EVENT, shell_input_callback, 0, &subscription)) {
        status.initialized = false;
        serial_write("[M035] Unable to subscribe to M030 events.\n");
        return false;
    }
    serial_write("[M035] GUI shell initialized.\n");
    (void)psre_m035_render(); /* a drawing hiccup must never make the whole GUI look failed */
    return true;
}

static bool point_in(int32_t x, int32_t y, int32_t rx, int32_t ry, int32_t rw, int32_t rh) {
    return x >= rx && y >= ry && x < rx + rw && y < ry + rh;
}

/* True if a visible window covers screen point (x, y). */
static bool window_at(int32_t x, int32_t y) {
    for (psre_m034_window_id_t id = 0; id < PSRE_M034_MAX_WINDOWS; ++id) {
        psre_m034_window_info_t wi;
        if (psre_m034_get_window(id, &wi) && wi.visible && point_in(x, y, wi.x, wi.y, wi.width, wi.height)) {
            return true;
        }
    }
    return false;
}

void psre_m035_toggle_start_menu(void) {
    if (!status.initialized) {
        return;
    }
    status.start_menu_open = !status.start_menu_open;
    if (status.start_menu_open) {
        status.selected_menu_item = 0;
    }
    (void)psre_m034_render();
}

bool psre_m035_launch_app(psre_m035_app_t app) {
    if (!status.initialized || app >= PSRE_M035_APP_COUNT) {
        return false;
    }
    uint32_t sw = screen_width(), sh = screen_height();
    int32_t ww = sw > 600u ? 520 : (int32_t)sw - 40;
    int32_t wh = sh > 420u ? 300 : (int32_t)sh - 80;
    if (app == PSRE_M035_APP_TERMINAL) { /* terminal gets a larger window */
        ww = sw > 720u ? 680 : (int32_t)sw - 40;
        wh = sh > 520u ? 400 : (int32_t)sh - 80;
    }
    if (app == PSRE_M035_APP_RECOVERY) {
        /* Recovery Manager scales with the screen: its window size comes from its own layout, which also
           guarantees every button fits inside the window (see psre_m041_preferred_window_size). */
        int32_t rw, rh;
        if (psre_m041_preferred_window_size(sw, sh, (int32_t)sh - TASKBAR_HEIGHT - 20, &rw, &rh)) {
            ww = rw;
            wh = rh;
        }
    }
    if (app == PSRE_M035_APP_FILE_EXPLORER) {
        /* File Explorer scales like the Recovery Manager: more table rows and roomier controls on bigger
         * screens. */
        int32_t fw, fh;
        if (psre_m042_preferred_window_size(sw, sh, (int32_t)sh - TASKBAR_HEIGHT - 20, &fw, &fh)) {
            ww = fw;
            wh = fh;
        }
    }
    if (ww < 96) {
        ww = 96;
    }
    if (wh < 64) {
        wh = 64;
    }
    int32_t x = ((int32_t)sw - ww) / 2;
    int32_t y = ((int32_t)sh - wh - TASKBAR_HEIGHT) / 2;
    if (!psre_m036_launch(app_ids[app], x, y, ww, wh)) {
        return false;
    }
    if (app == PSRE_M035_APP_TERMINAL) { /* custom-drawn content: no widget container */
        if (!psre_m061_open(app_ids[app])) {
            (void)psre_m036_stop(app_ids[app]);
            return false;
        }
        ++status.app_launches;
        status.start_menu_open = false;
        (void)psre_m035_render();
        return true;
    }
    app_containers[app] = psre_m038_create_container(app_ids[app]);
    if (app_containers[app] == PSRE_M038_INVALID_CONTAINER) {
        (void)psre_m036_stop(app_ids[app]);
        return false;
    }
    psre_m034_window_info_t app_window;
    psre_m038_container_info_t container_info;
    if (app != PSRE_M035_APP_RECOVERY && app != PSRE_M035_APP_FILE_EXPLORER &&
        psre_m038_get_container(app_containers[app], &container_info) && container_info.widget_count == 0u) {
        psre_m036_app_info_t app_info;
        if (psre_m036_get_app(app_ids[app], &app_info) &&
            psre_m034_get_window(app_info.window, &app_window) && app_window.width >= 360 &&
            app_window.height >= 220) {
            /* Large text needs more body height; anchor the controls to the window bottom then. */
            int32_t base = 132;
            if (psre_m033_ui_large()) {
                int32_t b = app_window.height - 26 - 86;
                if (b > base) {
                    base = b;
                }
            }
            (void)psre_m038_add_label(app_containers[app], "Window-scoped controls", 10, base, 220);
            (void)psre_m038_add_button(app_containers[app], "Refresh", 10, base + 26, 96, 28,
                                       shell_widget_action, 0);
            (void)psre_m038_add_checkbox(app_containers[app], "Enabled", 120, base + 30, 150, true);
        }
    }
    if (app == PSRE_M035_APP_RECOVERY && !psre_m041_initialize(app_containers[app])) {
        serial_write("[M035] Recovery Manager GUI failed to initialize; window closed.\n");
        (void)psre_m036_stop(app_ids[app]);
        (void)psre_m038_destroy_container(app_containers[app]);
        app_containers[app] = PSRE_M038_INVALID_CONTAINER;
        return false;
    }
    if (app == PSRE_M035_APP_FILE_EXPLORER && !psre_m042_initialize(app_containers[app])) {
        serial_write("[M035] File Explorer GUI failed to initialize; window closed.\n");
        (void)psre_m036_stop(app_ids[app]);
        (void)psre_m038_destroy_container(app_containers[app]);
        app_containers[app] = PSRE_M038_INVALID_CONTAINER;
        return false;
    }
    ++status.app_launches;
    status.start_menu_open = false;
    (void)psre_m035_render();
    return true;
}

bool psre_m035_handle_event(const psre_input_event_t *event) {
    if (!status.initialized || !event) {
        return false;
    }
    ++status.input_events;
    /* diagnostics panel: F12 toggles, Esc closes, a click on its title closes */
    if (event->type == PSRE_INPUT_KEY_DOWN && event->code == 0x45u) {
        psre_m067_toggle();
        (void)psre_m034_render();
        return true;
    }
    if (event->type == PSRE_INPUT_KEY_DOWN && event->code == 0x29u && !status.start_menu_open &&
        psre_m067_visible()) {
        psre_m067_hide();
        (void)psre_m034_render();
        return true;
    }
    if (event->type == PSRE_INPUT_MOUSE_BUTTON_DOWN) {
        const psre_m034_status_t *wmp = psre_m034_get_status();
        if (wmp && psre_m067_hit_title(wmp->cursor_x, wmp->cursor_y)) {
            psre_m067_hide();
            (void)psre_m034_render();
            return true;
        }
    }
    if (event->type == PSRE_INPUT_KEY_DOWN && event->code == 0x17u && /* Ctrl+Alt+T opens the terminal */
        (event->modifiers & 0x11u) && (event->modifiers & 0x44u)) {
        return psre_m035_launch_app(PSRE_M035_APP_TERMINAL);
    }
    if (event->type == PSRE_INPUT_KEY_DOWN || event->type == PSRE_INPUT_KEY_REPEAT) {
        if (status.start_menu_open) {
            if (event->code == 0x52u) {
                status.selected_menu_item =
                    (uint8_t)((status.selected_menu_item + MENU_ITEMS - 1u) % MENU_ITEMS);
                (void)psre_m034_render();
                return true;
            }
            if (event->code == 0x51u) {
                status.selected_menu_item = (uint8_t)((status.selected_menu_item + 1u) % MENU_ITEMS);
                (void)psre_m034_render();
                return true;
            }
            if (event->character == 0x1bu) {
                status.start_menu_open = false;
                (void)psre_m034_render();
                return true;
            }
            if (event->character == '\n') {
                return psre_m035_launch_app((psre_m035_app_t)status.selected_menu_item);
            }
        } else if (event->character == 0x1bu) {
            status.start_menu_open = false;
            (void)psre_m034_render();
            return false;
        }
    }
    if (event->type == PSRE_INPUT_MOUSE_BUTTON_DOWN && event->code == 1u) {
        const psre_m034_status_t *wm = psre_m034_get_status();
        if (!wm) {
            return false;
        }
        int32_t x = wm->cursor_x, y = wm->cursor_y;
        uint32_t h = screen_height();
        int32_t task_y = (int32_t)h - TASKBAR_HEIGHT;
        if (point_in(x, y, 7, task_y + 3, START_WIDTH, 24)) {
            psre_m035_toggle_start_menu();
            return true;
        }
        if (status.start_menu_open) {
            int32_t menu_y = task_y - (int32_t)(MENU_ROW_HEIGHT * MENU_ITEMS) - 8;
            if (menu_y < 4) {
                menu_y = 4;
            }
            if (point_in(x, y, 8, menu_y, MENU_WIDTH, (int32_t)(MENU_ROW_HEIGHT * MENU_ITEMS + 8u))) {
                int32_t row = (y - menu_y - 4) / MENU_ROW_HEIGHT;
                if (row >= 0 && row < (int32_t)MENU_ITEMS) {
                    return psre_m035_launch_app((psre_m035_app_t)row);
                }
            } else {
                status.start_menu_open = false;
            }
        }
        /* Desktop icons only when no window covers that spot: a click on a window (for example the File
           Explorer's Back button above the Recovery icon on a 640x480 screen) belongs to the window. */
        bool on_desktop = !window_at(x, y);
        if (on_desktop && point_in(x, y, 24, 54, 68, 68)) {
            return psre_m035_launch_app(PSRE_M035_APP_RECOVERY);
        }
        if (on_desktop && point_in(x, y, 24, 132, 68, 68)) {
            return psre_m035_launch_app(PSRE_M035_APP_SYSTEM_INFO);
        }
        if (on_desktop && point_in(x, y, 24, 210, 68, 68)) {
            return psre_m035_launch_app(PSRE_M035_APP_USB_MANAGER);
        }
        if (on_desktop && screen_height() > 340u && point_in(x, y, 24, 288, 68, 68)) {
            return psre_m035_launch_app(PSRE_M035_APP_TERMINAL);
        }
        if (point_in(x, y, 94, task_y + 4, 22, 22)) {
            return psre_m035_launch_app(PSRE_M035_APP_RECOVERY);
        }
        if (point_in(x, y, 120, task_y + 4, 22, 22)) {
            return psre_m035_launch_app(PSRE_M035_APP_SYSTEM_INFO);
        }
        if (point_in(x, y, 146, task_y + 4, 22, 22)) {
            return psre_m035_launch_app(PSRE_M035_APP_USB_MANAGER);
        }
        if (point_in(x, y, 172, task_y + 4, 22, 22)) {
            return psre_m035_launch_app(PSRE_M035_APP_TERMINAL);
        }
        (void)psre_m034_render();
    }
    return false;
}

const psre_m035_status_t *psre_m035_get_status(void) {
    return &status;
}

void psre_m035_report(void) {
    serial_write("\n--- M035 GUI SHELL ---\nInitialized=");
    serial_write(status.initialized ? "yes" : "no");
    serial_write(" start_menu=");
    serial_write(status.start_menu_open ? "open" : "closed");
    serial_write(" selected=");
    serial_write_char((char)('0' + status.selected_menu_item));
    serial_write(" app_launches=");
    char b[11];
    uint8_t n = 0;
    uint32_t v = status.app_launches;
    do {
        b[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v && n < sizeof(b));
    while (n) {
        serial_write_char(b[--n]);
    }
    serial_write(" uptime_seconds=");
    uint64_t sec = psre_pit_ticks() / 100u;
    char c[21];
    n = 0;
    do {
        c[n++] = (char)('0' + sec % 10u);
        sec /= 10u;
    } while (sec && n < sizeof(c));
    while (n) {
        serial_write_char(c[--n]);
    }
    serial_write("\n");
}
