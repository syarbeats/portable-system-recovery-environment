/* Host-test stand-in for the CMOS RTC (kernel/src/m072/rtc.c). Tests set these to simulate a clock. */
#include <psre/m072/clock.h>

bool psre_test_cmos_ok = false;
psre_m072_cmos_raw_t psre_test_cmos_raw;
unsigned psre_test_cmos_reads;

bool psre_m072_cmos_read(psre_m072_cmos_raw_t *raw) {
    ++psre_test_cmos_reads;
    if (!psre_test_cmos_ok) {
        return false;
    }
    *raw = psre_test_cmos_raw;
    return true;
}
