#ifndef PSRE_M072_CLOCK_H
#define PSRE_M072_CLOCK_H
/*
 * M072 - Wall-clock time.
 *
 * The PC's battery-backed CMOS real-time clock (RTC) is read once at boot (and again every hour, or on
 * request). Between reads the time is advanced with the 100 Hz PIT tick counter, so asking for the
 * current time never touches the hardware.
 *
 * The RTC itself has no notion of a time zone: Windows keeps local time in it, Linux and most other
 * systems keep UTC. PSRE therefore adds a configurable offset ("time zone") to whatever the RTC holds:
 *   - default from the build:     make PSRE_TZ=+07:00
 *   - or from limine.conf:        cmdline: tz=+07:00
 *   - or at run time:             timezone +07:00   (terminal / serial console)
 * The offset is kept in memory only; PSRE never writes to the RTC.
 */
#include <stdbool.h>
#include <stdint.h>

#define PSRE_M072_OFFSET_MIN (-12 * 60) /* UTC-12:00 */
#define PSRE_M072_OFFSET_MAX (14 * 60)  /* UTC+14:00 */

typedef struct {
    uint16_t year;   /* 1970..2199 */
    uint8_t month;   /* 1..12 */
    uint8_t day;     /* 1..31 */
    uint8_t hour;    /* 0..23 */
    uint8_t minute;  /* 0..59 */
    uint8_t second;  /* 0..59 */
    uint8_t weekday; /* 0 = Sunday .. 6 = Saturday */
} psre_m072_datetime_t;

/* Raw register values as read from the CMOS RTC (see rtc.c). */
typedef struct {
    uint8_t second, minute, hour, day, month, year, century;
    uint8_t status_b; /* register 0x0B: bit 2 = binary (not BCD), bit 1 = 24-hour mode */
} psre_m072_cmos_raw_t;

typedef struct {
    bool initialized;
    bool available;           /* the RTC gave a valid date */
    int32_t offset_minutes;   /* added to the RTC time */
    uint64_t base_seconds;    /* RTC time (seconds since 1970-01-01) at the last read */
    uint64_t base_ticks;      /* PIT ticks at the last read */
    uint32_t reads, failures; /* successful / rejected RTC reads */
    bool rtc_binary, rtc_24h; /* how the RTC encodes its registers */
} psre_m072_status_t;

/* Hardware access (rtc.c). Returns false if no stable reading could be taken. */
bool psre_m072_cmos_read(psre_m072_cmos_raw_t *raw);

/* Reads the RTC and applies a "tz=..." option from the boot command line (may be 0). */
bool psre_m072_initialize(const char *boot_cmdline);
/* Reads the RTC again (also done automatically once an hour to cancel PIT drift). */
bool psre_m072_resync(void);
bool psre_m072_available(void);

/* Current local time (RTC time + offset). False if the RTC is unavailable. */
bool psre_m072_now(psre_m072_datetime_t *out);
/* Current local time as seconds since 1970-01-01 (0 if unavailable). */
uint64_t psre_m072_now_seconds(void);

int32_t psre_m072_get_offset_minutes(void);
bool psre_m072_set_offset_minutes(int32_t minutes);
/* Accepts "+7", "-3", "+07:00", "+0530", "-03:30", "UTC", "UTC+7", "GMT-2:30", "0". */
bool psre_m072_parse_offset(const char *text, int32_t *minutes);
/* "UTC+07:00" (10 bytes incl. terminator). */
void psre_m072_format_offset(int32_t minutes, char out[10]);

/* Date arithmetic (proleptic Gregorian calendar). */
uint64_t psre_m072_to_seconds(const psre_m072_datetime_t *dt);
void psre_m072_from_seconds(uint64_t seconds, psre_m072_datetime_t *out);
uint8_t psre_m072_days_in_month(uint16_t year, uint8_t month);
/* Converts raw CMOS registers (BCD/binary, 12/24 hour) to a date; false if the values are invalid. */
bool psre_m072_decode_cmos(const psre_m072_cmos_raw_t *raw, psre_m072_datetime_t *out);

/* Text helpers. */
void psre_m072_format_time(const psre_m072_datetime_t *dt, char out[9]);  /* "16:39:05" */
void psre_m072_format_date(const psre_m072_datetime_t *dt, char out[12]); /* "15 Dec 2026" */
const char *psre_m072_month_name(uint8_t month);                          /* "December" */
const char *psre_m072_weekday_name(uint8_t weekday);                      /* "Tuesday" */

const psre_m072_status_t *psre_m072_get_status(void);
void psre_m072_report(void);
#endif
