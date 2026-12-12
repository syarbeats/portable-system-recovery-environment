/* Host regression for wireless receivers / composite HID devices (M021 probe + M028 mouse + M024 boot). */
#include <psre/m021/hid.h>
#include <psre/m024/mouse.h>
#include <psre/m028/mouse.h>
#include <psre/m018/usb_enumerate.h>
#include <psre/m019/usb_config.h>
#include <psre/m020/usb_device.h>
#include <stdio.h>
#include <string.h>

/* ---- scenario plumbing ---- */
typedef struct {
    const uint8_t *data;
    uint16_t len;
    bool stall;
} rdesc_t;

static rdesc_t rdesc[8];
static uint8_t big_buf[1400];
static psre_m019_status_t cfg;
static psre_m020_status_t m20;
static psre_m018_status_t m18 = {.address_assigned = true, .slot_id = 1};
static bool set_protocol_stalls;

void serial_write(const char *s) {
    (void)s;
}

void serial_write_char(char c) {
    (void)c;
}

const psre_m018_status_t *psre_m018_get_status(void) {
    return &m18;
}

const psre_m019_status_t *psre_m019_get_status(void) {
    return &cfg;
}

const psre_m020_status_t *psre_m020_get_status(void) {
    return &m20;
}

bool psre_m018_control_in(uint8_t rt, uint8_t rq, uint16_t v, uint16_t idx, uint16_t len, uint8_t *out,
                          uint16_t cap) {
    if (rt != 0x81 || rq != 6 || v != 0x2200 || idx >= 8 || rdesc[idx].stall || !rdesc[idx].data ||
        len > cap) {
        return false;
    }
    for (uint16_t i = 0; i < len; ++i) {
        out[i] = i < rdesc[idx].len ? rdesc[idx].data[i] : 0;
    }
    return true;
}

bool psre_m018_control_no_data(uint8_t rt, uint8_t rq, uint16_t v, uint16_t idx) {
    (void)rt;
    (void)rq;
    (void)v;
    (void)idx;
    return !set_protocol_stalls;
}

/* ---- descriptors ---- */
static const uint8_t KBD_BOOT[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x03, 0x95, 0x05, 0x75, 0x01,
    0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02, 0x95, 0x01, 0x75, 0x03, 0x91, 0x03, 0x95, 0x06,
    0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00, 0xC0};
/* Logitech-like: Report ID 2 = 16 buttons + 12-bit X/Y + wheel + AC Pan (8 bytes with ID), ID 3 = consumer
 * keys */
static const uint8_t MOUSE_RID[] = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x02, 0x09, 0x01, 0xA1, 0x00, 0x05, 0x09, 0x19, 0x01,
    0x29, 0x10, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x10, 0x81, 0x02, 0x05, 0x01, 0x16, 0x01,
    0xF8, 0x26, 0xFF, 0x07, 0x75, 0x0C, 0x95, 0x02, 0x09, 0x30, 0x09, 0x31, 0x81, 0x06, 0x15, 0x81,
    0x25, 0x7F, 0x75, 0x08, 0x95, 0x01, 0x09, 0x38, 0x81, 0x06, 0x05, 0x0C, 0x0A, 0x38, 0x02, 0x95,
    0x01, 0x81, 0x06, 0xC0, 0xC0, 0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x03, 0x19, 0x00, 0x2A,
    0x3C, 0x02, 0x15, 0x00, 0x26, 0x3C, 0x02, 0x75, 0x10, 0x95, 0x02, 0x81, 0x00, 0xC0};
/* generic 2.4G mouse: 3 buttons + 3 padding bits, X, Y, wheel, no report ID (4 bytes) */
static const uint8_t MOUSE_PLAIN[] = {0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x01, 0xA1, 0x00, 0x05,
                                      0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01, 0x95, 0x03,
                                      0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x05, 0x81, 0x03, 0x05,
                                      0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7F,
                                      0x75, 0x08, 0x95, 0x03, 0x81, 0x06, 0xC0, 0xC0};
/* one interface: Mouse (ID 1) and Keyboard (ID 2) collections */
static uint8_t COMBO[200];
static uint16_t combo_len;

static void build_combo(void) {
    static const uint8_t m[] = {0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x01, 0x09, 0x01, 0xA1, 0x00, 0x05,
                                0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01, 0x95, 0x03, 0x75, 0x01,
                                0x81, 0x02, 0x95, 0x01, 0x75, 0x05, 0x81, 0x03, 0x05, 0x01, 0x09, 0x30, 0x09,
                                0x31, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x02, 0x81, 0x06, 0xC0, 0xC0};
    static const uint8_t k[] = {0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x02, 0x05, 0x07, 0x19, 0xE0, 0x29,
                                0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x06,
                                0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00, 0xC0};
    memcpy(COMBO, m, sizeof m);
    memcpy(COMBO + sizeof m, k, sizeof k);
    combo_len = (uint16_t)(sizeof m + sizeof k);
}

