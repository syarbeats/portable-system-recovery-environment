#include <psre/m062/ui3d.h>
#include <psre/m031/framebuffer.h>
#include <psre/m033/font.h>

static psre_m032_color_t rgb(uint8_t r, uint8_t g, uint8_t b) {
    psre_m032_color_t c = {r, g, b};
    return c;
}

static const psre_m032_color_t WHITE = {255, 255, 255}, BLACK = {0, 0, 0};

psre_m032_color_t psre_m062_mix(psre_m032_color_t a, psre_m032_color_t b, uint8_t t) {
    psre_m032_color_t c;
    c.red = (uint8_t)(((uint32_t)a.red * (255u - t) + (uint32_t)b.red * t + 127u) / 255u);
    c.green = (uint8_t)(((uint32_t)a.green * (255u - t) + (uint32_t)b.green * t + 127u) / 255u);
    c.blue = (uint8_t)(((uint32_t)a.blue * (255u - t) + (uint32_t)b.blue * t + 127u) / 255u);
    return c;
}

psre_m032_color_t psre_m062_lighten(psre_m032_color_t c, uint8_t amount) {
    return psre_m062_mix(c, WHITE, amount);
}

psre_m032_color_t psre_m062_darken(psre_m032_color_t c, uint8_t amount) {
    return psre_m062_mix(c, BLACK, amount);
}

bool psre_m062_fill(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t c) {
    if (w <= 0 || h <= 0) {
        return true;
    }
    (void)psre_m032_fill_rect(x, y, w, h, c); /* fully off-screen: nothing drawn, not an error */
    return true;
}

/* ---- clipped alpha blend ------------------------------------------------ */
bool psre_m062_blend(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t c, uint8_t alpha) {
    const psre_m031_framebuffer_t *fb = psre_m031_get();
    if (!fb || !fb->available) {
        return false;
    }
    if (w <= 0 || h <= 0 || !alpha) {
        return true; /* nothing to draw is not an error */
    }
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (w <= 0 || h <= 0 || (uint64_t)x >= fb->width || (uint64_t)y >= fb->height) {
        return true; /* fully clipped */
    }
    return psre_m031_blend_rect((uint64_t)x, (uint64_t)y, (uint64_t)w, (uint64_t)h, c.red, c.green, c.blue,
                                alpha);
}

bool psre_m062_gradient_v(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t top,
                          psre_m032_color_t bottom) {
    if (w <= 0 || h <= 0) {
        return false;
    }
    bool ok = true;
    for (int32_t i = 0; i < h; ++i) {
        uint8_t t = (uint8_t)(h > 1 ? (uint32_t)i * 255u / (uint32_t)(h - 1) : 0u);
        ok = psre_m032_fill_rect(x, y + i, w, 1, psre_m062_mix(top, bottom, t)) && ok;
    }
    return ok;
}

/* ---- rounded corners with anti-aliasing --------------------------------- */
static uint32_t isqrt64(uint64_t v) {
    uint64_t r = 0, b = 1ull << 62;
    while (b > v) {
        b >>= 2;
    }
    while (b) {
        if (v >= r + b) {
            v -= r + b;
            r = (r >> 1) + b;
        } else {
            r >>= 1;
        }
        b >>= 2;
    }
    return (uint32_t)r;
}

/* Row i (0 = outermost) of a corner of radius r: whole pixels cut off and coverage (0..255) of the next one.
 */
static void corner_inset(int32_t r, int32_t i, int32_t *ins, uint8_t *cov) {
    int64_t dy = (int64_t)r * 256 - (int64_t)i * 256 - 128; /* Q8 distance from the arc centre */
    int64_t r2 = (int64_t)r * 256 * (int64_t)r * 256, v = r2 - dy * dy;
    if (v < 0) {
        v = 0;
    }
    int64_t inset = (int64_t)r * 256 - (int64_t)isqrt64((uint64_t)v); /* Q8 */
    if (inset < 0) {
        inset = 0;
    }
    *ins = (int32_t)(inset >> 8);
    *cov = (uint8_t)(255 - (inset & 255));
}

