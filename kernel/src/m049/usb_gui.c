#include <psre/m049/usb_gui.h>
#include <psre/m015/xhci_init.h>
#include <psre/m016/usb_ports.h>
#include <psre/m017/usb_enum.h>
#include <psre/m003/pit.h>
#include <psre/m018/usb_enumerate.h>
#include <psre/m019/usb_config.h>
#include <psre/m020/usb_device.h>
#include <psre/m021/hid.h>
#include <psre/m022/interrupt.h>
#include <psre/m025/input.h>
#include <psre/m030/input.h>
#include <psre/m031/framebuffer.h>
#include <psre/m034/window.h>
#include <psre/m035/shell.h>
#include <psre/serial.h>
#include <psre/m054/boot_ui.h>
#include <psre/m068/ps2.h>
#include <psre/m044/msc.h>
#include <psre/m045/bulk.h>
#include <psre/m046/bot.h>
#include <psre/m047/block.h>
#include <psre/m006/fs.h>

#ifndef PSRE_M049_ENABLE_AUTOSTART
#define PSRE_M049_ENABLE_AUTOSTART 1
#endif
#define M049_MAX_PORTS          64u
#define M049_POLL_TIMEOUT_TICKS 1u
static psre_m049_status_t st;
static uint8_t port_state[M049_MAX_PORTS + 1u]; /* 1: this connection was already examined */
static uint8_t port_slot[M049_MAX_PORTS + 1u];  /* xHCI slot whose keyboard/mouse we are using, 0 = none */

static uint8_t port_limit(void) {
    const psre_m015_status_t *hc = psre_m015_get_status();
    if (!hc || !hc->max_ports) {
        return 0;
    }
    return hc->max_ports > M049_MAX_PORTS ? M049_MAX_PORTS : (uint8_t)hc->max_ports;
}

static void step(bool boot, const char *text, const char *state) {
    if (boot) {
        psre_m054_boot_ui_step(text, state); /* the boot log must not be drawn over a running desktop */
    }
}

static psre_m049_port_info_t port_info[M049_MAX_PORTS + 1u];
#define M049_MAX_TRIES 4u

static void delay_ticks(uint32_t ticks) {
    uint64_t start = psre_pit_ticks();
    while (psre_pit_ticks() - start < ticks) {
        __asm__ volatile("pause");
    }
}

uint8_t psre_m049_port_count(void) {
    return port_limit();
}

const psre_m049_port_info_t *psre_m049_get_port_info(uint8_t port) {
    return (port >= 1u && port <= M049_MAX_PORTS) ? &port_info[port] : 0;
}

