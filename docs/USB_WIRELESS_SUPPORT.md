# Wireless mouse / USB receiver support (4.9.16 - 4.9.19)

Wireless mice and keyboards connect through a small USB **receiver (dongle)**. These differ from wired devices:

| Property | What PSRE now handles |
|---|---|
| Low/Full-speed (not High-speed) | correct EP0 packet size + Evaluate Context (4.9.16) |
| `bInterval` in ms, e.g. 1 or 8 | valid xHCI Interval field 3..10 (4.9.17) |
| Several HID interfaces in one dongle (keyboard, mouse, vendor/HID++) | a broken interface is skipped, others work (4.9.18) |
| Mouse reports with a Report ID, 12/16-bit X/Y, extra consumer/vendor collections | descriptor-driven parser, other IDs ignored (4.9.18) |
| Long report descriptors | up to 1024 bytes (4.9.18) |
| STALL on an unsupported request | EP0/endpoint recovery (4.9.17) |
| Dongle plugged in after boot | automatic rescan every 2 s, or `usb-rescan` (4.9.19) |
| Dongle unplugged / replugged | endpoints dropped, new device picked up (4.9.19) |

## Not supported yet
- Devices behind a **USB hub** (root-port devices only).
- Bluetooth mice (they need a Bluetooth stack, not USB HID).
- Absolute pointing devices (tablets/touch).
- Non-boot keyboards (report-protocol keyboards): keyboards need the HID *boot* interface.

## If the mouse still does not work on your PC
Open the terminal (Ctrl+Alt+T, needs a working keyboard) and run, then note what is printed:

    usb-rescan        look for newly connected devices now
    m018-info         enumeration result (speed, VID/PID, failure stage)
    m019-info         interfaces and endpoints of the dongle
    m021-info         HID interfaces, kind (KEYBOARD / MOUSE / OTHER) and report IDs
    m028-info         mouse parser result (fields, malformed/ignored reports)
    m022-info         interrupt endpoints (transfers, timeouts, recoveries)

`Failure stage` in m018-info: 1 slot missing, 4 Address Device failed, 5 descriptor read failed.
