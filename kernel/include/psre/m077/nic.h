#ifndef PSRE_M077_NIC_H
#define PSRE_M077_NIC_H
/*
 * M077 - wired network card driver: Realtek RTL8111/8168 (PCI 10EC:8168, also 8161 and 8169), the
 * Gigabit chip on most PC motherboards. The same code drives the RTL8139 in "C+" mode, which is what
 * QEMU emulates (-device rtl8139), so the driver and the network stack (M078) can be tried in a VM.
 *
 * Polled, no interrupts: M078 calls psre_nic_receive() from its loop. One card at a time (the first found).
 * Rings: 32 transmit and 64 receive descriptors with 2 KiB buffers below 4 GiB.
 */
#include <stdbool.h>
#include <stdint.h>

#define PSRE_NIC_MTU_FRAME 1514u /* largest Ethernet frame without the CRC */

typedef enum {
    PSRE_NIC_NONE = 0,
    PSRE_NIC_RTL8168,  /* RTL8111/8168 family, 8169 */
    PSRE_NIC_RTL8139CP /* RTL8139C+ (QEMU) */
} psre_nic_kind_t;

typedef struct {
    bool present; /* a supported card was found on the PCI bus */
    bool ready;   /* reset, rings set up, receiver and transmitter on */
    bool link_up;
    psre_nic_kind_t kind;
    uint16_t vendor_id, device_id;
    uint8_t bus, device, function;
    uint32_t chip_xid; /* Realtek chip version (TxConfig bits), e.g. 0x541 = RTL8168h */
    char chip[40];
    uint8_t mac[6];
    uint32_t speed_mbps;
    bool full_duplex;
    uint64_t tx_packets, rx_packets, tx_bytes, rx_bytes;
    uint32_t tx_errors, rx_errors, tx_timeouts;
    char message[96];
} psre_nic_status_t;

/* Register access, replaceable for host tests (a model of the chip). */
typedef struct {
    uint32_t (*read)(void *ctx, uint32_t offset, uint8_t width);
    void (*write)(void *ctx, uint32_t offset, uint32_t value, uint8_t width);
    void *ctx;
} psre_nic_regs_t;

bool psre_nic_initialize(void); /* finds the card on PCI and starts it */
/* Starts a chip reached through regs (used by tests; the kernel calls it from psre_nic_initialize). */
bool psre_nic_start(const psre_nic_regs_t *regs, psre_nic_kind_t kind, uint16_t device_id);
bool psre_nic_send(const void *frame, uint32_t length);
uint32_t psre_nic_receive(void *buffer, uint32_t capacity); /* frame length, 0 = nothing waiting */
bool psre_nic_link_up(void);                                /* reads the PHY status now */
const psre_nic_status_t *psre_nic_get_status(void);
void psre_nic_report(void);
#endif
