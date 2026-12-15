/*
 * M072 - Wall-clock time: RTC decoding, date arithmetic, time zone offset and formatting.
 *
 * This file has no hardware access (that is rtc.c), so it is also built into the host tests.
 */
#include <psre/m072/clock.h>
#include <psre/m003/pit.h>
#include <psre/serial.h>

/* Build default, e.g. make PSRE_TZ=+07:00 (passed as -DPSRE_DEFAULT_TZ="+07:00"). */
#ifndef PSRE_DEFAULT_TZ
#define PSRE_DEFAULT_TZ "UTC"
#endif

#define TICKS_PER_SECOND 100u
#define RESYNC_TICKS     (3600u * TICKS_PER_SECOND) /* re-read the RTC once an hour */
#define SECONDS_PER_DAY  86400u
#define CMOS_BINARY_MODE 0x04u
#define CMOS_24HOUR_MODE 0x02u
#define CMOS_PM_BIT      0x80u

static psre_m072_status_t state;

static const char *const month_names[12] = {"January",   "February", "March",    "April",
                                            "May",       "June",     "July",     "August",
                                            "September", "October",  "November", "December"};
static const char *const weekday_names[7] = {"Sunday",   "Monday", "Tuesday", "Wednesday",
                                             "Thursday", "Friday", "Saturday"};

/* ---- date arithmetic ------------------------------------------------------ */

static bool is_leap(uint16_t year) {
    return (year % 4u == 0u && year % 100u != 0u) || year % 400u == 0u;
}

uint8_t psre_m072_days_in_month(uint16_t year, uint8_t month) {
    static const uint8_t days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1u || month > 12u) {
        return 0;
    }
    if (month == 2u && is_leap(year)) {
        return 29;
    }
    return days[month - 1u];
}

/* Days since 1970-01-01 (H. Hinnant's days_from_civil, for years >= 1970). */
static uint64_t days_from_civil(uint16_t year, uint8_t month, uint8_t day) {
    uint64_t y = (uint64_t)year - (month <= 2u ? 1u : 0u);
    uint64_t era = y / 400u;
    uint64_t yoe = y - era * 400u;                                          /* 0..399 */
    uint64_t mp = month > 2u ? (uint64_t)month - 3u : (uint64_t)month + 9u; /* March = 0 */
    uint64_t doy = (153u * mp + 2u) / 5u + (uint64_t)day - 1u;              /* 0..365 */
    uint64_t doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;                /* 0..146096 */
    return era * 146097u + doe - 719468u;
}

uint64_t psre_m072_to_seconds(const psre_m072_datetime_t *dt) {
    if (!dt) {
        return 0;
    }
    uint64_t days = days_from_civil(dt->year, dt->month, dt->day);
    return days * SECONDS_PER_DAY + (uint64_t)dt->hour * 3600u + (uint64_t)dt->minute * 60u + dt->second;
}

void psre_m072_from_seconds(uint64_t seconds, psre_m072_datetime_t *out) {
    if (!out) {
        return;
    }
    uint64_t days = seconds / SECONDS_PER_DAY;
    uint64_t rest = seconds % SECONDS_PER_DAY;
    out->hour = (uint8_t)(rest / 3600u);
    out->minute = (uint8_t)((rest / 60u) % 60u);
    out->second = (uint8_t)(rest % 60u);
    out->weekday = (uint8_t)((days + 4u) % 7u); /* 1970-01-01 was a Thursday */

    /* civil_from_days */
    uint64_t z = days + 719468u;
    uint64_t era = z / 146097u;
    uint64_t doe = z - era * 146097u;
    uint64_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    uint64_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    uint64_t mp = (5u * doy + 2u) / 153u;
    uint64_t day = doy - (153u * mp + 2u) / 5u + 1u;
    uint64_t month = mp < 10u ? mp + 3u : mp - 9u;
    uint64_t year = yoe + era * 400u + (month <= 2u ? 1u : 0u);
    out->year = (uint16_t)year;
    out->month = (uint8_t)month;
    out->day = (uint8_t)day;
}