static void row_insets(int32_t h, int32_t r, uint8_t corners, int32_t k, int32_t *il, uint8_t *cl,
                       int32_t *ir, uint8_t *cr) {
    *il = *ir = 0;
    *cl = *cr = 255;
    if (k < r) {
        if (corners & PSRE_M062_CORNER_TL) {
            corner_inset(r, k, il, cl);
        }
        if (corners & PSRE_M062_CORNER_TR) {
            corner_inset(r, k, ir, cr);
        }
    } else if (k >= h - r) {
        int32_t i = h - 1 - k;
        if (corners & PSRE_M062_CORNER_BL) {
            corner_inset(r, i, il, cl);
        }
        if (corners & PSRE_M062_CORNER_BR) {
            corner_inset(r, i, ir, cr);
        }
    }
}

bool psre_m062_round_gradient(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint8_t corners,
                              psre_m032_color_t top, psre_m032_color_t bottom) {
    if (w <= 0 || h <= 0) {
        return false;
    }
    if (r * 2 > w) {
        r = w / 2;
    }
    if (r * 2 > h) {
        r = h / 2;
    }
    if (r <= 1 || !corners) {
        return psre_m062_gradient_v(x, y, w, h, top, bottom);
    }
    bool ok = true;
    for (int32_t k = 0; k < h; ++k) {
        uint8_t t = (uint8_t)(h > 1 ? (uint32_t)k * 255u / (uint32_t)(h - 1) : 0u);
        psre_m032_color_t c = psre_m062_mix(top, bottom, t);
        int32_t il, ir;
        uint8_t cl, cr;
        row_insets(h, r, corners, k, &il, &cl, &ir, &cr);
        int32_t x0 = x + il + (cl < 255 ? 1 : 0), x1 = x + w - ir - (cr < 255 ? 1 : 0);
        if (x1 > x0) {
            ok = psre_m032_fill_rect(x0, y + k, x1 - x0, 1, c) && ok;
        }
        if (cl < 255 && cl > 8) {
            ok = psre_m062_blend(x + il, y + k, 1, 1, c, cl) && ok;
        }
        if (cr < 255 && cr > 8) {
            ok = psre_m062_blend(x + w - ir - 1, y + k, 1, 1, c, cr) && ok;
        }
    }
    return ok;
}

bool psre_m062_round_blend(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint8_t corners,
                           psre_m032_color_t c, uint8_t alpha) {
    if (w <= 0 || h <= 0 || !alpha) {
        return false;
    }
    if (r * 2 > w) {
        r = w / 2;
    }
    if (r * 2 > h) {
        r = h / 2;
    }
    if (r <= 1 || !corners) {
        return psre_m062_blend(x, y, w, h, c, alpha);
    }
    bool ok = true;
    for (int32_t k = 0; k < h; ++k) {
        int32_t il, ir;
        uint8_t cl, cr;
        row_insets(h, r, corners, k, &il, &cl, &ir, &cr);
        int32_t x0 = x + il + (cl < 255 ? 1 : 0), x1 = x + w - ir - (cr < 255 ? 1 : 0);
        if (x1 > x0) {
            ok = psre_m062_blend(x0, y + k, x1 - x0, 1, c, alpha) && ok;
        }
        if (cl < 255 && cl > 8) {
            ok = psre_m062_blend(x + il, y + k, 1, 1, c, (uint8_t)((uint32_t)alpha * cl / 255u)) && ok;
        }
        if (cr < 255 && cr > 8) {
            ok =
                psre_m062_blend(x + w - ir - 1, y + k, 1, 1, c, (uint8_t)((uint32_t)alpha * cr / 255u)) && ok;
        }
    }
    return ok;
}

/* ---- shadow / bevel ------------------------------------------------------ */
bool psre_m062_shadow(int32_t x, int32_t y, int32_t w, int32_t h, int32_t blur, int32_t dx, int32_t dy,
                      uint8_t strength) {
    if (w <= 0 || h <= 0 || blur < 0 || dx < 0 || dy < 0 || !strength) {
        return false;
    }
    bool ok = true;
    int32_t sx = x + dx, sy = y + dy;
    /* the parts of the shadow rectangle that stick out from under the window */
    if (dx > 0) {
        ok = psre_m062_blend(x + w, sy, dx, h, BLACK, strength) && ok;
    }
    if (dy > 0) {
        ok = psre_m062_blend(sx, y + h, w - dx > 0 ? w - dx : 0, dy, BLACK, strength) && ok;
    }
    /* soft falloff: 1 px rings around the shadow rectangle */
    for (int32_t d = 1; d <= blur; ++d) {
        uint32_t f = (uint32_t)(blur - d + 1);
        uint8_t a = (uint8_t)((uint32_t)strength * f * f / ((uint32_t)(blur + 1) * (uint32_t)(blur + 1)));
        if (!a) {
            continue;
        }
        int32_t rx = sx - d, ry = sy - d, rw = w + 2 * d, rh = h + 2 * d;
        ok = psre_m062_blend(rx, ry, rw, 1, BLACK, a) && ok;
        ok = psre_m062_blend(rx, ry + rh - 1, rw, 1, BLACK, a) && ok;
        ok = psre_m062_blend(rx, ry + 1, 1, rh - 2, BLACK, a) && ok;
        ok = psre_m062_blend(rx + rw - 1, ry + 1, 1, rh - 2, BLACK, a) && ok;
    }
    return ok;
}

