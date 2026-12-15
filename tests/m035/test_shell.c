#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <psre/m035/shell.h>
#include <psre/m038/container.h>
#include <psre/m042/file_explorer.h>
#include <psre/m041/recovery_manager.h>
#include <psre/m030/input.h>
#include <psre/m031/framebuffer.h>
#include <psre/m032/graphics.h>
#include <psre/m033/font.h>
#include <psre/m003/pit.h>
#include <psre/serial.h>
#include "../common/m062_stub.h"
#include <psre/m072/clock.h>

extern bool psre_test_cmos_ok;
extern psre_m072_cmos_raw_t psre_test_cmos_raw;

static psre_m031_framebuffer_t fb;
static psre_m030_status_t input_status;
static psre_m034_status_t wm_status;
static psre_m030_event_callback_t saved_callback;
static psre_m034_desktop_painter_t saved_painter;
static void *saved_context;
static unsigned draws, launches;
static psre_m034_window_id_t next_id;
static psre_m034_window_info_t win[8];

bool psre_m041_initialize(psre_m038_container_id_t container) {
    (void)container;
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

bool psre_m042_initialize(psre_m038_container_id_t container) {
    (void)container;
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

bool psre_m042_handle_event(const psre_input_event_t *event) {
    (void)event;
    return false;
}

const psre_m030_status_t *psre_m030_get_status(void) {
    return &input_status;
}

bool psre_m030_subscribe(uint8_t type, psre_m030_event_callback_t cb, void *ctx,
                         psre_m030_subscription_t *out) {
    assert(type == PSRE_M030_ANY_EVENT && cb && out);
    saved_callback = cb;
    saved_context = ctx;
    *out = 1;
    return true;
}

const psre_m031_framebuffer_t *psre_m031_get(void) {
    return &fb;
}

bool psre_m032_initialize(void) {
    return fb.available;
}

bool psre_m033_initialize(void) {
    return fb.available;
}

static bool ui_large_flag;

void psre_m033_set_ui_large(bool l) {
    ui_large_flag = l;
}

bool psre_m033_ui_large(void) {
    return ui_large_flag;
}

psre_m033_text_size_t psre_m033_measure(const char *t, psre_m033_font_t f, uint8_t sp) {
    (void)f;
    psre_m033_text_size_t r = {0, 8};
    while (t && *t++) {
        r.width += 8u + sp;
    }
    return r;
}

bool psre_m032_clear(psre_m032_color_t c) {
    (void)c;
    ++draws;
    return true;
}

bool psre_m032_fill_rect(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t c) {
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)c;
    ++draws;
    return true;
}

bool psre_m032_draw_rect(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t c) {
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)c;
    ++draws;
    return true;
}

bool psre_m032_draw_line(int32_t x, int32_t y, int32_t a, int32_t b, psre_m032_color_t c) {
    (void)x;
    (void)y;
    (void)a;
    (void)b;
    (void)c;
    ++draws;
    return true;
}

bool psre_m032_fill_circle(int32_t x, int32_t y, int32_t r, psre_m032_color_t c) {
    (void)x;
    (void)y;
    (void)r;
    (void)c;
    ++draws;
    return true;
}

bool psre_m032_draw_circle(int32_t x, int32_t y, int32_t r, psre_m032_color_t c) {
    (void)x;
    (void)y;
    (void)r;
    (void)c;
    ++draws;
    return true;
}

bool psre_m032_draw_pixel(int32_t x, int32_t y, psre_m032_color_t c) {
    (void)x;
    (void)y;
    (void)c;
    ++draws;
    return true;
}

bool psre_m032_draw_triangle(int32_t a, int32_t b, int32_t c, int32_t d, int32_t e, int32_t f,
                             psre_m032_color_t g) {
    (void)a;
    (void)b;
    (void)c;
    (void)d;
    (void)e;
    (void)f;
    (void)g;
    ++draws;
    return true;
}

