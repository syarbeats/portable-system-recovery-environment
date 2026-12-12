/* Host test for the 3D theme primitives (real M031 + M032 + M062 on a fake framebuffer). */
#include <psre/m031/framebuffer.h>
#include <psre/m032/graphics.h>
#include <psre/m033/font.h>
#include <psre/m062/ui3d.h>
#include <psre/limine.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define W 320
#define H 200
static uint8_t *vram;
static uint8_t *pool;
static uint64_t pmm_next = 4096;
volatile struct limine_framebuffer_request psre_framebuffer_request;

void serial_write(const char *s) {
    (void)s;
}

void serial_write_char(char c) {
    (void)c;
}

uint64_t memory_map_hhdm_offset(void) {
    return (uint64_t)(uintptr_t)pool - 4096u;
}

uint64_t pmm_alloc_contiguous_pages(uint64_t c, uint64_t m) {
    (void)m;
    uint64_t p = pmm_next;
    pmm_next += c * 4096u;
    return p;
}

#define CHECK(c)                                        \
    do {                                                \
        if (!(c)) {                                     \
            printf("FAIL line %d: %s\n", __LINE__, #c); \
            return 1;                                   \
        }                                               \
    } while (0)

static void px(int x, int y, int *r, int *g, int *b) {
    uint32_t v;
    memcpy(&v, vram + (size_t)y * W * 4 + (size_t)x * 4, 4);
    *r = (v >> 16) & 255;
    *g = (v >> 8) & 255;
    *b = v & 255;
}

static int lum(int x, int y) {
    int r, g, b;
    px(x, y, &r, &g, &b);
    return r + g + b;
}

static void flat(uint8_t r, uint8_t g, uint8_t b) {
    psre_m031_fill_rect(0, 0, W, H, r, g, b);
}

int main(void) {
    vram = calloc(1, W * H * 4);
    pool = calloc(1, 3 * (W * H * 4 + 4096));
    static struct limine_framebuffer f;
    static struct limine_framebuffer *fp[1];
    static struct limine_framebuffer_response r;
    f = (struct limine_framebuffer){.address = vram,
                                    .width = W,
                                    .height = H,
                                    .pitch = W * 4,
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
    CHECK(psre_m032_initialize());
    CHECK(psre_m033_initialize());
    int rr, gg, bb;
    /* ---- colour helpers ---- */
    psre_m032_color_t a = {0, 100, 200}, b2 = {200, 100, 0};
    psre_m032_color_t m = psre_m062_mix(a, b2, 0);
    CHECK(m.red == 0 && m.blue == 200);
    m = psre_m062_mix(a, b2, 255);
    CHECK(m.red == 200 && m.blue == 0);
    m = psre_m062_mix(a, b2, 128);
    CHECK(m.red >= 99 && m.red <= 101 && m.green == 100);
    CHECK(psre_m062_lighten(a, 255).red == 255 && psre_m062_darken(a, 255).blue == 0);
    CHECK(psre_m062_lighten(a, 60).blue > a.blue && psre_m062_darken(a, 60).blue < a.blue);
    /* ---- vertical gradient ---- */
    flat(0, 0, 0);
    psre_m032_color_t top = {250, 0, 0}, bot = {0, 0, 250};
    CHECK(psre_m062_gradient_v(10, 20, 40, 50, top, bot));
    px(10, 20, &rr, &gg, &bb);
    CHECK(rr == 250 && bb == 0);
    px(10, 69, &rr, &gg, &bb);
    CHECK(rr == 0 && bb == 250);
    CHECK(lum(30, 40) > 0);
    int prev_r = 999;
    for (int y = 20; y < 70; ++y) {
        px(10, y, &rr, &gg, &bb);
        CHECK(rr <= prev_r);
        prev_r = rr;
    }
    px(9, 30, &rr, &gg, &bb);
    CHECK(rr == 0 && bb == 0);
    px(50, 30, &rr, &gg, &bb);
    CHECK(rr == 0 && bb == 0); /* nothing outside */
    /* ---- rounded gradient: corners cut with anti-aliasing, interior solid ---- */
    flat(0, 0, 0);
    psre_m032_color_t white = {255, 255, 255};
    CHECK(psre_m062_round_gradient(20, 20, 60, 40, 10, PSRE_M062_CORNER_ALL, white, white));
    CHECK(lum(20, 20) == 0);                         /* extreme corner pixel is not painted */
    CHECK(lum(50, 40) == 765 && lum(20, 40) == 765); /* interior and straight edge are solid */
    int found_aa = 0;
    for (int y = 20; y < 30; ++y) {
        for (int x = 20; x < 30; ++x) {
            int l = lum(x, y);
            if (l > 30 && l < 735) {
                ++found_aa;
            }
        }
    }
    CHECK(found_aa >= 6);
    flat(0, 0, 0);
    CHECK(psre_m062_round_gradient(20, 20, 60, 40, 10, PSRE_M062_CORNER_TOP, white, white));
    CHECK(lum(20, 20) == 0 && lum(79, 20) == 0);     /* top corners rounded */
    CHECK(lum(20, 59) == 765 && lum(79, 59) == 765); /* bottom corners square */
    /* ---- blend with clipping ---- */
    flat(100, 100, 100);
    psre_m032_color_t red = {255, 0, 0};
    CHECK(psre_m062_blend(-10, -10, 20, 20, red, 255));
    px(0, 0, &rr, &gg, &bb);
    CHECK(rr == 255 && gg == 0);
    px(10, 10, &rr, &gg, &bb);
    CHECK(rr == 100);
    CHECK(psre_m062_blend(W + 5, 0, 10, 10, red, 255) && psre_m062_blend(0, 0, 0, 5, red, 255) &&
          psre_m062_blend(0, 0, 5, 5, red, 0)); /* nothing to do: success */
    px(0, 0, &rr, &gg, &bb);
    CHECK(rr == 255); /* ... and nothing was drawn */
    /* ---- shadow: darkens only outside/at the offset edge, fades with distance ---- */
    flat(200, 200, 200);
    CHECK(psre_m062_shadow(100, 60, 80, 50, 8, 4, 6, 120));
    int right_near = lum(100 + 80 + 1, 80), right_far = lum(100 + 80 + 4 + 8 + 6, 80),
        below_near = lum(120, 60 + 50 + 2), below_far = lum(120, 60 + 50 + 6 + 8 + 6);
    CHECK(right_near < 600 && right_far <= 600 && right_near < right_far); /* darker close to the window */
    CHECK(below_near < below_far && below_far == 600);                     /* far away: untouched */
    CHECK(lum(50, 30) == 600);                                             /* unrelated area untouched */
    /* ---- button: raised vs pressed, nothing outside the box ---- */
    psre_m032_color_t base = {40, 110, 190};
    flat(30, 30, 30);
    CHECK(psre_m062_button(50, 50, 100, 28, base, PSRE_M062_BTN_NORMAL));
    int up_top = lum(100, 53), up_bot = lum(100, 74);
    CHECK(up_top > up_bot); /* lit from above */
    CHECK(lum(49, 60) == 90 && lum(151, 60) == 90 && lum(100, 48) == 90 && lum(100, 79) == 90);
    flat(30, 30, 30);
    CHECK(psre_m062_button(50, 50, 100, 28, base, PSRE_M062_BTN_PRESSED));
    CHECK(lum(100, 53) < up_top); /* pressed: darker top */
    flat(30, 30, 30);
    CHECK(psre_m062_button(50, 50, 100, 28, base, PSRE_M062_BTN_DISABLED));
    px(100, 64, &rr, &gg, &bb);
    CHECK(abs(rr - gg) < 20 && abs(gg - bb) < 25); /* greyed out */
    /* ---- inset ---- */
    flat(30, 30, 30);
    psre_m032_color_t paper = {240, 240, 240};
    CHECK(psre_m062_inset(40, 40, 80, 30, paper));
    CHECK(lum(80, 41) < lum(80, 55) && lum(80, 69) >= lum(80, 55)); /* dark top edge, light bottom edge */
    /* ---- icon tile: shadow below, gloss on top half ---- */
    flat(60, 60, 80);
    CHECK(psre_m062_tile(100, 60, 44, base));
    CHECK(lum(122, 60 + 44 + 2) < lum(122, 60 + 44 + 14)); /* shadow under the tile */
    CHECK(lum(100, 60 + 44 + 3) == lum(100, 60 + 44 + 14) ||
          lum(100, 60 + 44 + 3) >
              lum(122, 60 + 44 + 3));   /* ... rounded: corner area is lighter than the middle */
    CHECK(lum(122, 66) > lum(122, 95)); /* lighter top than bottom */
    CHECK(lum(100, 60) <= 60 + 60 + 80 &&
          lum(100, 60) > 150); /* rounded corner shows the (shadowed) background */
    /* ---- text controls ---- */
    flat(30, 30, 30);
    CHECK(psre_m062_button_text(40, 40, 100, 28, "OK", base, PSRE_M062_BTN_NORMAL, false));
    int white_px = 0;
    for (int y = 44; y < 64; ++y) {
        for (int x = 60; x < 120; ++x) {
            if (lum(x, y) >= 720) {
                ++white_px;
            }
        }
    }
    CHECK(white_px > 6); /* label drawn */
    flat(30, 30, 30);
    CHECK(psre_m062_button_text(40, 40, 100, 28, "", base, PSRE_M062_BTN_NORMAL, false));
    white_px = 0;
    for (int y = 44; y < 64; ++y) {
        for (int x = 60; x < 120; ++x) {
            if (lum(x, y) >= 720) {
                ++white_px;
            }
        }
    }
    CHECK(white_px == 0); /* no label */
    flat(30, 30, 30);
    CHECK(psre_m062_textfield(40, 40, 80, 22, paper, false));
    int unfocused = lum(40, 50);
    flat(30, 30, 30);
    CHECK(psre_m062_textfield(40, 40, 80, 22, paper, true));
    {
        int r1, g1, b1;
        px(40, 50, &r1, &g1, &b1);
        CHECK(b1 > r1 + 60);
        CHECK(lum(40, 50) != unfocused);
    } /* blue focus border */
    flat(30, 30, 30);
    CHECK(psre_m062_checkbox(40, 40, false, false, true));
    int green_off = 0;
    for (int y = 41; y < 53; ++y) {
        for (int x = 41; x < 53; ++x) {
            int r2, g2, b2;
            px(x, y, &r2, &g2, &b2);
            if (g2 > r2 + 60) {
                ++green_off;
            }
        }
    }
    CHECK(green_off == 0);
    flat(30, 30, 30);
    CHECK(psre_m062_checkbox(40, 40, true, false, true));
    int green_on = 0;
    for (int y = 41; y < 53; ++y) {
        for (int x = 41; x < 53; ++x) {
            int r2, g2, b2;
            px(x, y, &r2, &g2, &b2);
            if (g2 > r2 + 60) {
                ++green_on;
            }
        }
    }
    CHECK(green_on >= 6);
    flat(30, 30, 30);
    CHECK(psre_m062_progress(40, 40, 100, 14, 50, 0, 100, base));
    {
        int filled = 0, empty = 0;
        for (int x = 44; x < 136; ++x) {
            int r3, g3, b3;
            px(x, 47, &r3, &g3, &b3);
            if (b3 > r3 + 60 && b3 > 150) {
                ++filled;
            } else {
                ++empty;
            }
        }
        CHECK(filled > 35 && filled < 57);
        CHECK(empty > 35);
    } /* about half full */
    flat(30, 30, 30);
    CHECK(psre_m062_progress(40, 40, 100, 14, 0, 0, 100, base));
    {
        int filled = 0;
        for (int x = 44; x < 136; ++x) {
            int r3, g3, b3;
            px(x, 47, &r3, &g3, &b3);
            if (b3 > r3 + 60 && b3 > 150) {
                ++filled;
            }
        }
        CHECK(filled == 0);
    }
    /* rounded soft shadow is darkest next to the shape and fades out */
    flat(200, 200, 200);
    CHECK(psre_m062_round_shadow(100, 60, 44, 44, 8, 5, 4, 20));
    CHECK(lum(122, 60 + 44 + 2) < lum(122, 60 + 44 + 6) && lum(122, 60 + 44 + 14) == 600);
    /* ---- orb ---- */
    flat(30, 30, 30);
    CHECK(psre_m062_orb(100, 100, 8, base));
    CHECK(lum(97, 97) > lum(104, 104)); /* highlight top-left */
    /* ---- wallpaper: cached layer, deterministic, modern gradient with glows ---- */
    flat(0, 0, 0);
    CHECK(!psre_m031_layer_ready());
    CHECK(psre_m062_draw_background());
    CHECK(psre_m031_layer_ready());
    int tl = lum(2, 2), glow = lum(W / 5, H * 3 / 10), br = lum(W - 3, H - 3), mid = lum(W / 2, H / 2);
    CHECK(glow > tl + 60); /* teal glow stands out from the dark corner */
    CHECK(br > 0 && mid > 0);
    int distinct = 0;
    int seen[16];
    for (int i = 0; i < 16; ++i) {
        seen[i] = -1;
    }
    for (int i = 0; i < 16; ++i) {
        int l = lum((i * 19) % W, (i * 37) % H);
        int dup = 0;
        for (int j = 0; j < distinct; ++j) {
            if (seen[j] == l) {
                dup = 1;
            }
        }
        if (!dup && distinct < 16) {
            seen[distinct++] = l;
        }
    }
    CHECK(distinct >= 8); /* not a flat colour */
    uint8_t *snap = malloc((size_t)W * H * 4);
    memcpy(snap, vram, (size_t)W * H * 4);
    flat(0, 0, 0);
    CHECK(psre_m062_draw_background());
    CHECK(memcmp(snap, vram, (size_t)W * H * 4) == 0); /* cache blit == first draw */
    int bright = 0;
    for (int y = 0; y < H; y += 7) {
        for (int x = 0; x < W; x += 7) {
            px(x, y, &rr, &gg, &bb);
            if (rr > 255 || gg > 255 || bb > 255) {
                bright = 1;
            }
        }
    }
    CHECK(!bright);
    /* ---- cursor ---- */
    flat(90, 90, 90);
    CHECK(psre_m062_draw_cursor(100, 100));
    px(100, 100, &rr, &gg, &bb);
    CHECK(rr < 30); /* black outline at the tip */
    px(101, 103, &rr, &gg, &bb);
    CHECK(rr > 240); /* white fill */
    px(110, 100, &rr, &gg, &bb);
    CHECK(rr == 90); /* transparent right of the arrow */
    int shadow_seen = 0;
    for (int y = 100; y < 122; ++y) {
        for (int x = 100; x < 114; ++x) {
            px(x, y, &rr, &gg, &bb);
            if (rr >= 40 && rr < 85) {
                shadow_seen = 1;
            }
        }
    }
    CHECK(shadow_seen);
    puts("M062 3D theme host test: PASS");
    return 0;
}
