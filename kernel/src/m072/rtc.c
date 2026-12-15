/*
 * M072 - CMOS real-time clock access (ports 0x70/0x71). Read only: PSRE never sets the RTC.
 *
 * The RTC updates its registers once a second; while it does (status A bit 7, "update in progress")
 * the values may be half old, half new. The registers are therefore read only when no update is in
 * progress, and read twice: the reading is accepted when both passes agree.
 */
#include <psre/m072/clock.h>

#define CMOS_ADDRESS 0x70
#define CMOS_DATA    0x71
#define NMI_DISABLE  0x80u /* keep NMIs masked while the index register is set */

#define REG_SECONDS  0x00
#define REG_MINUTES  0x02
#define REG_HOURS    0x04
#define REG_DAY      0x07
#define REG_MONTH    0x08
#define REG_YEAR     0x09
#define REG_STATUS_A 0x0A
#define REG_STATUS_B 0x0B
#define REG_CENTURY  0x32
#define REG_STATUS_D 0x0D /* read-only; selected at the end so NMIs are enabled again */

#define UPDATE_IN_PROGRESS 0x80u
#define MAX_WAIT_LOOPS     2000000u /* far longer than the ~2 ms an update takes */
#define MAX_ATTEMPTS       8u

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static uint8_t cmos_register(uint8_t reg) {
    outb(CMOS_ADDRESS, (uint8_t)(NMI_DISABLE | reg));
    return inb(CMOS_DATA);
}

static bool wait_for_update_end(void) {
    for (uint32_t i = 0; i < MAX_WAIT_LOOPS; ++i) {
        if (!(cmos_register(REG_STATUS_A) & UPDATE_IN_PROGRESS)) {
            return true;
        }
    }
    return false;
}

static void read_all(psre_m072_cmos_raw_t *raw) {
    raw->second = cmos_register(REG_SECONDS);
    raw->minute = cmos_register(REG_MINUTES);
    raw->hour = cmos_register(REG_HOURS);
    raw->day = cmos_register(REG_DAY);
    raw->month = cmos_register(REG_MONTH);
    raw->year = cmos_register(REG_YEAR);
    raw->century = cmos_register(REG_CENTURY);
    raw->status_b = cmos_register(REG_STATUS_B);
}

static bool same(const psre_m072_cmos_raw_t *a, const psre_m072_cmos_raw_t *b) {
    return a->second == b->second && a->minute == b->minute && a->hour == b->hour && a->day == b->day &&
           a->month == b->month && a->year == b->year && a->century == b->century &&
           a->status_b == b->status_b;
}

static void release_index(void) {
    outb(CMOS_ADDRESS, REG_STATUS_D); /* NMI bit clear */
}

bool psre_m072_cmos_read(psre_m072_cmos_raw_t *raw) {
    if (!raw) {
        return false;
    }
    bool ok = false;
    for (uint32_t attempt = 0; attempt < MAX_ATTEMPTS; ++attempt) {
        psre_m072_cmos_raw_t first, second;
        if (!wait_for_update_end()) {
            break;
        }
        read_all(&first);
        if (!wait_for_update_end()) {
            break;
        }
        read_all(&second);
        if (same(&first, &second)) {
            *raw = second;
            ok = true;
            break;
        }
    }
    release_index();
    return ok;
}
