#ifndef PSRE_M062_UI3D_H
#define PSRE_M062_UI3D_H
#include <stdbool.h>
#include <stdint.h>
#include <psre/m032/graphics.h>

/* M062 UI 3D theme: gradients, rounded corners, translucent glass, soft shadows and bevelled
   controls built on M031 (blend, wallpaper layer) and M032 (clipped fills). Every function clips to
   the screen and is cheap enough to run on each desktop redraw. */
#define PSRE_M062_CORNER_TL  1u
#define PSRE_M062_CORNER_TR  2u
#define PSRE_M062_CORNER_BL  4u
#define PSRE_M062_CORNER_BR  8u
#define PSRE_M062_CORNER_TOP (PSRE_M062_CORNER_TL | PSRE_M062_CORNER_TR)
#define PSRE_M062_CORNER_ALL 15u

typedef enum {
    PSRE_M062_BTN_NORMAL = 0,
    PSRE_M062_BTN_HOVER = 1,
    PSRE_M062_BTN_PRESSED = 2,
    PSRE_M062_BTN_DISABLED = 3
} psre_m062_button_state_t;

/* colour helpers (t / amount: 0..255) */
psre_m032_color_t psre_m062_mix(psre_m032_color_t a, psre_m032_color_t b, uint8_t t);
psre_m032_color_t psre_m062_lighten(psre_m032_color_t c, uint8_t amount);
psre_m032_color_t psre_m062_darken(psre_m032_color_t c, uint8_t amount);

/* Clipped fill that treats an empty/off-screen rectangle as success (nothing to draw). */
bool psre_m062_fill(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t c);
bool psre_m062_blend(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t c, uint8_t alpha);
bool psre_m062_gradient_v(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t top,
                          psre_m032_color_t bottom);
/* Rounded rectangle with a vertical gradient and anti-aliased corners. */
bool psre_m062_round_gradient(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint8_t corners,
                              psre_m032_color_t top, psre_m032_color_t bottom);
/* Translucent rounded rectangle (gloss, glass). */
bool psre_m062_round_blend(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint8_t corners,
                           psre_m032_color_t c, uint8_t alpha);
/* Soft drop shadow of a rectangle (only the visible part is painted); dx, dy >= 0. */
bool psre_m062_shadow(int32_t x, int32_t y, int32_t w, int32_t h, int32_t blur, int32_t dx, int32_t dy,
                      uint8_t strength);
bool psre_m062_round_shadow(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, int32_t blur, int32_t dy,
                            uint8_t layer_alpha);
bool psre_m062_bevel(int32_t x, int32_t y, int32_t w, int32_t h, bool raised, uint8_t strength);
bool psre_m062_button(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t base,
                      psre_m062_button_state_t state);
bool psre_m062_inset(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t fill);
/* Glossy rounded icon tile with shadow. */
bool psre_m062_tile(int32_t x, int32_t y, int32_t size, psre_m032_color_t base);
/* Shaded sphere (slider knob, radio). */
bool psre_m062_orb(int32_t cx, int32_t cy, int32_t radius, psre_m032_color_t base);

/* Controls with text (labels use the UI font; pressed buttons shift their label by one pixel). */
bool psre_m062_text(const char *s, int32_t x, int32_t y, uint32_t w, psre_m032_color_t fg);
bool psre_m062_text_shadow(const char *s, int32_t x, int32_t y, uint32_t w, psre_m032_color_t fg,
                           psre_m032_color_t shadow);
bool psre_m062_button_text(int32_t x, int32_t y, int32_t w, int32_t h, const char *label,
                           psre_m032_color_t base, psre_m062_button_state_t state, bool focused);
bool psre_m062_textfield(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t fill, bool focused);
bool psre_m062_checkbox(int32_t x, int32_t y, bool checked, bool focused, bool enabled); /* 14x14 box */
bool psre_m062_progress(int32_t x, int32_t y, int32_t w, int32_t h, int32_t value, int32_t min, int32_t max,
                        psre_m032_color_t accent);

/* Modern wallpaper: aurora gradient with soft glows, dithered; generated once and cached. */
bool psre_m062_draw_background(void);
/* Arrow pointer with outline and drop shadow. */
bool psre_m062_draw_cursor(int32_t x, int32_t y);
#endif