/* One enumeration attempt of the device on a root port. */
static psre_m049_port_result_t enumerate_once(uint8_t port, bool boot, bool *contributed) {
    *contributed = false;
    ++st.ports_examined;
    if (!psre_m016_reset_port(port)) {
        return PSRE_M049_PORT_FAIL_RESET;
    }
    delay_ticks(2); /* USB reset recovery time (>= 10 ms) */
    step(boot, "USB device detected; resetting port", "OK");
    st.stage = PSRE_M049_STAGE_SLOT;
    if (!psre_m017_enable_slot(port)) {
        ++st.enumeration_failures;
        step(boot, "Enable Slot command", "WARN");
        return PSRE_M049_PORT_FAIL_SLOT;
    }
    step(boot, "Enable Slot command", "OK");
    st.stage = PSRE_M049_STAGE_ADDRESS;
    if (!psre_m018_enumerate(port)) {
        ++st.enumeration_failures;
        step(boot, "USB Address Device / descriptor", "WARN");
        return PSRE_M049_PORT_FAIL_ADDRESS;
    }
    step(boot, "USB Address Device / descriptor", "OK");
    uint8_t slot = psre_m018_get_status()->slot_id;
    st.selected_port = port;
    st.device_enumerated = true;
    st.stage = PSRE_M049_STAGE_CONFIG;
    step(boot, "Reading USB configuration descriptors", "INFO");
    if (!psre_m019_read_configuration() || !psre_m020_activate_configuration()) {
        ++st.enumeration_failures;
        step(boot, "USB configuration", "WARN");
        st.device_enumerated = false;
        return PSRE_M049_PORT_FAIL_CONFIG;
    }
    st.configuration_ready = true;
    step(boot, "USB configuration activated", "OK");
    /* A USB stick (Mass Storage, SCSI, Bulk-Only): set it up for M047 while M018/M019 describe it. One
       stick at a time; a second one is left alone. */
    psre_m044_interface_t msc;
    if (psre_m044_find_interface(&msc) && msc.bulk_in && msc.bulk_out) {
        if (st.storage_ready) {
            return PSRE_M049_PORT_NOT_HID;
        }
        step(boot, "USB drive: setting up mass storage", "INFO");
        if (psre_m044_initialize() && psre_m044_activate_transport() && psre_m046_initialize() &&
            psre_m047_initialize(0)) {
            st.storage_ready = true;
            st.storage_port = port;
            st.storage_slot = slot;
            ++st.storage_added;
            psre_fs_devices_changed();
            port_slot[port] = 0;
            step(boot, "USB drive ready", "OK");
            serial_write("[M049] USB drive ready (mass storage).\n");
            return PSRE_M049_PORT_STORAGE;
        }
        psre_m045_forget_slot(slot);
        step(boot, "USB drive did not answer", "WARN");
        return PSRE_M049_PORT_NOT_HID;
    }
    st.stage = PSRE_M049_STAGE_HID;
    step(boot, "Probing USB HID interface", "INFO");
    if (!psre_m021_probe_hid()) {
        ++st.enumeration_failures;
        step(boot, "USB device is not HID", "WARN");
        st.device_enumerated = false;
        st.configuration_ready = false;
        const psre_m019_status_t *cfg = psre_m019_get_status();
        bool has_hid = false;
        for (uint8_t i = 0; cfg && i < cfg->interface_count; ++i) {
            if (cfg->interfaces[i].class_code == 3u) {
                has_hid = true;
            }
        }
        return has_hid ? PSRE_M049_PORT_FAIL_HID
                       : PSRE_M049_PORT_NOT_HID; /* HID but unreadable: worth retrying */
    }
    /* Register this device's keyboard/mouse endpoint(s) now, while M018/M021 still describe it. */
    st.hid_ready = true;
    const psre_m025_status_t *before = psre_m025_get_status();
    bool had_k = before && before->keyboard_active, had_m = before && before->mouse_active;
    (void)psre_m025_add_device();
    const psre_m025_status_t *after = psre_m025_get_status();
    bool nk = after && after->keyboard_active && !had_k, nm = after && after->mouse_active && !had_m;
    if (nk || nm) {
        *contributed = true;
        port_slot[port] = slot;
        port_info[port].keyboard = nk;
        port_info[port].mouse = nm;
        return PSRE_M049_PORT_INPUT;
    }
    return PSRE_M049_PORT_NOT_HID; /* a HID device we have no use for (e.g. a second keyboard) */
}

/* Examine a connected port: up to two quick attempts with a pause in between (low-speed devices often fail
   the first transaction after reset); transient failures are retried by later rescans, up to M049_MAX_TRIES.
 */
static bool examine_port(uint8_t port, bool boot) {
    psre_m049_port_info_t *info = &port_info[port];
    bool contributed = false;
    for (uint8_t attempt = 0; attempt < 2u; ++attempt) {
        ++info->tries;
        bool c = false;
        psre_m049_port_result_t r = enumerate_once(port, boot && attempt == 0u, &c);
        info->result = (uint8_t)r;
        info->fail_stage = 0;
        info->completion_code = 0;
        if (r >= PSRE_M049_PORT_FAIL_RESET) {
            if (r == PSRE_M049_PORT_FAIL_SLOT) {
                const psre_m017_status_t *e = psre_m017_get_status();
                if (e) {
                    info->completion_code = e->completion_code;
                }
            } else {
                const psre_m018_status_t *d = psre_m018_get_status();
                if (d) {
                    info->fail_stage = (uint8_t)d->failure_stage;
                    info->completion_code = d->completion_code;
                }
            }
        }
        if (r != PSRE_M049_PORT_FAIL_RESET && r != PSRE_M049_PORT_FAIL_SLOT) {
            const psre_m018_status_t *d = psre_m018_get_status();
            if (d) {
                info->speed_id = d->speed_id;
                info->slot = d->slot_id;
                if (d->descriptor_read) {
                    info->vendor_id = d->vendor_id;
                    info->product_id = d->product_id;
                }
            }
        }
        if (c) {
            contributed = true;
            break;
        }
        if (r == PSRE_M049_PORT_NOT_HID || r == PSRE_M049_PORT_STORAGE) {
            break;
        }
        delay_ticks(10); /* 100 ms before the next attempt */
    }
    bool final = contributed || info->result == PSRE_M049_PORT_NOT_HID ||
                 info->result == PSRE_M049_PORT_STORAGE || info->tries >= M049_MAX_TRIES;
    port_state[port] = final ? 1u : 0u;
    return contributed;
}