/* ---- CMOS decoding -------------------------------------------------------- */

static bool from_bcd(uint8_t value, bool binary, uint8_t *out) {
    if (binary) {
        *out = value;
        return true;
    }
    uint8_t high = (uint8_t)(value >> 4);
    uint8_t low = (uint8_t)(value & 0x0Fu);
    if (high > 9u || low > 9u) {
        return false;
    }
    *out = (uint8_t)(high * 10u + low);
    return true;
}

bool psre_m072_decode_cmos(const psre_m072_cmos_raw_t *raw, psre_m072_datetime_t *out) {
    if (!raw || !out) {
        return false;
    }
    bool binary = (raw->status_b & CMOS_BINARY_MODE) != 0u;
    bool hour24 = (raw->status_b & CMOS_24HOUR_MODE) != 0u;
    uint8_t second, minute, hour, day, month, year, century;
    bool pm = !hour24 && (raw->hour & CMOS_PM_BIT) != 0u;
    uint8_t raw_hour = hour24 ? raw->hour : (uint8_t)(raw->hour & (uint8_t)~CMOS_PM_BIT);
    if (!from_bcd(raw->second, binary, &second) || !from_bcd(raw->minute, binary, &minute) ||
        !from_bcd(raw_hour, binary, &hour) || !from_bcd(raw->day, binary, &day) ||
        !from_bcd(raw->month, binary, &month) || !from_bcd(raw->year, binary, &year)) {
        return false;
    }
    if (!hour24) {
        if (hour < 1u || hour > 12u) {
            return false;
        }
        if (hour == 12u) {
            hour = 0u; /* 12 AM is midnight, 12 PM is noon */
        }
        if (pm) {
            hour = (uint8_t)(hour + 12u);
        }
    }
    /* The century register (0x32 on most PCs and QEMU) is optional: use it only if it is plausible. */
    if (!from_bcd(raw->century, binary, &century) || century < 19u || century > 21u) {
        century = 20u;
    }
    if (second > 59u || minute > 59u || hour > 23u || year > 99u || month < 1u || month > 12u) {
        return false;
    }
    uint16_t full_year = (uint16_t)(century * 100u + year);
    if (full_year < 1970u || day < 1u || day > psre_m072_days_in_month(full_year, month)) {
        return false;
    }
    out->year = full_year;
    out->month = month;
    out->day = day;
    out->hour = hour;
    out->minute = minute;
    out->second = second;
    out->weekday = (uint8_t)((days_from_civil(full_year, month, day) + 4u) % 7u);
    return true;
}

/* ---- time zone offset ----------------------------------------------------- */

static bool parse_number(const char **p, uint32_t max_digits, uint32_t *value, uint32_t *digits) {
    *value = 0;
    *digits = 0;
    while (**p >= '0' && **p <= '9' && *digits < max_digits) {
        *value = *value * 10u + (uint32_t)(**p - '0');
        ++*p;
        ++*digits;
    }
    return *digits > 0u;
}

static char lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

bool psre_m072_parse_offset(const char *text, int32_t *minutes) {
    if (!text || !minutes) {
        return false;
    }
    const char *p = text;
    while (*p == ' ') {
        ++p;
    }
    /* optional "UTC" / "GMT" prefix */
    if ((lower(p[0]) == 'u' && lower(p[1]) == 't' && lower(p[2]) == 'c') ||
        (lower(p[0]) == 'g' && lower(p[1]) == 'm' && lower(p[2]) == 't')) {
        p += 3;
        if (*p == 0 || *p == ' ') {
            *minutes = 0;
            return true;
        }
    }
    int32_t sign = 1;
    if (*p == '+') {
        ++p;
    } else if (*p == '-') {
        sign = -1;
        ++p;
    }
    uint32_t hours, mins = 0, digits, mdigits;
    if (!parse_number(&p, 4u, &hours, &digits)) {
        return false;
    }
    if (digits > 2u) { /* "+0530" */
        if (digits != 4u) {
            return false;
        }
        mins = hours % 100u;
        hours /= 100u;
    } else if (*p == ':') {
        ++p;
        if (!parse_number(&p, 2u, &mins, &mdigits) || mdigits != 2u) {
            return false;
        }
    }
    while (*p == ' ') {
        ++p;
    }
    if (*p != 0 || hours > 14u || mins > 59u) {
        return false;
    }
    int32_t total = sign * (int32_t)(hours * 60u + mins);
    if (total < PSRE_M072_OFFSET_MIN || total > PSRE_M072_OFFSET_MAX) {
        return false;
    }
    *minutes = total;
    return true;
}

