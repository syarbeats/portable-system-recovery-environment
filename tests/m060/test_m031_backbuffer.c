/* Host regression: with the back buffer enabled, drawing must NOT touch the visible
   framebuffer until psre_m031_present(); present copies only dirty rows. */
#include <psre/m031/framebuffer.h>
#include <psre/limine.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define W 64
#define H 32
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

static uint32_t px(uint64_t x, uint64_t y) {
    uint32_t v;
    memcpy(&v, vram + y * (W * 4) + x * 4, 4);
    return v;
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
    /* direct mode still works */
    CHECK(psre_m031_fill_rect(0, 0, W, H, 10, 20, 30));
    CHECK(px(5, 5) == ((10u << 16) | (20u << 8) | 30u));
    CHECK(psre_m031_enable_backbuffer());
    CHECK(psre_m031_backbuffer_enabled());
    /* draw: visible fb unchanged */
    CHECK(psre_m031_fill_rect(0, 0, W, H, 255, 0, 0));
    CHECK(px(5, 5) == ((10u << 16) | (20u << 8) | 30u));
    CHECK(psre_m031_put_pixel(7, 3, 0, 255, 0));
    CHECK(px(7, 3) == ((10u << 16) | (20u << 8) | 30u));
    /* present: now visible, and only if dirty */
    CHECK(psre_m031_present());
    CHECK(px(5, 5) == (255u << 16));
    CHECK(px(7, 3) == (255u << 8));
    CHECK(!psre_m031_present());
    /* partial update touches only its rows */
    memset(vram, 0xAB, W * H * 4); /* poison visible fb */
    CHECK(psre_m031_put_pixel(1, 10, 0, 0, 255));
    CHECK(psre_m031_present());
    CHECK(px(1, 10) == 255u);
    CHECK(px(0, 9) == 0xABABABABu);
    CHECK(px(0, 11) == 0xABABABABu);
    /* ---- alpha blending (draws into the back buffer) ---- */
    CHECK(psre_m031_fill_rect(0, 0, W, H, 100, 100, 100));
    CHECK(psre_m031_blend_rect(2, 2, 4, 4, 255, 0, 0, 128));
    CHECK(psre_m031_present());
    uint32_t er = (100u * 127u + 255u * 128u + 127u) / 255u, eg = (100u * 127u + 127u) / 255u;
    CHECK(px(3, 3) == ((er << 16) | (eg << 8) | eg));
    CHECK(px(1, 1) == ((100u << 16) | (100u << 8) | 100u) &&
          px(6, 6) == ((100u << 16) | (100u << 8) | 100u));     /* outside untouched */
    CHECK(!psre_m031_blend_rect(0, 0, 2, 2, 255, 255, 255, 0)); /* alpha 0: nothing */
    CHECK(psre_m031_blend_rect(10, 10, 2, 2, 1, 2, 3, 255));
    CHECK(psre_m031_present());
    CHECK(px(10, 10) == ((1u << 16) | (2u << 8) | 3u));
    CHECK(psre_m031_blend_rect(W - 3, H - 3, 50, 50, 0, 0, 0, 200)); /* clipped, no overflow */
    CHECK(!psre_m031_blend_rect(W, 0, 5, 5, 0, 0, 0, 200));
    /* ---- wallpaper layer ---- */
    CHECK(!psre_m031_layer_ready());
    CHECK(psre_m031_layer_begin());
    CHECK(psre_m031_fill_rect(0, 0, W, H, 10, 60, 200)); /* recorded, not drawn */
    psre_m031_layer_end();
    CHECK(psre_m031_layer_ready());
    CHECK(psre_m031_present() == false ||
          px(10, 10) == ((1u << 16) | (2u << 8) | 3u)); /* back buffer untouched */
    CHECK(px(10, 10) == ((1u << 16) | (2u << 8) | 3u));
    CHECK(psre_m031_layer_blit());
    CHECK(psre_m031_present());
    CHECK(px(0, 0) == ((10u << 16) | (60u << 8) | 200u) &&
          px(W - 1, H - 1) == ((10u << 16) | (60u << 8) | 200u) &&
          px(10, 10) == ((10u << 16) | (60u << 8) | 200u));
    psre_m031_layer_invalidate();
    CHECK(!psre_m031_layer_ready() && !psre_m031_layer_blit());
    puts("M031 double-buffer host test: PASS");
    return 0;
}