/* >512 byte descriptor: the mouse followed by many vendor-defined Feature items (as real gaming mice) */
static uint16_t build_big(void) {
    uint16_t n = sizeof MOUSE_PLAIN;
    memcpy(big_buf, MOUSE_PLAIN, n);
    while (n < 700) {
        static const uint8_t v[] = {0x06, 0x00, 0xFF, 0x09, 0x01, 0xA1, 0x01, 0x15, 0x00, 0x26, 0xFF,
                                    0x00, 0x75, 0x08, 0x95, 0x04, 0x09, 0x02, 0xB1, 0x02, 0xC0};
        memcpy(big_buf + n, v, sizeof v);
        n += sizeof v;
    }
    return n;
}

static void iface(uint8_t idx, uint8_t sub, uint8_t proto, uint8_t ep, uint16_t mps, uint8_t interval,
                  const uint8_t *d, uint16_t len, bool stall) {
    psre_m019_interface_t *i = &cfg.interfaces[cfg.interface_count++];
    *i = (psre_m019_interface_t){.number = idx,
                                 .alternate_setting = 0,
                                 .class_code = 3,
                                 .subclass = sub,
                                 .protocol = proto,
                                 .endpoint_count = 1,
                                 .first_endpoint = cfg.endpoint_count,
                                 .hid_descriptor_present = true,
                                 .hid_report_descriptor_length = len};
    cfg.endpoints[cfg.endpoint_count++] =
        (psre_m019_endpoint_t){.address = ep, .attributes = 3, .max_packet_size = mps, .interval = interval};
    rdesc[idx] = (rdesc_t){d, len, stall};
}

static void reset(void) {
    memset(&cfg, 0, sizeof cfg);
    memset(rdesc, 0, sizeof rdesc);
    cfg.success = true;
    m20.configured = true;
    set_protocol_stalls = false;
}