static bool port_connected(uint8_t port) {
    uint32_t sc = 0;
    return psre_m016_read_port_status(port, &sc) && (sc & 1u);
}

bool psre_m049_initialize(void) {
    if (st.attempted) {
        return st.initialized;
    }
    st = (psre_m049_status_t){0};
    st.attempted = true;
    st.stage = PSRE_M049_STAGE_XHCI;
    psre_m054_boot_ui_step("USB xHCI controller initialization", "INFO");
    const psre_m031_framebuffer_t *fb = psre_m031_get();
    if (!fb || !fb->available) {
        serial_write("[M049] Framebuffer unavailable; retaining serial recovery.");
        st.stage = PSRE_M049_STAGE_FAILED;
        return false;
    }
#if !PSRE_M049_ENABLE_AUTOSTART
    serial_write("[M049] USB auto-enumeration disabled by safe default. Define PSRE_M049_ENABLE_AUTOSTART=1 "
                 "to opt in.\n");
    st.stage = PSRE_M049_STAGE_FAILED;
    return false;
#else
    if (!psre_m015_initialize()) {
        serial_write("[M049] xHCI initialization failed; serial recovery retained.\n");
        st.stage = PSRE_M049_STAGE_FAILED;
        return false;
    }
    st.controller_ready = true;
    psre_m054_boot_ui_step("USB host controller ready", "OK");
    uint8_t limit = port_limit();
    if (!limit) {
        st.stage = PSRE_M049_STAGE_FAILED;
        return false;
    }
    bool enumerated = false;
    st.stage = PSRE_M049_STAGE_PORT;
    psre_m054_boot_ui_step("Scanning USB root ports", "INFO");
    /* Try each connected port until keyboard and mouse are found. A non-HID device (flash drive)
       on a lower port does not block them; a wireless receiver may provide both. */
    for (uint8_t port = 1; port <= limit; ++port) {
        if (!port_connected(port)) {
            continue;
        }
        if (examine_port(port, true)) {
            enumerated = true;
        }
        const psre_m025_status_t *got = psre_m025_get_status();
        if (got && got->keyboard_active && got->mouse_active && st.storage_ready) {
            break; /* keyboard, mouse and a USB drive: nothing more to look for */
        }
    }
    {
        const psre_m025_status_t *got = psre_m025_get_status();
        bool k = got && got->keyboard_active, m = got && got->mouse_active;
        psre_m054_boot_ui_step(k ? "USB keyboard detected" : "USB keyboard not found", k ? "OK" : "WARN");
        psre_m054_boot_ui_step(m ? "USB mouse detected"
                                 : "USB mouse not found (plug it in: ports are rescanned)",
                               m ? "OK" : "WARN");
    }
    /* Fallback: a PC whose keyboard/mouse (or touchpad) is not USB, or whose USB devices were not found. */
    {
        const psre_m025_status_t *got = psre_m025_get_status();
        bool k = got && got->keyboard_active, m = got && got->mouse_active;
        if (!k || !m) {
            psre_m054_boot_ui_step("Checking PS/2 keyboard and mouse", "INFO");
            bool p = psre_m068_initialize();
            const psre_m068_status_t *ps = psre_m068_get_status();
            if (p) {
                if (ps->keyboard_present) {
                    psre_m054_boot_ui_step("PS/2 keyboard detected", "OK");
                }
                if (ps->mouse_present) {
                    psre_m054_boot_ui_step("PS/2 mouse detected", "OK");
                }
                enumerated = true;
            } else {
                psre_m054_boot_ui_step("No PS/2 keyboard or mouse found", "WARN");
            }
        }
    }
    if (!enumerated) {
        serial_write(
            "[M049] No USB HID device could be enumerated; continuing with graphical headless desktop.\n");
        psre_m054_boot_ui_step("USB HID enumeration unavailable", "WARN");
        st.stage = PSRE_M049_STAGE_FAILED;
        return false;
    }
    st.hid_ready = true;
    psre_m054_boot_ui_step("USB HID interface recognized", "OK");
    st.stage = PSRE_M049_STAGE_INPUT;
    psre_m054_boot_ui_step("Starting keyboard and mouse input stack", "INFO");
    if (!psre_m030_initialize()) {
        serial_write("[M049] No supported HID endpoint; graphical desktop fallback remains available.\n");
        psre_m054_boot_ui_step("HID input endpoint unavailable", "WARN");
        st.stage = PSRE_M049_STAGE_FAILED;
        return false;
    }
    const psre_m025_status_t *in = psre_m025_get_status();
    st.keyboard_ready = in && (in->keyboard_active || in->external_keyboard);
    st.mouse_ready = in && (in->mouse_active || in->external_mouse);
    st.input_ready = true;
    psre_m054_boot_ui_step("Keyboard and mouse input router ready", "OK");
    st.stage = PSRE_M049_STAGE_GUI;
    psre_m054_boot_ui_step("Starting window manager and desktop shell", "INFO");
    if (!psre_m034_initialize() || !psre_m035_initialize()) {
        serial_write("[M049] GUI initialization failed; serial recovery retained.\n");
        st.stage = PSRE_M049_STAGE_FAILED;
        return false;
    }
    st.gui_ready = true;
    st.initialized = true;
    st.stage = PSRE_M049_STAGE_READY;
    psre_m054_boot_ui_step("Interactive desktop initialized", "OK");
    serial_write("[M049] USB HID input and PSRE desktop are ready.\n");
    return true;
#endif
}

