# Build 4.9.33 — Taskbar wall clock
The taskbar clock shows the current time and date from the PC's CMOS real-time clock (new module M072) instead of
the uptime, with a configurable time zone (`make PSRE_TZ=+07:00`, `cmdline: tz=+07:00` in limine.conf, or the
`timezone` command). Clicking the clock opens a calendar flyout. New commands: `date`, `timezone`, `rtc-sync`.
See CHANGELOG.md and docs/M072_CLOCK.md.
