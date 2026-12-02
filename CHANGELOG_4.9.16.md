# Build 4.9.16 — Low/Full-speed enumeration
Wireless mouse receivers are Low/Full-speed devices. M018 assumed an 8-byte EP0 for everything that is not
High-speed, so a Full-speed device with a bigger EP0 (common) failed the first descriptor read with a Babble error.
- Initial EP0 MPS by speed (LS 8, FS 64, HS 64, SS 512).
- LS/FS: read 8 bytes, Evaluate Context with bMaxPacketSize0, read the full descriptor.
- Test: tests/m062 (simulated xHC).
