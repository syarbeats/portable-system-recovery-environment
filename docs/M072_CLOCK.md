# M072 — Wall-clock time (CMOS RTC)

## Purpose
Provide the current date and time for the taskbar clock and the `date` command. PSRE only reads the clock; it never
sets it.

## Sources of time
| Source | Used for |
|---|---|
| CMOS RTC (ports 0x70/0x71) | date and time, read at boot, every hour and on `rtc-sync` |
| PIT (100 Hz, M003) | advancing the time between RTC reads (no port I/O per frame) |

## Reading the RTC (`rtc.c`)
1. Wait until register 0x0A bit 7 (update in progress) is clear.
2. Read seconds (0x00), minutes (0x02), hours (0x04), day (0x07), month (0x08), year (0x09), century (0x32) and
   status B (0x0B).
3. Repeat steps 1–2 and accept the reading only when both passes are identical (up to 8 attempts).
NMIs are masked (index bit 7) while the index register is set and re-enabled afterwards.

## Decoding (`clock.c`, `psre_m072_decode_cmos`)
- Status B bit 2 set: binary, else BCD (digits above 9 are rejected).
- Status B bit 1 set: 24-hour, else 12-hour with bit 7 of the hour as PM (12 AM = 00, 12 PM = 12).
- Century register used only if it decodes to 19–21, otherwise 20xx is assumed.
- Rejected: out-of-range fields, day beyond the month (leap years honoured), years before 1970, an all-0xFF
  (absent) CMOS. The taskbar then shows the uptime.

## Time zone
The RTC has no time zone. Windows keeps local time in it; Linux usually keeps UTC. PSRE adds an offset:
1. build default `make PSRE_TZ=+07:00` (compiled in as `PSRE_DEFAULT_TZ`, default `UTC`);
2. `limine.conf`: `cmdline: tz=+07:00` (or `psre.tz=`), read through the Limine executable command line request;
3. run time: `timezone +07:00` (lost at reboot).
Accepted forms: `+07:00`, `-05:00`, `+0530`, `+7`, `7`, `UTC`, `UTC+8`, `GMT-2:30`. Range UTC-12:00 … UTC+14:00.
Daylight saving time is not applied automatically.

## API (`psre/m072/clock.h`)
`psre_m072_initialize(cmdline)`, `psre_m072_resync()`, `psre_m072_available()`, `psre_m072_now(&dt)`,
`psre_m072_now_seconds()`, `psre_m072_get/set_offset_minutes()`, `psre_m072_parse_offset()`,
`psre_m072_format_offset/time/date()`, `psre_m072_to_seconds()`, `psre_m072_from_seconds()`,
`psre_m072_days_in_month()`, `psre_m072_month_name()`, `psre_m072_weekday_name()`, `psre_m072_report()`.

## GUI (M035)
- Tray (112 px, right end of the taskbar): time `HH:MM:SS` above the date `DD Mon YYYY`.
- Click: calendar flyout (288 x 278) above the tray — time, full date, offset and uptime, month grid (Monday
  first) with `<` / `>` buttons; the month title returns to the current month. Closed by Esc, a click outside,
  the Start button or launching an app.
- `psre_m035_refresh_clock()` redraws only when the displayed second changes.

## Commands
`date` / `time` / `m072-info`, `timezone [OFFSET]` / `tz`, `rtc-sync`.

## Tests
`tests/m072/run_host_tests.sh` (uses `tests/m072/cmos_stub.c` in place of the port I/O).
