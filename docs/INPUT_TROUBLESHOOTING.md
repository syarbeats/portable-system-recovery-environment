# Keyboard / mouse does not work on a PC

The desktop opens a **USB / INPUT DIAGNOSTICS** panel by itself (top right) while the keyboard or mouse is missing,
or while the mouse has not sent any data. F12 shows/hides it, Esc or a click on its title closes it.
Photograph it and compare with the table.

| What the panel shows | Meaning / what to try |
|---|---|
| `xHCI controller: not found` | the PC has no USB 3 (xHCI) controller PSRE can use; PS/2 is checked instead |
| `Root ports with a device now: none` and *No device is visible* | the xHCI sees nothing: try another port; PCs with Intel 7/8-series chipsets are switched to xHCI automatically (4.9.24); BIOS option "xHCI mode: Enabled" (not Auto/Smart Auto) can help |
| `P3 LS 046D:C077 OK mouse` | found and set up; if the cursor still does not move, `Reports mouse=0` and the endpoint counters show whether reports arrive |
| `P3 LS ... FAIL address device (tries 4)` | the device answered the reset but not the first descriptor request; try another port |
| `FAIL Address Device command, parameter error (cc 17)` | the controller rejected the device context (contexts are validated like a real xHCI in the tests) |
| `FAIL reading device descriptor, TRB error (cc 5)` | the first control transfer was rejected: malformed TRB. Fixed in 4.9.28 (chain bit) |
| `FAIL reading device descriptor, USB transaction error (cc 4)` | the device did not answer: try another port or replug |
| `FAIL configuration` / `FAIL HID descriptors` | enumeration got further; the stage tells where it stopped |
| `not a keyboard/mouse` | e.g. a flash drive or a hub; hubs are not supported, plug the mouse straight into the PC |
| `PS/2 keyboard: yes / PS/2 mouse: yes` | a PS/2 (i8042) device answered and is used |
| `no PS/2 controller` | this PC has no (emulated) PS/2 controller |

Not supported: USB hubs, Bluetooth, I2C touchpads (many modern laptops), absolute pointers.
Commands in the terminal (Ctrl+Alt+T): `usb-rescan`, `m018-info`, `m019-info`, `m021-info`, `m028-info`, `m022-info`.
