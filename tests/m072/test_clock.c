/* M072 host tests: CMOS decoding, date arithmetic, time zone parsing, PIT advance and resync. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <psre/m072/clock.h>

extern bool psre_test_cmos_ok;
extern psre_m072_cmos_raw_t psre_test_cmos_raw;
extern unsigned psre_test_cmos_reads;

static uint64_t fake_ticks = 5000u;
static char serial_buffer[4096];
static size_t serial_len;

uint64_t psre_pit_ticks(void) {
    return fake_ticks;
}

void serial_write_char(char c) {
    if (serial_len + 1u < sizeof(serial_buffer)) {
        serial_buffer[serial_len++] = c;
        serial_buffer[serial_len] = 0;
    }
}

void serial_write(const char *s) {
    while (*s) {
        serial_write_char(*s++);
    }
}

static uint8_t bcd(uint8_t v) {
    return (uint8_t)(((v / 10u) << 4) | (v % 10u));
}

/* 2026-12-15 09:39:05 in BCD, 24-hour mode (the PC default). */
static void set_rtc_bcd(uint8_t h, uint8_t m, uint8_t s) {
    psre_m072_cmos_raw_t raw = {.second = bcd(s),
                                .minute = bcd(m),
                                .hour = bcd(h),
                                .day = bcd(15),
                                .month = bcd(12),
                                .year = bcd(26),
                                .century = bcd(20),
                                .status_b = 0x02};
    psre_test_cmos_raw = raw;
    psre_test_cmos_ok = true;
}

static void test_date_math(void) {
    /* compare with the host C library over a wide range of days */
    for (uint64_t t = 0; t < 7300ull * 86400ull * 10ull; t += 86400ull * 37ull + 3671ull) {
        time_t tt = (time_t)t;
        struct tm *g = gmtime(&tt);
        psre_m072_datetime_t dt;
        psre_m072_from_seconds(t, &dt);
        assert(dt.year == g->tm_year + 1900 && dt.month == g->tm_mon + 1 && dt.day == g->tm_mday);
        assert(dt.hour == g->tm_hour && dt.minute == g->tm_min && dt.second == g->tm_sec);
        assert(dt.weekday == g->tm_wday);
        assert(psre_m072_to_seconds(&dt) == t);
    }
    assert(psre_m072_days_in_month(2024, 2) == 29);
    assert(psre_m072_days_in_month(2100, 2) == 28);
    assert(psre_m072_days_in_month(2000, 2) == 29);
    assert(psre_m072_days_in_month(2026, 12) == 31);
    assert(psre_m072_days_in_month(2026, 13) == 0);
    psre_m072_datetime_t dt = {.year = 2026, .month = 12, .day = 15, .hour = 16, .minute = 39, .second = 5};
    psre_m072_from_seconds(psre_m072_to_seconds(&dt), &dt);
    assert(dt.weekday == 2); /* Tuesday */
    assert(strcmp(psre_m072_weekday_name(dt.weekday), "Tuesday") == 0);
    assert(strcmp(psre_m072_month_name(12), "December") == 0);
    assert(strcmp(psre_m072_month_name(0), "???") == 0);
    char t[9], d[12];
    psre_m072_format_time(&dt, t);
    psre_m072_format_date(&dt, d);
    assert(strcmp(t, "16:39:05") == 0);
    assert(strcmp(d, "15 Dec 2026") == 0);
}