bool psre_m032_fill_triangle(int32_t a, int32_t b, int32_t c, int32_t d, int32_t e, int32_t f,
                             psre_m032_color_t g) {
    (void)a;
    (void)b;
    (void)c;
    (void)d;
    (void)e;
    (void)f;
    (void)g;
    ++draws;
    return true;
}

bool psre_m032_draw_bitmap(int32_t x, int32_t y, const psre_m032_bitmap_t *b) {
    (void)x;
    (void)y;
    (void)b;
    ++draws;
    return true;
}

bool psre_m032_clip_rect(psre_m032_rect_t *r) {
    return r != 0;
}

static char drawn_text[8192]; /* every string drawn, newline separated (cleared by the clock tests) */
static size_t drawn_len;

bool psre_m033_draw_string(const char *s, const psre_m033_text_style_t *st) {
    assert(s && st);
    ++draws;
    for (const char *p = s; *p && drawn_len + 2u < sizeof(drawn_text); ++p) {
        drawn_text[drawn_len++] = *p;
    }
    if (drawn_len + 1u < sizeof(drawn_text)) {
        drawn_text[drawn_len++] = '\n';
    }
    drawn_text[drawn_len] = 0;
    return true;
}

static uint64_t fake_ticks = 123400u;

uint64_t psre_pit_ticks(void) {
    return fake_ticks;
}

void serial_write(const char *s) {
    (void)s;
}

void serial_write_char(char c) {
    (void)c;
}

const psre_m034_status_t *psre_m034_get_status(void) {
    return &wm_status;
}

static psre_m034_desktop_painter_t saved_overlay;

bool psre_m034_set_desktop_painter(psre_m034_desktop_painter_t p) {
    saved_painter = p;
    return p != 0;
}

bool psre_m034_set_overlay_painter(psre_m034_desktop_painter_t p) {
    saved_overlay = p;
    return p != 0;
}

static psre_m034_window_painter_t saved_window_painter;
static unsigned window_paints;

bool psre_m034_set_window_painter(psre_m034_window_painter_t p) {
    saved_window_painter = p;
    return p != 0;
}

static bool render_result = true;
static unsigned render_calls;

bool psre_m034_render(void) {
    ++draws;
    ++render_calls;
    if (saved_painter) {
        (void)saved_painter();
    }
    if (saved_window_painter) { /* the real M034 calls it once per window, back to front */
        ++window_paints;
        (void)saved_window_painter(0);
    }
    if (saved_overlay) {
        (void)saved_overlay();
    }
    return render_result;
}

#include <psre/m067/diag.h>
static bool diag_visible_flag;
static int diag_toggles, diag_hides;

void psre_m067_toggle(void) {
    ++diag_toggles;
    diag_visible_flag = !diag_visible_flag;
}

void psre_m067_hide(void) {
    ++diag_hides;
    diag_visible_flag = false;
}

bool psre_m067_visible(void) {
    return diag_visible_flag;
}

bool psre_m067_render(void) {
    return true;
}

bool psre_m067_hit_title(int32_t x, int32_t y) {
    (void)x;
    (void)y;
    return diag_visible_flag && x >= 100 && x < 200 && y >= 34 && y < 56;
}

/* M061 terminal is covered by tests/m061 */
bool psre_m061_open(psre_m036_app_id_t a) {
    (void)a;
    return true;
}

bool psre_m061_on_event(psre_m036_app_id_t a, const psre_input_event_t *e, void *s) {
    (void)a;
    (void)e;
    (void)s;
    return false;
}

bool psre_m061_render(void) {
    return true;
}

bool psre_m061_render_window(psre_m034_window_id_t w) {
    (void)w;
    return true;
}

psre_m034_window_id_t psre_m034_create_window(const char *title, int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)title;
    if (next_id >= 8) {
        return PSRE_M034_INVALID_WINDOW;
    }
    psre_m034_window_id_t id = next_id++;
    win[id] = (psre_m034_window_info_t){.id = id, .x = x, .y = y, .width = w, .height = h, .visible = true};
    return id;
}

bool psre_m034_set_text(psre_m034_window_id_t id, const char *s) {
    if (id >= 8) {
        return false;
    }
    strncpy(win[id].text, s, sizeof(win[id].text) - 1);
    ++launches;
    return true;
}