bool psre_m062_bevel(int32_t x, int32_t y, int32_t w, int32_t h, bool raised, uint8_t strength) {
    if (w <= 1 || h <= 1) {
        return false;
    }
    psre_m032_color_t hi = raised ? WHITE : BLACK, lo = raised ? BLACK : WHITE;
    bool ok = psre_m062_blend(x, y, w, 1, hi, strength);
    ok = psre_m062_blend(x, y + 1, 1, h - 1, hi, strength) && ok;
    ok = psre_m062_blend(x + 1, y + h - 1, w - 1, 1, lo, strength) && ok;
    ok = psre_m062_blend(x + w - 1, y + 1, 1, h - 2, lo, strength) && ok;
    return ok;
}

/* Soft shadow for rounded shapes: stacked translucent rounded rectangles, each a pixel larger. */
bool psre_m062_round_shadow(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, int32_t blur, int32_t dy,
                            uint8_t layer_alpha) {
    bool ok = true;
    for (int32_t i = blur; i >= 0; --i) {
        ok = psre_m062_round_blend(x - i, y + dy - i / 2, w + 2 * i, h + 2 * i - i / 2, r + i,
                                   PSRE_M062_CORNER_ALL, BLACK, layer_alpha) &&
             ok;
    }
    return ok;
}

/* ---- controls ------------------------------------------------------------ */
bool psre_m062_button(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t base,
                      psre_m062_button_state_t state) {
    if (w < 6 || h < 6) {
        return false;
    }
    int32_t r = h >= 24 ? 4 : 3;
    bool pressed = state == PSRE_M062_BTN_PRESSED, hover = state == PSRE_M062_BTN_HOVER,
         disabled = state == PSRE_M062_BTN_DISABLED;
    if (disabled) {
        base = rgb(118, 124, 134);
    }
    psre_m032_color_t top, bot;
    if (pressed) {
        top = psre_m062_darken(base, 45);
        bot = psre_m062_darken(base, 12);
    } else {
        top = psre_m062_lighten(base, hover ? 85 : 62);
        bot = psre_m062_darken(base, hover ? 8 : 32);
    }
    psre_m032_color_t rim = psre_m062_darken(base, 150);
    bool ok = psre_m062_round_gradient(x, y, w, h, r, PSRE_M062_CORNER_ALL, rim, rim);
    ok = psre_m062_round_gradient(x + 1, y + 1, w - 2, h - 2, r - 1, PSRE_M062_CORNER_ALL, top, bot) && ok;
    if (pressed) {
        ok = psre_m062_blend(x + 2, y + 1, w - 4, 2, BLACK, 70) && ok; /* inner shadow: pushed in */
    } else if (!disabled) {
        ok = psre_m062_round_blend(x + 2, y + 2, w - 4, (h - 4) / 2, r - 1, PSRE_M062_CORNER_TOP, WHITE,
                                   hover ? 52 : 38) &&
             ok;                                                               /* gloss */
        ok = psre_m062_blend(x + r, y + 1, w - 2 * r, 1, WHITE, 110) && ok;    /* top highlight */
        ok = psre_m062_blend(x + r, y + h - 2, w - 2 * r, 1, WHITE, 36) && ok; /* bottom reflection */
    }
    return ok;
}