static void test_decode(void) {
    psre_m072_datetime_t dt;
    /* BCD, 24 hour */
    psre_m072_cmos_raw_t raw = {.second = 0x05,
                                .minute = 0x39,
                                .hour = 0x16,
                                .day = 0x15,
                                .month = 0x12,
                                .year = 0x26,
                                .century = 0x20,
                                .status_b = 0x02};
    assert(psre_m072_decode_cmos(&raw, &dt));
    assert(dt.year == 2026 && dt.month == 12 && dt.day == 15 && dt.hour == 16 && dt.minute == 39 &&
           dt.second == 5 && dt.weekday == 2);
    /* binary, 24 hour */
    psre_m072_cmos_raw_t bin = {.second = 5,
                                .minute = 39,
                                .hour = 16,
                                .day = 15,
                                .month = 12,
                                .year = 26,
                                .century = 20,
                                .status_b = 0x06};
    assert(psre_m072_decode_cmos(&bin, &dt) && dt.hour == 16 && dt.year == 2026);
    /* BCD, 12 hour: 4 PM = 0x80 | 0x04, 12 AM = 0x12 (midnight), 12 PM = 0x92 (noon) */
    raw.status_b = 0x00;
    raw.hour = 0x84;
    assert(psre_m072_decode_cmos(&raw, &dt) && dt.hour == 16);
    raw.hour = 0x12;
    assert(psre_m072_decode_cmos(&raw, &dt) && dt.hour == 0);
    raw.hour = 0x92;
    assert(psre_m072_decode_cmos(&raw, &dt) && dt.hour == 12);
    raw.hour = 0x00; /* hour 0 does not exist in 12-hour mode */
    assert(!psre_m072_decode_cmos(&raw, &dt));
    /* binary, 12 hour: 11 PM */
    bin.status_b = 0x04;
    bin.hour = 0x80 | 11;
    assert(psre_m072_decode_cmos(&bin, &dt) && dt.hour == 23);
    /* missing / bogus century register: assume 20xx */
    raw.status_b = 0x02;
    raw.hour = 0x16;
    raw.century = 0x00;
    assert(psre_m072_decode_cmos(&raw, &dt) && dt.year == 2026);
    raw.century = 0xFF;
    assert(psre_m072_decode_cmos(&raw, &dt) && dt.year == 2026);
    /* invalid values are rejected */
    psre_m072_cmos_raw_t bad = raw;
    bad.second = 0x5A; /* not BCD */
    assert(!psre_m072_decode_cmos(&bad, &dt));
    bad = raw;
    bad.month = 0x13;
    assert(!psre_m072_decode_cmos(&bad, &dt));
    bad = raw;
    bad.day = 0x31;
    bad.month = 0x11; /* 31 November */
    assert(!psre_m072_decode_cmos(&bad, &dt));
    bad = raw;
    bad.day = 0x29;
    bad.month = 0x02;
    bad.year = 0x25; /* 2025 is not a leap year */
    assert(!psre_m072_decode_cmos(&bad, &dt));
    bad.year = 0x24;
    assert(psre_m072_decode_cmos(&bad, &dt));
    psre_m072_cmos_raw_t floating = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}; /* no CMOS at all */
    assert(!psre_m072_decode_cmos(&floating, &dt));
    assert(!psre_m072_decode_cmos(0, &dt));
}

static void test_offsets(void) {
    int32_t m = 1234;
    assert(psre_m072_parse_offset("+07:00", &m) && m == 420);
    assert(psre_m072_parse_offset("+7", &m) && m == 420);
    assert(psre_m072_parse_offset("7", &m) && m == 420);
    assert(psre_m072_parse_offset("-05:00", &m) && m == -300);
    assert(psre_m072_parse_offset("+0530", &m) && m == 330);
    assert(psre_m072_parse_offset("-03:30", &m) && m == -210);
    assert(psre_m072_parse_offset("UTC", &m) && m == 0);
    assert(psre_m072_parse_offset("utc+8", &m) && m == 480);
    assert(psre_m072_parse_offset("GMT-2:30", &m) && m == -150);
    assert(psre_m072_parse_offset("0", &m) && m == 0);
    assert(psre_m072_parse_offset("+14:00", &m) && m == 840);
    assert(psre_m072_parse_offset("-12:00", &m) && m == -720);
    m = 99;
    assert(!psre_m072_parse_offset("+15", &m) && m == 99);
    assert(!psre_m072_parse_offset("-13", &m));
    assert(!psre_m072_parse_offset("+7:5", &m));
    assert(!psre_m072_parse_offset("+7:60", &m));
    assert(!psre_m072_parse_offset("+053", &m));
    assert(!psre_m072_parse_offset("WIB", &m));
    assert(!psre_m072_parse_offset("", &m));
    assert(!psre_m072_parse_offset("+", &m));
    assert(!psre_m072_parse_offset("+7x", &m));
    assert(!psre_m072_parse_offset(0, &m));
    char z[10];
    psre_m072_format_offset(420, z);
    assert(strcmp(z, "UTC+07:00") == 0);
    psre_m072_format_offset(-210, z);
    assert(strcmp(z, "UTC-03:30") == 0);
    psre_m072_format_offset(0, z);
    assert(strcmp(z, "UTC+00:00") == 0);
    assert(!psre_m072_set_offset_minutes(900));
    assert(!psre_m072_set_offset_minutes(-721));
}