bool psre_m034_get_window(psre_m034_window_id_t id, psre_m034_window_info_t *out) {
    if (id >= next_id) {
        return false;
    }
    *out = win[id];
    return true;
}

bool psre_m034_focus(psre_m034_window_id_t id) {
    if (id >= next_id) {
        return false;
    }
    wm_status.focused_window = id;
    return true;
}

bool psre_m034_destroy_window(psre_m034_window_id_t id) {
    if (id >= next_id) {
        return false;
    }
    win[id].id = PSRE_M034_INVALID_WINDOW;
    return true;
}

static void send(psre_input_event_t e) {
    assert(saved_callback);
    saved_callback(&e, saved_context);
}

int main(void) {
    fb = (psre_m031_framebuffer_t){
        .available = true, .width = 800, .height = 600, .pitch = 3200, .bytes_per_pixel = 4};
    input_status.initialized = true;
    wm_status.initialized = true;
    render_result = false;          /* the first render reports a drawing hiccup ... */
    assert(psre_m035_initialize()); /* ... which must NOT make GUI initialization fail (M049 relies on it) */
    /* Window contents are painted per window, back to front, so background controls never cover a window in
       front of them (the overlay keeps only taskbar, menu, diagnostics and modal dialogs). */
    assert(saved_window_painter != 0 && saved_overlay != 0);
    unsigned paints_before = window_paints;
    (void)psre_m034_render();
    assert(window_paints == paints_before + 1u);
    render_result = true;
    assert(saved_callback && saved_painter);
    assert(psre_m035_get_status()->initialized);
    assert(ui_large_flag); /* desktop switches the UI text to the large size */
    assert(psre_m035_draw_desktop());
    assert(psre_m035_render());

    psre_m035_toggle_start_menu();
    assert(psre_m035_get_status()->start_menu_open);
    psre_input_event_t down = {
        .type = PSRE_INPUT_KEY_DOWN, .device = PSRE_INPUT_DEVICE_KEYBOARD, .code = 0x51};
    send(down);
    assert(psre_m035_get_status()->selected_menu_item == 1);
    psre_input_event_t enter = {
        .type = PSRE_INPUT_KEY_DOWN, .device = PSRE_INPUT_DEVICE_KEYBOARD, .character = '\n'};
    send(enter);
    assert(!psre_m035_get_status()->start_menu_open);
    assert(psre_m035_get_status()->app_launches == 1);
    assert(launches == 1);
    assert(
        strcmp(win[0].text,
               "SYSTEM INFORMATION\n\nArchitecture: x86_64\nBoot: UEFI / Limine\nGraphics: M031-M033\nWindow "
               "Manager: M034\nGUI Shell: M035\nApplication Framework: M036\n\nClock: CMOS RTC + time zone "
               "(M072)") == 0);

    assert(psre_m035_launch_app(PSRE_M035_APP_RECOVERY));
    assert(psre_m035_launch_app(PSRE_M035_APP_USB_MANAGER));
    assert(psre_m035_launch_app(PSRE_M035_APP_SETTINGS));
    assert(psre_m035_get_status()->app_launches == 4);
    assert(psre_m038_get_status()->container_count == 4u);
    psre_m038_container_info_t first_container;
    assert(psre_m038_get_container(0, &first_container));
    assert(first_container.widget_count == 3u);
    assert(psre_m035_get_status()->uptime_seconds == 1234u);

    /* Mouse opens Start and selects a menu row. */
    wm_status.cursor_x = 20;
    wm_status.cursor_y = 580;
    psre_input_event_t mouse_down = {
        .type = PSRE_INPUT_MOUSE_BUTTON_DOWN, .device = PSRE_INPUT_DEVICE_MOUSE, .code = 1, .buttons = 1};
    send(mouse_down);
    assert(psre_m035_get_status()->start_menu_open);
    wm_status.cursor_x = 30;
    wm_status.cursor_y = 521; /* File Explorer row in the six-item menu */
    send(mouse_down);
    assert(!psre_m035_get_status()->start_menu_open);
    assert(psre_m035_get_status()->app_launches == 5);

    /* Desktop Recovery icon is a launcher. */
    wm_status.cursor_x = 30;
    wm_status.cursor_y = 60;
    send(mouse_down);
    assert(psre_m035_get_status()->app_launches == 6);

    /* Sixth Start Menu item launches the Terminal. */
    psre_m035_toggle_start_menu();
    wm_status.cursor_x = 30;
    wm_status.cursor_y = 551;
    send(mouse_down);
    assert(psre_m035_get_status()->app_launches == 7);
    /* Ctrl+Alt+T, the desktop Terminal icon and the taskbar quick-launch all open the terminal. */
    psre_input_event_t cat = {
        .type = PSRE_INPUT_KEY_DOWN, .device = PSRE_INPUT_DEVICE_KEYBOARD, .code = 0x17, .modifiers = 0x05};
    send(cat);
    assert(psre_m035_get_status()->app_launches == 8);
    wm_status.cursor_x = 30;
    wm_status.cursor_y = 295;
    send(mouse_down);
    assert(psre_m035_get_status()->app_launches == 9);
    wm_status.cursor_x = 180;
    wm_status.cursor_y = 580;
    send(mouse_down);
    assert(psre_m035_get_status()->app_launches == 10);
    /* the taskbar clock keeps running without input: redraw only when the displayed second changes */
    {
        (void)psre_m035_render(); /* shows second 1234 */
        unsigned r0 = render_calls;
        assert(!psre_m035_refresh_clock() && render_calls == r0); /* same second: nothing to do */
        fake_ticks += 40u;
        assert(!psre_m035_refresh_clock() && render_calls == r0); /* still 1234 */
        fake_ticks += 100u;
        assert(psre_m035_refresh_clock() && render_calls == r0 + 1u);  /* 1235: redrawn */
        assert(!psre_m035_refresh_clock() && render_calls == r0 + 1u); /* and only once */
        fake_ticks += 1000u;
        assert(psre_m035_refresh_clock() && render_calls == r0 + 2u); /* many seconds later: one redraw */
    }
    /* diagnostics panel keys/mouse: F12 toggles, Esc closes, clicking the title closes */
    {
        psre_input_event_t f12 = {
            .type = PSRE_INPUT_KEY_DOWN, .device = PSRE_INPUT_DEVICE_KEYBOARD, .code = 0x45};
        send(f12);
        assert(diag_toggles == 1 && diag_visible_flag);
        psre_input_event_t esc = {
            .type = PSRE_INPUT_KEY_DOWN, .device = PSRE_INPUT_DEVICE_KEYBOARD, .code = 0x29};
        send(esc);
        assert(diag_hides == 1 && !diag_visible_flag);
        send(f12);
        assert(diag_visible_flag);
        wm_status.cursor_x = 150;
        wm_status.cursor_y = 40;
        send(mouse_down);
        assert(diag_hides == 2 && !diag_visible_flag);
    }
    /* without an RTC the tray shows the uptime */
    {
        drawn_len = 0;
        (void)psre_m035_render();
        assert(strstr(drawn_text, "uptime\n"));
    }
    /* with an RTC: local time and date in the tray, redraw once per wall-clock second */
    {
        psre_m072_cmos_raw_t raw = {.second = 0x05,
                                    .minute = 0x39,
                                    .hour = 0x09,
                                    .day = 0x15,
                                    .month = 0x12,
                                    .year = 0x26,
                                    .century = 0x20,
                                    .status_b = 0x02};
        psre_test_cmos_raw = raw;
        psre_test_cmos_ok = true;
        assert(psre_m072_initialize("tz=+07:00"));
        drawn_len = 0;
        (void)psre_m035_render();
        assert(strstr(drawn_text, "16:39:05\n15 Dec 2026\n"));
        assert(!psre_m035_get_status()->calendar_open);
        unsigned r0 = render_calls;
        assert(!psre_m035_refresh_clock() && render_calls == r0);
        fake_ticks += 100u;
        assert(psre_m035_refresh_clock() && render_calls == r0 + 1u);
        assert(!psre_m035_refresh_clock() && render_calls == r0 + 1u);
        /* changing the time zone changes the shown second: redrawn on the next refresh */
        assert(psre_m072_set_offset_minutes(0));
        assert(psre_m035_refresh_clock() && render_calls == r0 + 2u);
        assert(psre_m072_set_offset_minutes(420));
        (void)psre_m035_render();

        /* clicking the clock tray (right end of the taskbar) opens the calendar flyout */
        psre_input_event_t click = {
            .type = PSRE_INPUT_MOUSE_BUTTON_DOWN, .device = PSRE_INPUT_DEVICE_MOUSE, .code = 1, .buttons = 1};
        wm_status.cursor_x = 800 - 8 - 112 + 50;
        wm_status.cursor_y = 600 - 15;
        drawn_len = 0;
        send(click);
        const psre_m035_status_t *st = psre_m035_get_status();
        assert(st->calendar_open && st->calendar_year == 2026 && st->calendar_month == 12);
        assert(strstr(drawn_text, "Tuesday, 15 December 2026"));
        assert(strstr(drawn_text, "UTC+07:00   Uptime "));
        assert(strstr(drawn_text, "December 2026"));
        assert(strstr(drawn_text, "Mo\nTu\nWe\nTh\nFr\nSa\nSu\n1\n2\n"));
        assert(strstr(drawn_text, "\n31\n"));
        /* flyout origin: (800-288-8, 600-30-278-8) = (504, 284); next-month button at +252,+74 */
        wm_status.cursor_x = 504 + 288 - 14 - 11;
        wm_status.cursor_y = 284 + 74 + 11;
        send(click);
        assert(st->calendar_open && st->calendar_year == 2027 && st->calendar_month == 1);
        wm_status.cursor_x = 504 + 14 + 11; /* previous month, twice */
        send(click);
        send(click);
        assert(st->calendar_year == 2026 && st->calendar_month == 11);
        drawn_len = 0;
        (void)psre_m035_render();
        assert(strstr(drawn_text, "November 2026") && strstr(drawn_text, "\n30\n") &&
               !strstr(drawn_text, "\n31\n"));
        wm_status.cursor_x = 504 + 144; /* the month title returns to today */
        send(click);
        assert(st->calendar_month == 12 && st->calendar_open);
        wm_status.cursor_x = 504 + 100; /* elsewhere inside: stays open */
        wm_status.cursor_y = 284 + 200;
        send(click);
        assert(st->calendar_open);
        /* Esc closes it */
        psre_input_event_t esc_key = {
            .type = PSRE_INPUT_KEY_DOWN, .device = PSRE_INPUT_DEVICE_KEYBOARD, .character = 0x1b};
        send(esc_key);
        assert(!st->calendar_open);
        /* the clock toggles it; a click outside closes it; opening Start closes it */
        wm_status.cursor_x = 800 - 60;
        wm_status.cursor_y = 600 - 15;
        send(click);
        assert(st->calendar_open);
        send(click);
        assert(!st->calendar_open);
        send(click);
        wm_status.cursor_x = 400;
        wm_status.cursor_y = 100;
        send(click);
        assert(!st->calendar_open);
        psre_m035_toggle_calendar();
        assert(st->calendar_open);
        psre_m035_toggle_start_menu();
        assert(st->start_menu_open && !st->calendar_open);
        psre_m035_toggle_start_menu();
        /* January 2027 starts on a Friday: four blank cells, then 1 */
        psre_m035_toggle_calendar();
        wm_status.cursor_x = 504 + 288 - 14 - 11;
        wm_status.cursor_y = 284 + 74 + 11;
        send(click);
        assert(st->calendar_year == 2027 && st->calendar_month == 1);
        psre_m035_toggle_calendar();
        assert(!st->calendar_open);
        psre_test_cmos_ok = false;
    }
    assert(draws > 0);
    puts("M035 GUI shell host tests: PASS");
    return 0;
}
