# Build 4.9.28 — real-hardware USB fix
All devices failed at 'address device' on an Intel 8086:8C31 PC: CHAIN bit on Setup/Data TRBs of control transfers
(TRB Error on real xHCI, ignored by QEMU). Also: scratchpad count decoded with Hi/Lo swapped, EP0 Link TRB target,
failure stage + completion code shown in the diagnostics panel, PS/2 polling gated.
Tests: strict simulated xHC (tests/m062, tests/m059), tests/m069, tests/m067, tests/m064.