static void test_clock_running(void) {
    /* no RTC: unavailable, nothing to show */
    psre_test_cmos_ok = false;
    assert(!psre_m072_initialize(0));
    assert(!psre_m072_available());
    psre_m072_datetime_t now;
    assert(!psre_m072_now(&now));
    assert(psre_m072_now_seconds() == 0);
    assert(psre_m072_get_offset_minutes() == 420); /* build default from -DPSRE_DEFAULT_TZ */
    serial_len = 0;
    psre_m072_report();
    assert(strstr(serial_buffer, "unavailable"));

    /* RTC holds 09:39:05 UTC; build default +07:00 gives 16:39:05 local */
    set_rtc_bcd(9, 39, 5);
    assert(psre_m072_initialize(0));
    assert(psre_m072_now(&now));
    assert(now.hour == 16 && now.minute == 39 && now.second == 5 && now.day == 15);
    serial_len = 0;
    psre_m072_report();
    assert(strstr(serial_buffer, "Tuesday 15 Dec 2026 16:39:05 (UTC+07:00)"));
    assert(strstr(serial_buffer, "BCD, 24-hour"));

    /* the boot command line overrides the build default; unknown words are ignored */
    assert(psre_m072_initialize("quiet psre.tz=-05:00 other=1"));
    assert(psre_m072_get_offset_minutes() == -300);
    assert(psre_m072_now(&now) && now.hour == 4 && now.minute == 39);
    assert(psre_m072_initialize("tz=UTC"));
    assert(psre_m072_now(&now) && now.hour == 9);
    assert(psre_m072_initialize("tz=bogus")); /* invalid: keep the build default */
    assert(psre_m072_get_offset_minutes() == 420);
    assert(psre_m072_initialize("xtz=+3 tz"));
    assert(psre_m072_get_offset_minutes() == 420);

    /* time advances with the PIT without touching the RTC */
    unsigned reads = psre_test_cmos_reads;
    fake_ticks += 99u;
    assert(psre_m072_now(&now) && now.second == 5);
    fake_ticks += 1u;
    assert(psre_m072_now(&now) && now.second == 6);
    fake_ticks += 55u * 100u; /* +55 s: 16:40:01 */
    assert(psre_m072_now(&now) && now.hour == 16 && now.minute == 40 && now.second == 1);
    assert(psre_test_cmos_reads == reads);

    /* crossing midnight local time changes the date */
    assert(psre_m072_set_offset_minutes(14 * 60 + 30) == false);
    assert(psre_m072_set_offset_minutes(14 * 60));
    assert(psre_m072_now(&now) && now.day == 15 && now.hour == 23);
    fake_ticks += 20u * 60u * 100u;
    assert(psre_m072_now(&now) && now.day == 16 && now.hour == 0 && now.minute == 0 && now.weekday == 3);
    assert(psre_m072_set_offset_minutes(420));

    /* after an hour the RTC is read again (cancels PIT drift) */
    set_rtc_bcd(10, 45, 0);
    fake_ticks += 3600u * 100u;
    assert(psre_m072_now(&now));
    assert(psre_test_cmos_reads == reads + 1u);
    assert(now.hour == 17 && now.minute == 45 && now.second == 0);

    /* a failed resync keeps the clock running from the last good reading */
    psre_test_cmos_ok = false;
    assert(!psre_m072_resync());
    assert(psre_m072_available());
    fake_ticks += 1000u;
    assert(psre_m072_now(&now) && now.hour == 17 && now.minute == 45 && now.second == 10);
    assert(psre_m072_get_status()->failures >= 1u);

    /* explicit resync picks up the RTC again */
    set_rtc_bcd(23, 59, 59);
    assert(psre_m072_resync());
    assert(psre_m072_now(&now) && now.day == 16 && now.hour == 6 && now.minute == 59);
}

int main(void) {
    test_date_math();
    test_decode();
    test_offsets();
    test_clock_running();
    puts("M072 clock host tests passed");
    return 0;
}