bool psre_m062_inset(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t fill) {
    if (w < 4 || h < 4) {
        return false;
    }
    bool ok = psre_m032_fill_rect(x, y, w, h, fill);
    ok = psre_m062_blend(x, y, w, 2, BLACK, 64) && ok; /* shadow cast by the top and left edge */
    ok = psre_m062_blend(x, y + 2, 2, h - 2, BLACK, 44) && ok;
    ok = psre_m062_blend(x, y + h - 1, w, 1, WHITE, 140) && ok; /* light on the bottom/right edge */
    ok = psre_m062_blend(x + w - 1, y, 1, h - 1, WHITE, 110) && ok;
    return ok;
}

bool psre_m062_tile(int32_t x, int32_t y, int32_t size, psre_m032_color_t base) {
    if (size < 12) {
        return false;
    }
    int32_t r = size / 5;
    bool ok = psre_m062_round_shadow(x, y, size, size, r, size >= 30 ? 5 : 3, size >= 30 ? 4 : 2,
                                     size >= 30 ? 20 : 26);
    psre_m032_color_t rim = psre_m062_darken(base, 150);
    ok = psre_m062_round_gradient(x, y, size, size, r, PSRE_M062_CORNER_ALL, rim, rim) && ok;
    ok = psre_m062_round_gradient(x + 1, y + 1, size - 2, size - 2, r - 1, PSRE_M062_CORNER_ALL,
                                  psre_m062_lighten(base, 80), psre_m062_darken(base, 42)) &&
         ok;
    ok = psre_m062_round_blend(x + 3, y + 3, size - 6, (size - 6) * 46 / 100, r - 2, PSRE_M062_CORNER_TOP,
                               WHITE, 58) &&
         ok;                                                                     /* glass gloss */
    ok = psre_m062_blend(x + r, y + size - 3, size - 2 * r, 1, WHITE, 52) && ok; /* lower rim light */
    return ok;
}

bool psre_m062_orb(int32_t cx, int32_t cy, int32_t radius, psre_m032_color_t base) {
    if (radius < 3) {
        return false;
    }
    bool ok = psre_m032_fill_circle(cx, cy, radius, psre_m062_darken(base, 120));
    ok = psre_m032_fill_circle(cx, cy, radius - 1, psre_m062_darken(base, 25)) && ok;
    ok = psre_m032_fill_circle(cx - radius / 5, cy - radius / 5, radius - 2 > 1 ? radius - 2 : 1, base) && ok;
    ok = psre_m032_fill_circle(cx - radius / 3, cy - radius / 3, radius / 3 + 1,
                               psre_m062_lighten(base, 150)) &&
         ok; /* specular highlight */
    return ok;
}

/* ---- text controls -------------------------------------------------------- */
bool psre_m062_text(const char *s, int32_t x, int32_t y, uint32_t w, psre_m032_color_t fg) {
    psre_m033_text_style_t st = {.x = x,
                                 .y = y,
                                 .width = w,
                                 .height = 12,
                                 .spacing = 1,
                                 .font = PSRE_M033_FONT_8X8,
                                 .foreground = fg,
                                 .background = {0, 0, 0},
                                 .opaque_background = false};
    return psre_m033_draw_string(s, &st);
}

bool psre_m062_text_shadow(const char *s, int32_t x, int32_t y, uint32_t w, psre_m032_color_t fg,
                           psre_m032_color_t shadow) {
    bool ok = psre_m062_text(s, x + 1, y + 1, w, shadow);
    return psre_m062_text(s, x, y, w, fg) && ok;
}

bool psre_m062_button_text(int32_t x, int32_t y, int32_t w, int32_t h, const char *label,
                           psre_m032_color_t base, psre_m062_button_state_t state, bool focused) {
    bool ok = psre_m062_button(x, y, w, h, base, state);
    if (focused && state != PSRE_M062_BTN_DISABLED) {
        ok = psre_m062_blend(x + 2, y + 2, w - 4, 1, rgb(255, 255, 255), 120) && ok;
    }
    if (label && *label) {
        uint32_t tw = psre_m033_measure(label, PSRE_M033_FONT_8X8, 1).width;
        int32_t rows = psre_m033_ui_large() ? 13 : 8;
        int32_t tx = x + (w - (int32_t)tw) / 2, ty = y + (h - rows) / 2;
        if (tx < x + 3) {
            tx = x + 3;
        }
        if (state == PSRE_M062_BTN_PRESSED) {
            ++tx;
            ++ty;
        }
        uint32_t clip = (uint32_t)(w - 6 > 0 ? w - 6 : 1);
        psre_m032_color_t ink = state == PSRE_M062_BTN_DISABLED ? rgb(205, 210, 218) : rgb(255, 255, 255);
        ok = psre_m062_text_shadow(label, tx, ty, clip, ink, psre_m062_darken(base, 170)) && ok;
    }
    return ok;
}

