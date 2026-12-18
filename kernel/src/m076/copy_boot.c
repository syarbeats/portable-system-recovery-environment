/* M076 - Kernel glue: runs a paste in the background (M050 task) and repaints the desktop for progress. */
#include <psre/m076/copy.h>
#include <psre/m034/window.h>
#include <psre/m050/event_loop.h>
#include <psre/m003/pit.h>
#include <psre/serial.h>

static bool registered;
static uint64_t last_paint;
static bool was_busy;

static void copy_task(void *context) {
    (void)context;
    bool busy = psre_copy_busy();
    if (busy) {
        (void)psre_copy_step(3u); /* about 30 ms of copying per 10 ms tick, so input stays responsive */
    }
    uint64_t now = psre_pit_ticks();
    if ((busy && now - last_paint >= 25u) || (was_busy && !psre_copy_busy())) {
        last_paint = now;
        (void)psre_m034_render(); /* progress, and the refreshed folder at the end */
    }
    was_busy = psre_copy_busy();
}

void psre_copy_schedule(void) {
    if (registered) {
        return;
    }
    psre_m050_task_id_t id;
    registered = psre_m050_register(copy_task, 0, 1u, &id);
    if (!registered) {
        serial_write("[M076] No event-loop slot for paste.\n");
    }
}