void psre_m072_format_offset(int32_t minutes, char out[10]) {
    uint32_t a = (uint32_t)(minutes < 0 ? -minutes : minutes);
    uint32_t h = a / 60u, m = a % 60u;
    out[0] = 'U';
    out[1] = 'T';
    out[2] = 'C';
    out[3] = minutes < 0 ? '-' : '+';
    out[4] = (char)('0' + (h / 10u) % 10u);
    out[5] = (char)('0' + h % 10u);
    out[6] = ':';
    out[7] = (char)('0' + m / 10u);
    out[8] = (char)('0' + m % 10u);
    out[9] = 0;
}

int32_t psre_m072_get_offset_minutes(void) {
    return state.offset_minutes;
}

bool psre_m072_set_offset_minutes(int32_t minutes) {
    if (minutes < PSRE_M072_OFFSET_MIN || minutes > PSRE_M072_OFFSET_MAX) {
        return false;
    }
    state.offset_minutes = minutes;
    return true;
}

/* ---- reading the RTC ------------------------------------------------------ */

bool psre_m072_resync(void) {
    psre_m072_cmos_raw_t raw;
    psre_m072_datetime_t dt;
    uint64_t ticks = psre_pit_ticks();
    if (!psre_m072_cmos_read(&raw) || !psre_m072_decode_cmos(&raw, &dt)) {
        ++state.failures;
        /* keep running from the previous reading if there was one */
        if (state.available) {
            state.base_seconds += (ticks - state.base_ticks) / TICKS_PER_SECOND;
            state.base_ticks = ticks - (ticks - state.base_ticks) % TICKS_PER_SECOND;
        }
        return false;
    }
    state.rtc_binary = (raw.status_b & CMOS_BINARY_MODE) != 0u;
    state.rtc_24h = (raw.status_b & CMOS_24HOUR_MODE) != 0u;
    state.base_seconds = psre_m072_to_seconds(&dt);
    state.base_ticks = ticks;
    state.available = true;
    ++state.reads;
    return true;
}

/* Finds "tz=VALUE" (also "psre.tz=VALUE") in a space separated command line. */
static bool cmdline_offset(const char *cmdline, int32_t *minutes) {
    if (!cmdline) {
        return false;
    }
    const char *p = cmdline;
    while (*p) {
        while (*p == ' ') {
            ++p;
        }
        const char *word = p;
        while (*p && *p != ' ') {
            ++p;
        }
        if (p - word > 5 && word[0] == 'p' && word[1] == 's' && word[2] == 'r' && word[3] == 'e' &&
            word[4] == '.') {
            word += 5;
        }
        if (p - word > 3 && word[0] == 't' && word[1] == 'z' && word[2] == '=') {
            char value[16];
            uint32_t n = 0;
            for (const char *v = word + 3; v < p && n + 1u < sizeof(value); ++v) {
                value[n++] = *v;
            }
            value[n] = 0;
            return psre_m072_parse_offset(value, minutes);
        }
    }
    return false;
}

bool psre_m072_initialize(const char *boot_cmdline) {
    state.initialized = true;
    state.available = false;
    state.offset_minutes = 0;
    int32_t minutes;
    if (psre_m072_parse_offset(PSRE_DEFAULT_TZ, &minutes)) { /* an invalid build default means UTC */
        state.offset_minutes = minutes;
    }
    if (cmdline_offset(boot_cmdline, &minutes)) {
        state.offset_minutes = minutes; /* the boot option wins over the build default */
    }
    return psre_m072_resync();
}