bool psre_m062_textfield(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t fill, bool focused) {
    bool ok = psre_m062_inset(x, y, w, h, fill);
    ok = psre_m032_draw_rect(x, y, w, h, focused ? rgb(45, 140, 215) : rgb(125, 135, 150)) && ok;
    if (focused) {
        ok = psre_m062_blend(x + 1, y + 1, w - 2, h - 2, rgb(60, 150, 230), 26) && ok;
    }
    return ok;
}

bool psre_m062_checkbox(int32_t x, int32_t y, bool checked, bool focused, bool enabled) {
    bool ok = psre_m062_inset(x, y, 14, 14, enabled ? rgb(252, 253, 255) : rgb(214, 218, 224));
    ok = psre_m032_draw_rect(x, y, 14, 14, focused ? rgb(45, 140, 215) : rgb(110, 122, 138)) && ok;
    if (checked) {
        psre_m032_color_t g = rgb(30, 160, 92);
        for (int32_t i = 0; i < 2; ++i) {
            ok = psre_m032_draw_line(x + 3, y + 7 + i, x + 6, y + 10 + i, g) && ok;
            ok = psre_m032_draw_line(x + 6, y + 10 + i, x + 11, y + 3 + i, g) && ok;
        }
    }
    return ok;
}

bool psre_m062_progress(int32_t x, int32_t y, int32_t w, int32_t h, int32_t value, int32_t min, int32_t max,
                        psre_m032_color_t accent) {
    bool ok = psre_m062_inset(x, y, w, h, rgb(214, 220, 228));
    int32_t span = max - min, inner = w - 4;
    int32_t amount = span > 0 ? (int32_t)((int64_t)inner * (value - min) / span) : 0;
    if (amount > inner) {
        amount = inner;
    }
    if (amount > 0) {
        ok = psre_m062_round_gradient(x + 2, y + 2, amount, h - 4, 2, PSRE_M062_CORNER_ALL,
                                      psre_m062_lighten(accent, 70), psre_m062_darken(accent, 25)) &&
             ok;
        ok = psre_m062_round_blend(x + 2, y + 2, amount, (h - 4) / 2, 2, PSRE_M062_CORNER_TOP,
                                   rgb(255, 255, 255), 60) &&
             ok;
    }
    return ok;
}

/* ---- wallpaper ------------------------------------------------------------ */
typedef struct {
    int32_t cx, cy;
    int64_t r2, rec;
    uint8_t r, g, b, strength;
} blob_t;

static const uint8_t bayer4[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};

