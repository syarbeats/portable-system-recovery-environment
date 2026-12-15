/* Stand-in for the M074 Malware Scan window in tests that build the shell without the scanner. */
#include <psre/m074/scan_app.h>

static psre_m074_status_t stub_state;

bool psre_m074_preferred_window_size(uint32_t screen_w, uint32_t screen_h, int32_t avail_h, int32_t *w,
                                     int32_t *h) {
    (void)screen_h;
    if (!w || !h) {
        return false;
    }
    *w = (int32_t)screen_w * 3 / 4;
    *h = avail_h * 85 / 100;
    return true;
}

bool psre_m074_initialize(psre_m038_container_id_t container) {
    stub_state.initialized = true;
    stub_state.container = container;
    return true;
}

bool psre_m074_render_window(psre_m034_window_id_t window) {
    (void)window;
    return true;
}

bool psre_m074_handle_event(const psre_input_event_t *event) {
    (void)event;
    return false;
}

void psre_m074_tick(void) {
}

const psre_m074_status_t *psre_m074_get_status(void) {
    return &stub_state;
}
