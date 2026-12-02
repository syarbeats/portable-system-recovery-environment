# PSRE — Portable System Recovery Environment

Integrated Build 4.9.28 — M001–M058

- x86_64, UEFI/Limine boot
- C kernel core and C++ subsystem foundation
- Framebuffer desktop with serial fallback
- Cumulative recovery, storage, USB/xHCI, HID, GUI, and diagnostics milestones M001–M058

## Build

Requires `x86_64-elf-gcc`, `x86_64-elf-g++`, GNU binutils, NASM, Limine binaries, and xorriso.

```sh
make
make iso
make run
make test-m058
```

## M058
M058 adds a read-only xHCI/HID endpoint audit. It preserves the established Desktop startup and event-loop path. A successful desktop boot does not imply keyboard/mouse input is working; confirm Transfer Event completions and M030 input counters on the target machine.

See `docs/INTEGRATION_M001_M058.md` and `docs/M058_*` for scope and validation limits.
