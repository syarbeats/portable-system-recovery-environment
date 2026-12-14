#include <assert.h>
#include <stdio.h>
#include <psre/m040/controls.h>
#include <psre/m034/window.h>
#include <psre/m032/graphics.h>
#include <psre/m033/font.h>
#include "../common/m062_stub.h"
static psre_m034_window_info_t win;
static psre_m036_app_info_t app;
static psre_m030_status_t input;
static unsigned draws;

const psre_m030_status_t *psre_m030_get_status(void) {
    return &input;
}

const psre_m034_status_t *psre_m034_get_status(void) {
    static psre_m034_status_t s;
    return &s;
}

bool psre_m034_get_window(psre_m034_window_id_t id, psre_m034_window_info_t *out) {
    if (id || !win.visible) {
        return false;
    }
    *out = win;
    return true;
}

bool psre_m036_get_app(psre_m036_app_id_t id, psre_m036_app_info_t *out) {
    if (id || !app.registered) {
        return false;
    }
    *out = app;
    return true;
}

/* Container 0's generation changes when its window closes and the slot is reused by another window. */
static uint32_t container_generation = 1;

bool psre_m038_get_container(psre_m038_container_id_t id, psre_m038_container_info_t *out) {
    if (id) {
        return false;
    }
    *out =
        (psre_m038_container_info_t){.used = true, .app = 0, .window = 0, .generation = container_generation};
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

bool psre_m032_fill_circle(int32_t x, int32_t y, int32_t r, psre_m032_color_t c) {
    (void)x;
    (void)y;
    (void)r;
    (void)c;
    ++draws;
    return true;
}

bool psre_m033_draw_string(const char *s, const psre_m033_text_style_t *st) {
    (void)s;
    (void)st;
    ++draws;
    return true;
}

void serial_write(const char *s) {
    (void)s;
}

void serial_write_char(char c) {
    (void)c;
}

int main(void) {
    win = (psre_m034_window_info_t){.id = 0, .x = 10, .y = 10, .width = 420, .height = 300, .visible = true};
    app = (psre_m036_app_info_t){.registered = true, .lifecycle = PSRE_M036_RUNNING, .window = 0};
    assert(psre_m040_initialize());
    psre_m040_control_id_t combo = psre_m040_create(0, PSRE_M040_COMBO, "Device", 10, 10, 160, 48);
    assert(combo != 255);
    assert(psre_m040_add_item(combo, "USB Keyboard"));
    assert(psre_m040_add_item(combo, "USB Mouse"));
    assert(psre_m040_set_value(combo, 1));
    int32_t v = -1;
    assert(psre_m040_get_value(combo, &v) && v == 1);
    psre_m040_control_id_t list = psre_m040_create(0, PSRE_M040_LIST, "Partitions", 10, 70, 180, 90);
    assert(list != 255);
    assert(psre_m040_add_item(list, "EFI System"));
    assert(psre_m040_add_item(list, "Recovery"));
    assert(psre_m040_set_value(list, 0));
    psre_m040_control_id_t table = psre_m040_create(0, PSRE_M040_TABLE, "Disk", 200, 10, 190, 90);
    assert(table != 255);
    assert(psre_m040_set_table_cell(table, 0, 0, "Disk 0"));
    assert(psre_m040_set_table_cell(table, 0, 1, "GPT"));
    input.mouse_x = win.x + 2 + 210;
    input.mouse_y = win.y + 24 + 10 + 22;
    psre_input_event_t table_click = {.type = PSRE_INPUT_MOUSE_BUTTON_DOWN};
    assert(psre_m040_handle_event(&table_click));
    uint8_t selected = 99;
    assert(psre_m040_get_table_selection(table, &selected) && selected == 0);
    assert(!psre_m040_get_table_selection(table, &selected));
    psre_m040_control_id_t slider = psre_m040_create(0, PSRE_M040_SLIDER, "Brightness", 10, 180, 180, 42);
    assert(slider != 255);
    assert(psre_m040_set_range(slider, 0, 10));
    assert(psre_m040_set_value(slider, 7));
    assert(psre_m040_get_value(slider, &v) && v == 7);
    psre_m040_control_id_t progress =
        psre_m040_create(0, PSRE_M040_PROGRESS, "Recovery progress", 200, 120, 180, 48);
    assert(progress != 255);
    assert(psre_m040_set_value(progress, 45));
    assert(psre_m040_render_container(0) && draws > 0);
    input.mouse_x = win.x + 2 + 10 + 30;
    input.mouse_y = win.y + 24 + 180 + 20;
    psre_input_event_t click = {.type = PSRE_INPUT_MOUSE_BUTTON_DOWN};
    assert(psre_m040_handle_event(&click));
    assert(psre_m040_get_value(slider, &v) && v >= 0 && v <= 10);
    assert(psre_m040_set_modal(true, "Confirm", "Continue recovery?"));
    assert(psre_m040_render());
    psre_input_event_t e = {.type = PSRE_INPUT_KEY_DOWN, .code = 0x28};
    assert(psre_m040_handle_event(&e));
    assert(!psre_m040_get_status()->modal_visible);
    assert(psre_m040_get_status()->control_count == 5);
    /* table headers/columns and geometry changes (used by apps that re-flow on window resize) */
    assert(psre_m040_set_table_header(table, 0, "NAME") && psre_m040_set_table_header(table, 1, "TYPE") &&
           psre_m040_set_table_header(table, 2, "SIZE"));
    assert(!psre_m040_set_table_header(table, 3, "X") &&
           !psre_m040_set_table_header(slider, 0, "X")); /* 3 columns, tables only */
    assert(psre_m040_set_table_columns(table, 50, 30));
    assert(!psre_m040_set_table_columns(table, 5, 30) && !psre_m040_set_table_columns(table, 60, 40) &&
           !psre_m040_set_table_columns(slider, 50, 30));
    assert(psre_m040_render_container(0)); /* headers + custom columns draw */
    /* column 2 starts at 80% of the width: a click there still selects the row under the pointer */
    input.mouse_x = win.x + 2 + 200 + 190 * 85 / 100;
    input.mouse_y = win.y + 24 + 10 + 22;
    assert(psre_m040_handle_event(&table_click) && psre_m040_get_table_selection(table, &selected) &&
           selected == 0);
    int32_t gx, gy, gw, gh;
    assert(psre_m040_set_geometry(table, 20, 20, 300, 120) &&
           psre_m040_get_geometry(table, &gx, &gy, &gw, &gh) && gx == 20 && gy == 20 && gw == 300 &&
           gh == 120);
    assert(!psre_m040_set_geometry(table, 200, 10, 300, 100)); /* x+w beyond the 416px client width */
    assert(!psre_m040_set_geometry(table, 10, 200, 100, 100)); /* y+h beyond the 274px client height */
    assert(!psre_m040_set_geometry(table, -1, 0, 100, 100) && !psre_m040_set_geometry(table, 0, 0, 10, 100));
    assert(psre_m040_get_geometry(table, &gx, &gy, &gw, &gh) && gx == 20 &&
           gw == 300); /* failed calls change nothing */
    assert(psre_m040_render_container(0));
    /* The window that owned container 0 closes and the slot is reused by another window: the old controls
       must not be drawn in the new window or accept its input, and their slots must be reclaimed. */
    uint8_t controls_before = psre_m040_get_status()->control_count;
    assert(controls_before > 0);
    ++container_generation;
    unsigned draws_before = draws;
    assert(psre_m040_render_window(0));
    assert(draws == draws_before); /* nothing of the closed window is painted */
    assert(psre_m040_get_status()->control_count == 0);
    assert(!psre_m040_set_value(progress, 10) && !psre_m040_get_table_selection(table, &selected));
    input.mouse_x = win.x + 2 + 200 + 10;
    input.mouse_y = win.y + 24 + 10 + 22;
    assert(!psre_m040_handle_event(&table_click));
    for (uint8_t i = 0; i < PSRE_M040_MAX_CONTROLS; ++i) { /* every slot is usable again (no leak) */
        assert(psre_m040_create(0, PSRE_M040_PROGRESS, "P", 10, 10, 100, 40) != PSRE_M040_INVALID_CONTROL);
    }
    ++container_generation; /* closing again frees all of them */
    assert(psre_m040_create(0, PSRE_M040_PROGRESS, "P", 10, 10, 100, 40) != PSRE_M040_INVALID_CONTROL);
    assert(psre_m040_get_status()->control_count == 1);
    puts("M040 advanced GUI controls host tests: PASS");
    return 0;
}
