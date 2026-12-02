# Build 4.9.19 — USB hot-plug
- psre_m049_rescan(), M050 task (2 s), CLI `usb-rescan`.
- Unplug handling (endpoints dropped, slot disabled), replug works.
- Transfer events seen by M017/M018 are forwarded to M022 (no lost reports during enumeration).
- Test: tests/m064 and extended tests/m059, tests/m062.