/* Hot-plug support ---------------------------------------------------------- */
static void finish_bringup(void) {
    const psre_m025_status_t *in = psre_m025_get_status();
    st.keyboard_ready = in && (in->keyboard_active || in->external_keyboard);
    st.mouse_ready = in && (in->mouse_active || in->external_mouse);
    if (st.initialized) {
        return;
    }
    /* Desktop was started without input (headless): attach the new source to the existing router. */
    const psre_m035_status_t *gui = psre_m035_get_status();
    if (in && in->initialized && gui && gui->initialized && psre_m030_attach_source()) {
        st.input_ready = true;
        st.gui_ready = true;
        st.initialized = true;
        st.stage = PSRE_M049_STAGE_READY;
        serial_write("[M049] USB input attached to the running desktop.\n");
    }
}

bool psre_m049_rescan(void) {
    if (!st.controller_ready) {
        return false;
    }
    ++st.rescans;
    uint8_t limit = port_limit();
    bool added = false;
    for (uint8_t port = 1; port <= limit; ++port) {
        uint32_t sc = 0;
        if (!psre_m016_read_port_status(port, &sc)) {
            continue;
        }
        if (!(sc & 1u) && st.storage_ready && st.storage_port == port) { /* the USB drive was pulled */
            psre_m047_detach();
            psre_fs_usb_removed();
            psre_m045_forget_slot(st.storage_slot);
            (void)psre_m017_disable_slot(st.storage_slot);
            st.storage_ready = false;
            st.storage_port = st.storage_slot = 0;
            ++st.storage_removed;
            serial_write("[M049] USB drive unplugged.\n");
        }
        if (!(sc & 1u)) {          /* nothing connected */
            if (port_slot[port]) { /* ... but there was a device we used */
                psre_m025_remove_slot(port_slot[port]);
                psre_m022_remove_slot(port_slot[port]);
                (void)psre_m017_disable_slot(port_slot[port]);
                ++st.hotplug_removed;
                serial_write("[M049] USB input device unplugged.\n");
            }
            port_state[port] = 0;
            port_slot[port] = 0;
            port_info[port] = (psre_m049_port_info_t){0};
            continue;
        }
        if (port_state[port]) {
            continue; /* this connection was already examined */
        }
        const psre_m025_status_t *in = psre_m025_get_status();
        if (in && in->keyboard_active && in->mouse_active && st.storage_ready) {
            continue; /* nothing more to look for */
        }
        if (examine_port(port, false)) {
            added = true;
            ++st.hotplug_added;
        }
    }
    if (added) {
        finish_bringup();
    } else {
        const psre_m025_status_t *in = psre_m025_get_status();
        st.keyboard_ready = in && (in->keyboard_active || in->external_keyboard);
        st.mouse_ready = in && (in->mouse_active || in->external_mouse);
    }
    return added;
}

bool psre_m049_poll(uint32_t timeout_ticks) {
    if (!st.initialized || !st.gui_ready || !timeout_ticks) {
        return false;
    }
    ++st.event_polls;
    bool activity = psre_m030_poll(timeout_ticks);
    psre_input_event_t event;
    bool dispatched = false;
    while (psre_m030_next_event(&event)) {
        /* M034 (window manager) and M035 (shell) both receive every event through their
           synchronous M030 subscriptions while psre_m030_poll() routes it. This loop only drains
           M030's independent FIFO so it cannot fill up. Handling the event here as well made the
           shell see each click twice: the PSRE Start button toggled its menu open and straight
           back closed, so clicking it appeared to do nothing. */
        ++st.events_dispatched;
        dispatched = true;
    }
    return activity || dispatched;
}

const psre_m049_status_t *psre_m049_get_status(void) {
    return &st;
}
