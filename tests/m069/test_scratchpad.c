/* HCSPARAMS2 scratchpad decoding: Max = (Hi[25:21] << 5) | Lo[31:27]. */
#include <psre/m012/xhci_caps.h>
#include <psre/m011/xhci.h>
#include <stdio.h>
#include <stdint.h>

void serial_write(const char *s) {
    (void)s;
}

void serial_write_char(char c) {
    (void)c;
}

#define CHECK(c)                                        \
    do {                                                \
        if (!(c)) {                                     \
            printf("FAIL line %d: %s\n", __LINE__, #c); \
            return 1;                                   \
        }                                               \
    } while (0)

static uint32_t hcs2(uint32_t hi, uint32_t lo) {
    return (hi << 21) | (lo << 27) | 0x00000F0Fu;
} /* other fields (IST, ERST max) set too */

int main(void) {
    CHECK(psre_m012_scratchpad_count(0) == 0);
    CHECK(psre_m012_scratchpad_count(hcs2(0, 16)) ==
          16); /* the Intel 8086:8C31 of the bug report (was 512) */
    CHECK(psre_m012_scratchpad_count(hcs2(0, 4)) == 4);
    CHECK(psre_m012_scratchpad_count(hcs2(1, 0)) == 32); /* Hi != 0: used to give 1 -> too few buffers */
    CHECK(psre_m012_scratchpad_count(hcs2(16, 0)) == 512);
    CHECK(psre_m012_scratchpad_count(hcs2(31, 31)) == 1023);
    CHECK(psre_m012_scratchpad_count(hcs2(2, 5)) == 69);
    puts("M012 scratchpad decode host test: PASS");
    return 0;
}
