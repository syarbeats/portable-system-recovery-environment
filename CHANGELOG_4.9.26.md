# Build 4.9.26 — PS/2 fallback (M068)
Polled i8042 keyboard/mouse driver feeding M025; M049 probes PS/2 when USB input is incomplete.
Test: tests/m068, tests/m064 (PS/2-only).
