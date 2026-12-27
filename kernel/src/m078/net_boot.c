/*
 * M078 - kernel glue: finds the network card (M077) at boot, attaches it to the stack, and keeps the stack
 * polled from the event loop (M050) once networking is on, so ARP questions are answered and the
 * receive ring does not fill up. While a command waits for the network, the screen is redrawn a few
 * times a second so the terminal shows its output.
 */
#include <psre/m078/net.h>
#include <psre/m003/pit.h>
#include <psre/m031/framebuffer.h>
#include <psre/m034/window.h>
#include <psre/m050/event_loop.h>
#include <psre/m077/nic.h>
#include <psre/serial.h>

static bool scheduled;
static uint64_t last_redraw;

static void wait_hook(void) {
    uint64_t t = psre_pit_ticks();
    if (t - last_redraw >= 25u) { /* 4 times a second */
        last_redraw = t;
        (void)psre_m034_render();
        (void)psre_m031_present();
    }
    __asm__ volatile("sti; hlt" ::: "memory"); /* until the next timer tick or network/USB interrupt */
}

static void poll_task(void *ctx) {
    (void)ctx;
    psre_net_poll();
}

void psre_net_schedule(void) {
    if (scheduled) {
        return;
    }
    psre_m050_task_id_t id;
    scheduled = psre_m050_register(poll_task, 0, 5, &id); /* every 50 ms */
}

void psre_net_boot_initialize(void) {
    if (!psre_nic_initialize()) {
        return;
    }
    const psre_nic_status_t *n = psre_nic_get_status();
    psre_net_if_t nif;
    nif.send = psre_nic_send;
    nif.receive = psre_nic_receive;
    nif.link_up = psre_nic_link_up;
    for (int i = 0; i < 6; ++i) {
        nif.mac[i] = n->mac[i];
    }
    psre_net_attach(&nif);
    psre_net_set_wait_hook(wait_hook);
    serial_write("[M078] Network stack ready; off until 'net up'.\n");
}
