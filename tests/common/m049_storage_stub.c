/* USB-stick hooks of M049 (M044/M045/M046/M047, M006) for tests that build M049 without a USB stick. */
#include <psre/m044/msc.h>
#include <stdbool.h>
#include <stdint.h>

bool psre_m044_find_interface(psre_m044_interface_t *out) {
    (void)out;
    return false; /* no mass-storage interface: nothing is set up */
}

bool psre_m044_initialize(void) {
    return false;
}

bool psre_m044_activate_transport(void) {
    return false;
}

bool psre_m046_initialize(void) {
    return false;
}

bool psre_m047_initialize(uint8_t lun) {
    (void)lun;
    return false;
}

void psre_m047_detach(void) {
}

void psre_fs_usb_removed(void) {
}

void psre_fs_devices_changed(void) {
}

void psre_m045_forget_slot(uint8_t slot) {
    (void)slot;
}
