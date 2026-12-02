# Build 4.9.18 — wireless receiver HID support
- Tolerant M021 probe, 1024-byte descriptors, scoped collection detection, boot-protocol fallback.
- M028 accepts a mouse in a multi-function interface, ignores other report IDs, tolerates SET_PROTOCOL STALL.
- M028: per-element usages (fixes the missing scroll wheel).
- Test: tests/m063 (Logitech-style receiver, generic dongle, combo interface, >512 byte descriptor, ...).