static void generate_wallpaper(uint32_t W, uint32_t H) {
    blob_t blobs[4];

    struct {
        uint32_t cx, cy, rad;
        uint8_t r, g, b, s;
    } def[4] = {{20, 30, 58, 0, 170, 205, 150},  /* teal glow, upper left   */
                {82, 74, 62, 150, 50, 215, 170}, /* violet glow, lower right */
                {68, 12, 38, 45, 105, 255, 140}, /* blue glow, top right     */
                {40, 98, 42, 255, 85, 150, 70}}; /* warm pink accent, bottom */

    for (int i = 0; i < 4; ++i) {
        blobs[i].cx = (int32_t)(W * def[i].cx / 100u);
        blobs[i].cy = (int32_t)(H * def[i].cy / 100u);
        int64_t rad = (int64_t)(W * def[i].rad / 100u);
        blobs[i].r2 = rad * rad;
        if (blobs[i].r2 < 1) {
            blobs[i].r2 = 1;
        }
        blobs[i].rec = (int64_t)((1ull << 32) / (uint64_t)blobs[i].r2);
        blobs[i].r = def[i].r;
        blobs[i].g = def[i].g;
        blobs[i].b = def[i].b;
        blobs[i].strength = def[i].s;
    }
    const int32_t hw = (int32_t)W / 2 + 1, hh = (int32_t)H / 2 + 1;
    for (uint32_t y = 0; y < H; ++y) {
        for (uint32_t x = 0; x < W; ++x) {
            uint32_t u =
                (uint32_t)(((uint64_t)x * 256u / W + (uint64_t)y * 256u / H) / 2u); /* diagonal 0..255 */
            int32_t r = (int32_t)(8u + (u * 26u) / 256u), g = (int32_t)(12u + (u * 6u) / 256u),
                    b = (int32_t)(34u + (u * 40u) / 256u);
            for (int i = 0; i < 4; ++i) {
                int64_t dx = (int64_t)x - blobs[i].cx, dy = (int64_t)y - blobs[i].cy, d2 = dx * dx + dy * dy;
                if (d2 >= blobs[i].r2) {
                    continue;
                }
                int64_t wgt = ((blobs[i].r2 - d2) * 256 * blobs[i].rec) >> 32; /* 0..256 linear */
                wgt = (wgt * wgt) >> 8;                                        /* smooth falloff */
                int64_t a = (wgt * blobs[i].strength) >> 8;                    /* 0..255 */
                r += (int32_t)((blobs[i].r * a) >> 8);
                g += (int32_t)((blobs[i].g * a) >> 8);
                b += (int32_t)((blobs[i].b * a) >> 8);
            }
            int32_t vx = ((int32_t)x - hw) * 256 / hw, vy = ((int32_t)y - hh) * 256 / hh; /* vignette */
            int32_t vig = (vx * vx + vy * vy) >> 9;                                       /* 0..~256 */
            int32_t k = 256 - vig * 34 / 256;
            r = r * k >> 8;
            g = g * k >> 8;
            b = b * k >> 8;
            int32_t dth =
                ((int32_t)bayer4[(y & 3u) * 4u + (x & 3u)] - 8) / 4; /* ordered dither hides banding */
            r += dth;
            g += dth;
            b += dth;
            if (r < 0) {
                r = 0;
            }
            if (r > 255) {
                r = 255;
            }
            if (g < 0) {
                g = 0;
            }
            if (g > 255) {
                g = 255;
            }
            if (b < 0) {
                b = 0;
            }
            if (b > 255) {
                b = 255;
            }
            (void)psre_m031_put_pixel(x, y, (uint8_t)r, (uint8_t)g, (uint8_t)b);
        }
    }
}

bool psre_m062_draw_background(void) {
    const psre_m031_framebuffer_t *fb = psre_m031_get();
    if (!fb || !fb->available) {
        return false;
    }
    if (psre_m031_layer_ready()) {
        return psre_m031_layer_blit();
    }
    if (psre_m031_layer_begin()) {
        generate_wallpaper((uint32_t)fb->width, (uint32_t)fb->height);
        psre_m031_layer_end();
        return psre_m031_layer_blit();
    }
    /* not enough memory for the cache: cheap vertical gradient every frame */
    return psre_m062_gradient_v(0, 0, (int32_t)fb->width, (int32_t)fb->height, rgb(16, 26, 66),
                                rgb(40, 18, 84));
}

/* ---- pointer --------------------------------------------------------------- */
static const char *const CURSOR[19] = {"X           ", "XX          ", "X#X         ", "X##X        ",
                                       "X###X       ", "X####X      ", "X#####X     ", "X######X    ",
                                       "X#######X   ", "X########X  ", "X#########X ", "X#####XXXXX ",
                                       "X##X##X     ", "X#X X##X    ", "XX  X##X    ", "X    X##X   ",
                                       "     X##X   ", "      X##X  ", "      XXX   "};

bool psre_m062_draw_cursor(int32_t x, int32_t y) {
    bool ok = true;
    for (int32_t row = 0; row < 19; ++row) {
        for (int32_t col = 0; col < 12; ++col) {
            if (CURSOR[row][col] != ' ') {
                ok = psre_m062_blend(x + col + 2, y + row + 2, 1, 1, BLACK, 90) && ok; /* drop shadow */
            }
        }
    }
    for (int32_t row = 0; row < 19; ++row) {
        for (int32_t col = 0; col < 12;) {
            char c = CURSOR[row][col];
            if (c == ' ') {
                ++col;
                continue;
            }
            int32_t start = col;
            while (col < 12 && CURSOR[row][col] == c) {
                ++col;
            }
            ok = psre_m032_fill_rect(x + start, y + row, col - start, 1,
                                     c == 'X' ? rgb(12, 14, 20) : rgb(250, 252, 255)) &&
                 ok;
        }
    }
    return ok;
}