#define CHECK(c)                                        \
    do {                                                \
        if (!(c)) {                                     \
            printf("FAIL line %d: %s\n", __LINE__, #c); \
            return 1;                                   \
        }                                               \
    } while (0)

int main(void) {
    build_combo();
    /* ===== A: Logitech-style receiver: kbd boot + mouse(report IDs, consumer) + vendor interface that STALLs
     * ===== */
    reset();
    iface(0, 1, 1, 0x81, 8, 8, KBD_BOOT, sizeof KBD_BOOT, false);
    iface(1, 1, 2, 0x82, 8, 2, MOUSE_RID, sizeof MOUSE_RID, false);
    iface(2, 0, 0, 0x83, 32, 2, 0, 64, true); /* vendor HID++: GET_DESCRIPTOR stalls */
    CHECK(psre_m021_probe_hid());
    const psre_m021_status_t *h = psre_m021_get_status();
    CHECK(h->hid_interface_count == 2 && h->skipped_interfaces == 1 && h->failure_stage == 0);
    CHECK(h->interfaces[0].kind == PSRE_HID_DEVICE_KEYBOARD &&
          h->interfaces[1].kind == PSRE_HID_DEVICE_MOUSE);
    /* the consumer collection (ID 3) must not be mistaken for a mouse */
    CHECK(h->interfaces[1].report_id_count == 2);
    bool id2_mouse = false, id3_mouse = true;
    for (int r = 0; r < 2; ++r) {
        if (h->interfaces[1].report_ids[r].report_id == 2) {
            id2_mouse = h->interfaces[1].report_ids[r].has_mouse;
        }
        if (h->interfaces[1].report_ids[r].report_id == 3) {
            id3_mouse = h->interfaces[1].report_ids[r].has_mouse;
        }
    }
    CHECK(id2_mouse && !id3_mouse);
    CHECK(psre_m028_initialize());
    CHECK(psre_m028_get_status()->interface_number == 1 && psre_m028_get_status()->endpoint_address == 0x82 &&
          psre_m028_get_status()->has_report_ids);
    uint8_t rep[8] = {2,    0x01, 0x00, 0x05,
                      0xD0, 0xFF, 0x01, 0x00}; /* left button, dx=+5, dy=-3 (12 bit), wheel +1 */
    CHECK(psre_m028_process_report(rep, 8));
    CHECK(psre_m028_get_status()->buttons == 1 && psre_m028_get_status()->delta_x == 5 &&
          psre_m028_get_status()->delta_y == -3 && psre_m028_get_status()->wheel == 1);
    uint8_t cons[5] = {3, 0x30, 0x00, 0x00, 0x00}; /* consumer report: ignored, not 'malformed' */
    CHECK(!psre_m028_process_report(cons, 5) && psre_m028_get_status()->ignored_reports == 1 &&
          psre_m028_get_status()->malformed_reports == 0);

    /* ===== B: generic 2.4G mouse, single non-boot interface, 4-byte reports ===== */
    reset();
    iface(0, 0, 0, 0x81, 4, 10, MOUSE_PLAIN, sizeof MOUSE_PLAIN, false);
    CHECK(psre_m021_probe_hid() && psre_m021_get_status()->interfaces[0].kind == PSRE_HID_DEVICE_MOUSE);
    CHECK(psre_m028_initialize());
    uint8_t r4[4] = {0x02, 0xF6, 0x0A, 0xFF};
    CHECK(psre_m028_process_report(r4, 4));
    CHECK(psre_m028_get_status()->buttons == 2 && psre_m028_get_status()->delta_x == -10 &&
          psre_m028_get_status()->delta_y == 10 && psre_m028_get_status()->wheel == -1);

    /* ===== C: one interface with a Mouse AND a Keyboard collection (report IDs): used to be rejected =====
     */
    reset();
    iface(0, 0, 0, 0x81, 8, 10, COMBO, combo_len, false);
    CHECK(psre_m021_probe_hid() &&
          psre_m021_get_status()->interfaces[0].kind == PSRE_HID_DEVICE_KEYBOARD_MOUSE);
    CHECK(psre_m028_initialize() && psre_m028_get_status()->has_report_ids);
    uint8_t rc[4] = {1, 0x01, 0x04, 0x00};
    CHECK(psre_m028_process_report(rc, 4) && psre_m028_get_status()->delta_x == 4 &&
          psre_m028_get_status()->buttons == 1);
    uint8_t rk[8] = {2, 0, 0, 4, 0, 0, 0, 0};
    CHECK(!psre_m028_process_report(rk, 8) &&
          psre_m028_get_status()->malformed_reports == 0); /* keyboard ID ignored */

    /* ===== D: report descriptor longer than 512 bytes (limit was 512) ===== */
    reset();
    uint16_t bl = build_big();
    CHECK(bl > 512 && bl <= 1024);
    iface(0, 0, 0, 0x81, 8, 10, big_buf, bl, false);
    CHECK(psre_m021_probe_hid() && psre_m021_get_status()->interfaces[0].kind == PSRE_HID_DEVICE_MOUSE);
    CHECK(psre_m028_initialize());
    uint8_t r4b[4] = {0, 3, 0, 0};
    CHECK(psre_m028_process_report(r4b, 4) && psre_m028_get_status()->delta_x == 3);

    /* ===== E: SET_PROTOCOL(Report) rejected by the device: still usable ===== */
    reset();
    set_protocol_stalls = true;
    iface(0, 1, 2, 0x81, 4, 10, MOUSE_PLAIN, sizeof MOUSE_PLAIN, false);
    CHECK(psre_m021_probe_hid() && psre_m028_initialize());

    /* ===== F: boot-class mouse whose report descriptor cannot be read -> boot protocol (M024) ===== */
    reset();
    iface(0, 1, 2, 0x81, 4, 10, 0, 52, true);
    CHECK(psre_m021_probe_hid());
    CHECK(psre_m021_get_status()->interfaces[0].kind == PSRE_HID_DEVICE_MOUSE &&
          psre_m021_get_status()->skipped_interfaces == 0);
    CHECK(!psre_m028_initialize()); /* report-protocol parser cannot work ... */
    CHECK(psre_m024_initialize());  /* ... the boot driver can */
    uint8_t rb[3] = {1, 5, 0xFE};
    CHECK(psre_m024_process_report(rb, 3) && psre_m024_get_status()->delta_x == 5 &&
          psre_m024_get_status()->delta_y == -2);

    /* ===== G: only unusable vendor interfaces -> probe fails, and says why ===== */
    reset();
    iface(0, 0, 0, 0x81, 32, 2, 0, 64, true);
    iface(1, 0, 0, 0x82, 32, 2, 0, 64, true);
    CHECK(!psre_m021_probe_hid() && psre_m021_get_status()->failure_stage == 5);

    /* ===== H: a keyboard-only device still probes and has no mouse candidate ===== */
    reset();
    iface(0, 1, 1, 0x81, 8, 10, KBD_BOOT, sizeof KBD_BOOT, false);
    CHECK(psre_m021_probe_hid() && psre_m021_get_status()->mouse_count == 0 && !psre_m028_initialize());
    puts("M021/M028 wireless receiver host test: PASS");
    return 0;
}
