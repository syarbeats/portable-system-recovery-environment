/* Test double for the M062 3D theme: lets GUI module tests run without the pixel pipeline.
   Include after the psre headers in a test's single translation unit. */
#ifndef PSRE_TEST_M062_STUB_H
#define PSRE_TEST_M062_STUB_H
#include <psre/m062/ui3d.h>
#include <psre/m033/font.h>
static unsigned m062_stub_calls;
/* Tests that count M032/M033 draw calls define M062_STUB_USE_M032: the stub then forwards to them like the
   real theme does (fill + outline + label). */
#ifdef M062_STUB_USE_M032
#define M062_FWD_FILL(x, y, w, h, c) ((void)psre_m032_fill_rect((x), (y), (w), (h), (c)))
#define M062_FWD_RECT(x, y, w, h, c) ((void)psre_m032_draw_rect((x), (y), (w), (h), (c)))

static void m062_fwd_text(const char *t, int32_t x, int32_t y, uint32_t w, psre_m032_color_t c) {
    psre_m033_text_style_t st = {.x = x,
                                 .y = y,
                                 .width = w,
                                 .height = 12,
                                 .spacing = 1,
                                 .font = PSRE_M033_FONT_8X8,
                                 .foreground = c,
                                 .background = {0, 0, 0},
                                 .opaque_background = false};
    (void)psre_m033_draw_string(t, &st);
}
#else
#define M062_FWD_FILL(x, y, w, h, c) ((void)(x), (void)(y), (void)(w), (void)(h), (void)(c))
#define M062_FWD_RECT(x, y, w, h, c) ((void)(x), (void)(y), (void)(w), (void)(h), (void)(c))

static void m062_fwd_text(const char *t, int32_t x, int32_t y, uint32_t w, psre_m032_color_t c) {
    (void)t;
    (void)x;
    (void)y;
    (void)w;
    (void)c;
}
#endif
psre_m032_color_t psre_m062_mix(psre_m032_color_t a, psre_m032_color_t b, uint8_t t) {
    (void)b;
    (void)t;
    return a;
}

psre_m032_color_t psre_m062_lighten(psre_m032_color_t c, uint8_t a) {
    (void)a;
    return c;
}

psre_m032_color_t psre_m062_darken(psre_m032_color_t c, uint8_t a) {
    (void)a;
    return c;
}

bool psre_m062_fill(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t c) {
    M062_FWD_FILL(x, y, w, h, c);
    ++m062_stub_calls;
    return true;
}

bool psre_m062_blend(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t c, uint8_t a) {
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)c;
    (void)a;
    ++m062_stub_calls;
    return true;
}

bool psre_m062_gradient_v(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t t,
                          psre_m032_color_t b) {
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)t;
    (void)b;
    ++m062_stub_calls;
    return true;
}

bool psre_m062_round_gradient(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint8_t k,
                              psre_m032_color_t t, psre_m032_color_t b) {
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)r;
    (void)k;
    (void)t;
    (void)b;
    ++m062_stub_calls;
    return true;
}

bool psre_m062_round_blend(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint8_t k,
                           psre_m032_color_t c, uint8_t a) {
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)r;
    (void)k;
    (void)c;
    (void)a;
    ++m062_stub_calls;
    return true;
}

bool psre_m062_shadow(int32_t x, int32_t y, int32_t w, int32_t h, int32_t bl, int32_t dx, int32_t dy,
                      uint8_t s) {
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)bl;
    (void)dx;
    (void)dy;
    (void)s;
    ++m062_stub_calls;
    return true;
}

bool psre_m062_round_shadow(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, int32_t bl, int32_t dy,
                            uint8_t a) {
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)r;
    (void)bl;
    (void)dy;
    (void)a;
    ++m062_stub_calls;
    return true;
}

bool psre_m062_bevel(int32_t x, int32_t y, int32_t w, int32_t h, bool r, uint8_t s) {
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)r;
    (void)s;
    ++m062_stub_calls;
    return true;
}

bool psre_m062_button(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t b,
                      psre_m062_button_state_t s) {
    (void)s;
    M062_FWD_FILL(x, y, w, h, b);
    M062_FWD_RECT(x, y, w, h, b);
    ++m062_stub_calls;
    return true;
}

bool psre_m062_inset(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t f) {
    M062_FWD_FILL(x, y, w, h, f);
    ++m062_stub_calls;
    return true;
}

bool psre_m062_tile(int32_t x, int32_t y, int32_t s, psre_m032_color_t b) {
    (void)x;
    (void)y;
    (void)s;
    (void)b;
    ++m062_stub_calls;
    return true;
}

bool psre_m062_orb(int32_t x, int32_t y, int32_t r, psre_m032_color_t b) {
    (void)x;
    (void)y;
    (void)r;
    (void)b;
    ++m062_stub_calls;
    return true;
}

bool psre_m062_text(const char *s, int32_t x, int32_t y, uint32_t w, psre_m032_color_t f) {
    m062_fwd_text(s, x, y, w, f);
    ++m062_stub_calls;
    return true;
}

bool psre_m062_text_shadow(const char *s, int32_t x, int32_t y, uint32_t w, psre_m032_color_t f,
                           psre_m032_color_t sh) {
    (void)s;
    (void)x;
    (void)y;
    (void)w;
    (void)f;
    (void)sh;
    ++m062_stub_calls;
    return true;
}

bool psre_m062_button_text(int32_t x, int32_t y, int32_t w, int32_t h, const char *l, psre_m032_color_t b,
                           psre_m062_button_state_t s, bool f) {
    (void)s;
    (void)f;
    M062_FWD_FILL(x, y, w, h, b);
    M062_FWD_RECT(x, y, w, h, b);
    m062_fwd_text(l, x + 6, y + (h - 8) / 2, (uint32_t)(w - 12), b);
    ++m062_stub_calls;
    return true;
}

bool psre_m062_textfield(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t f, bool foc) {
    (void)foc;
    M062_FWD_FILL(x, y, w, h, f);
    M062_FWD_RECT(x, y, w, h, f);
    ++m062_stub_calls;
    return true;
}

bool psre_m062_checkbox(int32_t x, int32_t y, bool c, bool f, bool e) {
    psre_m032_color_t k = {0, 0, 0};
    (void)c;
    (void)f;
    (void)e;
    M062_FWD_RECT(x, y, 14, 14, k);
    ++m062_stub_calls;
    return true;
}

bool psre_m062_progress(int32_t x, int32_t y, int32_t w, int32_t h, int32_t v, int32_t mn, int32_t mx,
                        psre_m032_color_t a) {
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)v;
    (void)mn;
    (void)mx;
    (void)a;
    ++m062_stub_calls;
    return true;
}

bool psre_m062_draw_background(void) {
    ++m062_stub_calls;
    return true;
}

bool psre_m062_draw_cursor(int32_t x, int32_t y) {
    (void)x;
    (void)y;
    ++m062_stub_calls;
    return true;
}
#endif