bool psre_m072_available(void) {
    return state.available;
}

uint64_t psre_m072_now_seconds(void) {
    if (!state.available) {
        return 0;
    }
    uint64_t ticks = psre_pit_ticks();
    if (ticks - state.base_ticks >= RESYNC_TICKS) {
        (void)psre_m072_resync();
        ticks = psre_pit_ticks();
    }
    uint64_t utc = state.base_seconds + (ticks - state.base_ticks) / TICKS_PER_SECOND;
    int64_t local = (int64_t)utc + (int64_t)state.offset_minutes * 60;
    return local > 0 ? (uint64_t)local : 0u;
}

bool psre_m072_now(psre_m072_datetime_t *out) {
    if (!out || !state.available) {
        return false;
    }
    psre_m072_from_seconds(psre_m072_now_seconds(), out);
    return true;
}

/* ---- text ----------------------------------------------------------------- */

static void two_digits(char *out, uint32_t value) {
    out[0] = (char)('0' + (value / 10u) % 10u);
    out[1] = (char)('0' + value % 10u);
}

void psre_m072_format_time(const psre_m072_datetime_t *dt, char out[9]) {
    two_digits(out, dt->hour);
    out[2] = ':';
    two_digits(out + 3, dt->minute);
    out[5] = ':';
    two_digits(out + 6, dt->second);
    out[8] = 0;
}

void psre_m072_format_date(const psre_m072_datetime_t *dt, char out[12]) {
    const char *month = psre_m072_month_name(dt->month);
    two_digits(out, dt->day);
    out[2] = ' ';
    out[3] = month[0];
    out[4] = month[1];
    out[5] = month[2];
    out[6] = ' ';
    uint32_t y = dt->year;
    out[7] = (char)('0' + (y / 1000u) % 10u);
    out[8] = (char)('0' + (y / 100u) % 10u);
    out[9] = (char)('0' + (y / 10u) % 10u);
    out[10] = (char)('0' + y % 10u);
    out[11] = 0;
}

const char *psre_m072_month_name(uint8_t month) {
    return month >= 1u && month <= 12u ? month_names[month - 1u] : "???";
}

const char *psre_m072_weekday_name(uint8_t weekday) {
    return weekday < 7u ? weekday_names[weekday] : "???";
}

const psre_m072_status_t *psre_m072_get_status(void) {
    return &state;
}

static void write_u32(uint32_t v) {
    char b[11];
    uint32_t n = 0;
    do {
        b[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v && n < sizeof(b));
    while (n) {
        serial_write_char(b[--n]);
    }
}

void psre_m072_report(void) {
    char offset[10];
    psre_m072_format_offset(state.offset_minutes, offset);
    serial_write("\n--- M072 CLOCK ---\n");
    psre_m072_datetime_t now;
    if (psre_m072_now(&now)) {
        char t[9], d[12];
        psre_m072_format_time(&now, t);
        psre_m072_format_date(&now, d);
        serial_write("Local time: ");
        serial_write(psre_m072_weekday_name(now.weekday));
        serial_write(" ");
        serial_write(d);
        serial_write(" ");
        serial_write(t);
        serial_write(" (");
        serial_write(offset);
        serial_write(")\n");
    } else {
        serial_write("Local time: unavailable (no valid CMOS RTC reading)\n");
    }
    serial_write("Time zone offset: ");
    serial_write(offset);
    serial_write("  (change with: timezone +07:00)\nRTC: ");
    serial_write(state.available ? (state.rtc_binary ? "binary" : "BCD") : "-");
    serial_write(state.available ? (state.rtc_24h ? ", 24-hour" : ", 12-hour") : "");
    serial_write(" reads=");
    write_u32(state.reads);
    serial_write(" failures=");
    write_u32(state.failures);
    serial_write("\n");
}
