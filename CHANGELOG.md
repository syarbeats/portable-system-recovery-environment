## Build 4.9.36 — Wired network (Realtek RTL8168)
PSRE can use the PC's wired Ethernet port: DHCP, ping, DNS, HTTP pages and downloads onto the USB stick.
- M077 (new) Realtek RTL8111/8168/8169 driver (PCI 10EC:8168, 8161, 8169), also RTL8139 in C+ mode (QEMU):
  PCI power state D0, MMIO, reset, MAC, 32/64-descriptor rings, polled transmit/receive, PHY power-up and
  auto-negotiation (PHYAR, or OCP on RTL8168g and later), link speed/duplex, chip version names.
- M078 (new) IPv4 stack: Ethernet, ARP, IPv4, ICMP echo, UDP, DHCP client with renewal, DNS resolver (CNAME,
  NXDOMAIN, two servers), TCP client (retransmission, windows, FIN/RST), HTTP/1.0 client (redirects, chunked).
  Runs no server; off until "net up".
- Terminal commands: net [up|down|static], ping, nslookup, http, wget (saves onto the USB stick).
- M076: psre_copy_save_begin/write/end to save a file piece by piece onto the stick.
- make run attaches QEMU's RTL8139 on user networking (QEMU_NET=).
- Tests: tests/m077 (driver vs chip model), tests/m078 (stack on a simulated lossy network). All 49 test
  scripts pass. Not yet tried on a real RTL8168.

## Build 4.9.35 — Copy and paste to USB sticks
File Explorer can copy files and whole folders from any drive onto a USB stick formatted FAT32, the only kind
of drive PSRE writes to (the PC's disks stay read-only).
- M075 (new) FAT32 writer for USB sticks: data first, directory entry last; never overwrites; every FAT copy
  updated; FSInfo free count invalidated while writing and restored on close; FAT "clean" bit cleared while
  writing; boot/reserved sectors never written; VFAT long names with ~N aliases (hashed aliases for big
  folders); refuses write-protected sticks; write-through cache of directory/FAT sectors.
- M076 (new) copy engine: clipboard of up to 64 paths, Paste in the background (M050 task) with progress and
  cancel, files renamed " (2)" instead of replaced, folders merged, folder-into-itself refused, files over
  4 GiB or unreadable skipped and counted; New folder; Delete (recursive); terminal commands copy, paste
  [DIR|status|stop], mkdir, del, clip [clear]. A paste and the malware scan cannot run at the same time
  (psre_fs_claim).
- M042 File Explorer: multi-select (Ctrl+click, Shift+click, Ctrl+A), New folder / Copy / Paste / Delete at
  the left of the command bar (Copy, Paste and Delete become icons when space is short) and in the right-click
  menu, Ctrl+C / Ctrl+V / Ctrl+Shift+N / Del, a name box for new folders, a delete confirmation, a paste
  progress panel; the folder is read again after a paste; a pulled stick takes the Explorer back to This PC.
- M006: FAT32 long file names are read (listings, paths, node API) and 8.3 lower-case flags honoured.
- M044/M047: SCSI WRITE(10), MODE SENSE(6) (write protection), SYNCHRONIZE CACHE; psre_m047_write_sectors,
  psre_m047_flush; bring-up retries TEST UNIT READY after "unit attention" (REQUEST SENSE).
- M049: a USB stick is set up automatically at boot and when plugged in later (no more m044/m046/m047-init);
  unplugging closes it. M045: the bulk transfer ring wraps (it stopped after 255 transfers); keyboard/mouse
  events seen while waiting for the stick go to M022 instead of being dropped.
- make run QEMU_USB_DISK=img attaches a USB stick; tools/make_usb_stick.sh makes one.
- Tests: tests/m075 (writer vs mkfs.fat/fsck.fat/mtools), tests/m076 (NTFS test disk → FAT32 stick end to end,
  every CRC checked), M042/M045/M047/M064 tests extended. All 47 test scripts pass.

## Build 4.9.34 — Offline malware scanner
PSRE can now check the host PC's drives for malware while Windows is not running. Read-only: findings are
listed, nothing on the drive is changed.
- M073 (new) scanner engine: whole-file MD5/SHA-1/SHA-256 signatures (size-filtered: only files whose size is
  in the database are hashed), PE section hashes, byte patterns indexed by two bytes of their longest literal;
  ClamAV's text formats .hdb .hsb .mdb .msb .ndb .fp .sfp .ign2 (+ .hdu/.hsu/.mdu/.msu/.ndu); EICAR built in.
- Heuristics: double/hidden extensions, programs disguised as documents, programs and scripts in Startup,
  Temp, Public, loose in AppData/ProgramData, autorun.inf, hosts-file redirects, unusual PE structure.
- Autostart checks from the offline registry (new read-only regf reader): HKLM and every user's Run/RunOnce/
  Policies Run keys, Winlogon Shell/Userinit, Image File Execution Options debuggers (sticky-keys backdoor),
  scheduled tasks. Commands are rated (encoded PowerShell, mshta/regsvr32/certutil tricks, Temp/AppData...).
- Quick scan, full scan, folder scan, all internal drives; runs in the background (M050 task) with progress.
- M074 (new) "Malware Scan" window: desktop/taskbar/Start-menu shield icon, buttons, folder box, progress,
  results sorted by severity with details and SHA-256, low/info filter; compact layout on small screens.
- Commands: scan quick|full [all], scan folder PATH, scan status|stop|results [level]|db, scan load PATH,
  scan maxsize MB. Every finding is also logged on the serial console.
- Signatures: files in signatures/ become ISO boot modules (Limine module request; make SIGNATURES_DIR=...),
  or are loaded at run time from any drive; tools/clamav_import.sh unpacks ClamAV .cvd/.cld databases.
- M006: by-reference node API (psre_fs_list_ref/open_ref/seek/read) for FAT32 and NTFS; multi-sector reads
  for file data on AHCI and USB disks (NTFS bulk reader in M071) — about twice as fast in QEMU.
- M050: room for 12 event-loop tasks (was 8).
- Tests: tests/m073 (hash vectors, every signature feature, PE, heuristics, registry reader on libhivex hives
  + corruption fuzzing, signature-parser fuzzing, engine end to end on a generated sample drive in every mode);
  tests/m071 now also reads all 3,624 NTFS test files and a multi-cluster FAT32 file through the node API
  (including the AHCI path); the GUI launch test opens Malware Scan at 11 screen sizes and runs scans.
  tools/make_scan_test_disk.sh builds a harmless "infected" Windows test disk. All 45 test scripts pass.

## Build 4.9.33 — Taskbar wall clock (current time and date)
The counter at the right end of the taskbar showed the time since boot (00:20:34). It now shows the current time.
- New module M072 (`kernel/src/m072/clock.c`, `rtc.c`): reads the battery-backed CMOS real-time clock (ports
  0x70/0x71) at boot, read-only. Waits for "update in progress" to clear and reads twice until both passes agree;
  handles BCD and binary registers, 12- and 24-hour mode and the century register (0x32, optional). Invalid or
  missing CMOS values are rejected. Between reads the time advances with the 100 Hz PIT; the RTC is read again once
  an hour to cancel drift (and on `rtc-sync`).
- Time zone: the RTC holds local time on Windows PCs and UTC on most Linux-only PCs, so a UTC offset (UTC-12:00 to
  UTC+14:00) is added. Set it at build time (`make PSRE_TZ=+07:00`), in `limine.conf` (`cmdline: tz=+07:00`, uses
  the Limine executable command line request) or at run time with `timezone +07:00` (until reboot). Default: UTC.
- Taskbar (M035): the tray shows the time on top and the date below ("16:39:05" / "15 Dec 2026"). Clicking it
  opens a calendar flyout: large time, full date ("Tuesday, 15 December 2026"), time zone and uptime, a month
  calendar (Monday first, today highlighted, weekends tinted) with previous/next month buttons; clicking the month
  title returns to today. Esc, a click elsewhere, the Start button or opening an app closes it. Without a usable RTC
  the tray falls back to the uptime, labelled "uptime". The clock is redrawn once per displayed second.
- Commands: `date` (also `time`, `m072-info`), `timezone [OFFSET]` (also `tz`; accepts +07:00, -05:00, +0530, +7,
  UTC, UTC+8), `rtc-sync`. Boot log: `[PASS] M072 RTC read: 15 Dec 2026 16:39:05 UTC+07:00`.
- QEMU: `make run` now passes `QEMU_RTC=-rtc base=localtime` so the clock matches the host with the default UTC
  setting. Test a UTC RTC with `make run QEMU_RTC="-rtc base=utc" PSRE_TZ=+07:00`.
- Tests: new tests/m072 suite (date arithmetic checked against the C library over 200 years, CMOS decoding incl.
  12-hour/BCD/binary/bad values, offset parsing, PIT advance, midnight roll-over, hourly resync, failed resync,
  boot command line). M035 test covers the tray text, per-second refresh and the calendar flyout clicks. All 42
  suites pass (44 scripts incl. GUI launch tests).


## Build 4.9.32 — File Explorer in the style of Windows Explorer
The File Explorer was a grid of text buttons ("Up", "Prev", "Next", "Stage", "Add Q", "ClearQ"), a path textbox, a
"Select highlighted file" checkbox and a 12-row table paged with Prev/Next, limited to 64 entries per folder.
- M042 rewritten as a custom-drawn window modelled on the Windows 11 File Explorer (details view): toolbar with
  Back/Forward/Up/Refresh, breadcrumb address bar (clickable segments; typed paths incl. `C:\path`), search box,
  command bar (Open, Recover, Add to queue, Export, Clear queue, Properties; greyed when not applicable, e.g. files
  over the 128 KB RAM limit), navigation pane (This PC, drives by letter, Recovery queue (n)), "This PC" drive tiles,
  details list with folder/file icons, Windows type names and KB sizes, folders first, sortable columns, hover and
  selection highlights, scroll bar and mouse wheel, double-click, right-click context menu, keyboard navigation
  (arrows, Enter, Backspace/Alt+Up, Alt+Left/Right, F5, Ctrl+L/F4, Ctrl+F/F3, type-ahead) and a status bar with
  item counts and recovery-queue usage. Opens on the mounted drive, otherwise on This PC; double-clicking a drive
  mounts it. Up to 4,096 entries per folder (merge sort); larger folders say "first 4,096 of N".
- M006: `psre_fs_scan_volumes()` / `psre_fs_mount_scanned()` give the GUI the drive list with Windows-style letters,
  FAT32 labels (and the mounted NTFS label), ESP/Recovery flags and the mounted state.
- M035: the shell paints the explorer per window (back to front). Fixed: desktop icons reacted to clicks on a window
  covering them (on 640x480 the explorer's Back button also launched the Recovery Manager).
- Tests: m042 unit test rewritten for the new explorer (navigation, history, sorting, search, commands and limits,
  context menu, keyboard, address parsing, 5,000-file folder, focus and closed-window handling; every drawing call is
  checked to stay inside the window). The GUI launch test opens it from the real Start menu at 11 screen sizes,
  double-clicks through the real input stack and can save screenshots (`PSRE_DUMP_DIR`). All 41 suites pass.

## Build 4.9.31 — GUI fix: windows showing another window's controls
Reported: after using the File Explorer, Settings, System Information, USB Device Manager and Recovery Manager
showed the File Explorer's file table and "Queue RAM" bar on top of their own content (their buttons hidden).
The fault predates 4.9.30 (reproduced on the build before NTFS support); two causes:
- M040 controls (table, progress bar) were tied to a container *slot number*. Closing a window freed its
  container but not its controls, and the next window reused the slot, so the old controls were drawn in it and
  received its clicks. They also leaked: each File Explorer opening used two more of the 32 control slots.
  Fix: M038 gives every container a unique `generation`; M040 records it and frees controls whose container is
  gone (never drawn, never given input, slot reclaimed).
- All window controls were painted in one pass after all windows, so a background window's buttons showed through
  the window in front. Fix: M034 calls a new per-window painter right after each window, back to front; the shell
  paints each window's M038 widgets, M040 controls and terminal text there. The overlay keeps only the taskbar,
  Start menu, diagnostics and modal dialogs.
- Tests: M040 checks that a closed window's controls are not drawn, take no input and free their slots; M034 checks
  back-to-front painting (focused window last); M035 checks the shell uses the window painter. All 41 suites pass.
- Verified in QEMU: File Explorer opened/closed then each app; Recovery Manager over Settings; File Explorer over
  Recovery Manager and Terminal; File Explorer reopened six times; NTFS volume browsing unchanged.

## Build 4.9.30 — NTFS read-only support
Before: only FAT32 could be mounted (docs listed NTFS as out of scope), and only from a whole disk or an MBR primary
partition. Windows system disks (NTFS on GPT, often behind an EFI System Partition) could not be read at all.
- New M071 NTFS engine (`kernel/src/m071/ntfs.c`, `psre/m071/ntfs.h`). Read-only, no heap use, sector reads through
  a callback (so the same code runs in the kernel and in host tests). Boot sector and $MFT bootstrap with $MFTMirr
  fallback, update-sequence fixups (torn-write detection), runlists, $ATTRIBUTE_LIST (fragmented files, large
  directories, names in extension records), B+ tree directory walk ($INDEX_ROOT/$INDEX_ALLOCATION, loop- and
  depth-limited), resident/non-resident/sparse data, LZNT1-compressed files, initialized-size handling, long names
  (shown as ASCII, '?' for other characters) and DOS 8.3 aliases. Metafiles and DOS-only names are hidden. EFS-encrypted
  and Windows CompactOS (WOF) files are refused with a clear message instead of returning wrong data. A dirty
  volume (Windows Fast Startup/hibernation) mounts with a warning.
- New M071 partition scanner (`kernel/src/m071/volumes.c`): whole disk, MBR primary, MBR logical (EBR chain) and GPT,
  recognised by boot-sector content (hidden/recovery NTFS partitions included). Marks EFI System and Windows Recovery
  partitions; the default mount is the largest other volume (so C: wins over "System Reserved" and the ESP).
- M006/M007/M008: `mount`, `usb-mount`, `cd`, `ls`, `pwd`, `cat`, `stat`, `crc32`, `recover` and `queue-add` work on
  NTFS as well as FAT32 (paths with long names and spaces). New `volumes` and `mount N` commands; `info` shows NTFS
  details. Mounting resets the working directory. `PSRE_FS_NAME_MAX` 13 -> 64 (File Explorer shows long names).
  USB mount messages no longer print a literal "\n".
- M005: the boot storage report lists NTFS volumes (and GPT/logical FAT32 volumes) and counts `NTFS=`.
- GUI: Recovery Manager and File Explorer texts no longer say FAT32-only (test m042 updated for the new message).
- Tests: `make test-m071` (about 20 s, needs only cc + gzip). NTFS images built by `tools/make_ntfs_test_images.sh`
  (mkntfs + ntfs-3g) are committed with a manifest of every file's size and CRC32: the engine must reproduce all
  3,020 + 615 entries on 4 KiB- and 64 KiB-cluster volumes (3,000-file directory, 900-extent file with
  $ATTRIBUTE_LIST, sparse, LZNT1, Unicode/long/DOS names). Targeted checks, corruption fuzzing under ASan/UBSan
  (60 rounds in the suite; 2,000 + 1,000 rounds run during development found and fixed two undefined shifts), and an
  integration test of the real shell layer on GPT, MBR+EBR and USB disks. All 41 host test suites pass.
- Verified in QEMU: SATA GPT (Recovery + ESP + C:), IDE MBR with a logical NTFS partition, File Explorer browsing NTFS;
  CRC32 and SHA-256 results match the host.

## Build 4.9.29 — SATA (AHCI) disk support
Before: only legacy IDE (ATA PIO, ports 0x1F0/0x170) was implemented. On modern PCs, and on QEMU `-M q35`, SATA disks
sit behind an AHCI controller, so PSRE saw the "SATA controller" in the PCI list but reported 0 disks.
- New M070 (`kernel/src/m070/ahci.c`): polled, read-only AHCI driver. Finds class 01h/06h/prog-if 01h controllers,
  maps ABAR (BAR5) uncached, takes BIOS/OS ownership hand-off, sets GHC.AE, spins up ports (staggered spin-up), and
  IDENTIFYs every linked port with an ATA signature. ATAPI (CD/DVD) and port multipliers are skipped. Reads use
  READ DMA EXT (48-bit LBA, so disks and partitions beyond 128 GiB work) through a per-port bounce buffer below 4 GiB.
  No write command is ever sent to a disk. Disks with non-512-byte logical sectors (4Kn) are reported and skipped.
- M005: SATA disks are registered in storage slots 4..7 behind the same `psre_ata_read_sector()` API
  (`PSRE_STORAGE_MAX_DEVICES` 4 -> 8, new `transport`/`backend_index` fields), so boot probing, `mount`, `ls`, `cat`
  and the GUI use them unchanged. The IDE path is unchanged (still 28-bit LBA).
- M006: new `sata-info` console command (AHCI controllers, ports, disks, read counters).
- Makefile: `QEMU_SATA_DISK=` attaches a disk on an AHCI controller for `make run`; compiler now emits header
  dependencies (`-MMD -MP`), so editing a header rebuilds every object that includes it (stale objects previously
  kept the old `psre_ata_device_t` layout).
- Verified in QEMU: q35 ICH9 AHCI and i440fx + `-device ahci`; FAT32 at LBA 0, two SATA disks, CD-ROM on the same
  controller, no disk, IDE regression on `-M pc`, and a 200 GiB disk with the FAT32 partition at LBA 314572800
  (`mount`/`ls`/`cat` all read correctly). All 40 host test suites still pass.

## Unreleased — File Explorer UI: tidy text and responsive to the screen size
Symptoms (QEMU, 1024x768): the window body text ("PSRE FILE EXPLORER / FAT32 read-only browser ...") showed through the widgets,
"Refresh" was clipped, a stray "NAME" row sat under the table header, header captions did not line up with the columns, the status
message was cut off, the progress bar spilled out of its box, and nothing adapted to the screen.
- M035: the File Explorer window carries no body text; its size comes from `psre_m042_preferred_window_size()`.
- M042: layout computed from the real client area (tiers for margin/spacing/button height; six action buttons in one row or two;
  checkbox beside a 190x34 progress box; status label two lines tall). The table shows 6/8/10/12 rows by screen height and pages by that
  many rows (`page_rows`). Window ~55% of the screen width (560..960px). `psre_m042_relayout()` re-flows after a resize.
  The stray "NAME" row is gone, and the status line is no longer cut after "Directory loaded:" (an off-by-one in the message builder).
- M040: `psre_m040_set_table_header()` / `psre_m040_set_table_columns()` (headers aligned with the columns, name column 55%) and
  `psre_m040_set_geometry()` / `psre_m040_get_geometry()`. Tables that do not use them look exactly as before.
- Tests: `tests/m042/test_gui_launch.c` (11 resolutions + unmounted), extended `test_file_explorer.c` and `tests/m040`.
- Example windows: 640x480 -> 560x310 (6 rows), 1024x768 -> 563x382 (10 rows), 1920x1080 -> 960x462 (12 rows).

## Unreleased — fix: garbled/overlapping text in the Recovery Manager window
Symptom: "RECOVERY MANAGER / RAM workspace: M008 / Multi-file queue: M009 / queue-add PATH ..." showed through behind the path
box, the two labels and between the button rows.
Cause: the window carried that body text; M034 paints it under the widgets and M038 labels/buttons are transparent.
- M035: the Recovery Manager window text is now empty (M041 owns the whole body).
- M041: buttons are at least 170px wide (longest caption "Workspace Manifest"/"Pause / Resume Job" = 161px) and the window is
  at least 560px wide when the screen allows, so captions keep padding.
- Tests: `tests/m041/test_gui_launch.c` asserts the window has no body text (fails on the old code).
- Note: the serial CLI hints that used to be in that text (`recover PATH`, `queue-add PATH`, `queue-export`) are in the serial
  console `help`.

## Unreleased — Recovery Manager GUI scales with the screen size
Before: a fixed 520x340 window with pixel-hardcoded buttons (fine in a 640x480 VM, tiny on a 1920x1080 physical PC).
- M038: `psre_m038_get_client_size()` / `psre_m038_client_size_for_window()` expose the client-area size.
- M041: layout is computed from the real client area (margin/gap/button height by size tier, 2-4 button columns each >=150px
  wide, extra columns when the window is short). `psre_m041_preferred_window_size()` picks ~55% of the screen width
  (520..960px) and exactly the height the layout needs, capped to the space above the taskbar; `psre_m041_relayout()` re-flows
  all widgets after a window resize. Example: 640x480 -> 520x272, 1366x768 -> 751x340, 1920x1080 -> 960x392.
- M035: the shell sizes the window with `psre_m041_preferred_window_size()` instead of constants.
- The 8x8 bitmap font has a fixed advance, so text does not grow; buttons, spacing and the window do.
- Tests: `tests/m041` checks widgets stay inside the client area and never overlap, relayout after resize, and the real
  PSRE-menu -> window flow at 11 resolutions (640x480 .. 2560x1440).

## Unreleased — fix: "PSRE Recovery Manager" in the PSRE menu opened nothing
Symptom: choosing Recovery Manager from the PSRE Start menu did nothing (no window, menu stayed open). The menu/click
handlers were fine; every other app opened.
Cause: M041 places 13 buttons down to y=290, but the 300px Recovery Manager window has only 274px of client area. M038 rejects
widgets outside the client area, so `psre_m041_initialize()` returned false and `psre_m035_launch_app()` silently stopped the
app and destroyed its window. The existing M035 test stubbed `psre_m041_initialize()` to always succeed, hiding this.
- M035: Recovery Manager window is 340px tall (clamped to the screen); launch failures of Recovery Manager/File Explorer are
  now logged to serial.
- M041: the optional Pause/Resume and Retry buttons are skipped (not fatal) if a small window cannot fit them.
- Tests: `tests/m041/test_gui_launch.c` drives the real input->shell->app stack (PSRE click, first menu row, button click) at
  five resolutions; it fails on the old code. Run by `make test-m041`.

## Unreleased — fix: clicking the PSRE (Start) button showed nothing
Symptom: a click on the PSRE button in the taskbar did not open the Start menu (the handler existed in M035).
Cause: `psre_m049_poll()` ran `psre_m030_poll()`, which already delivers every event to M034 and M035 through their M030
subscriptions, and then drained the M030 FIFO and called `psre_m035_handle_event()` on each event a second time. One click
toggled the menu open and straight back closed; keyboard events (menu navigation) were handled twice as well.
- M049: the FIFO is still drained (it must not fill up) but events are no longer re-dispatched to the shell.
- Tests: `tests/m049/test_poll_dispatch.c` (real M030/M034/M035 + `psre_m049_poll`, scripted HID source) fails on the old
  code and passes now; run by `make test-m049`.

## Build 4.9.28 — fix: every USB device failed at "address device" on a real PC (Intel 8086:8C31)
Evidence (photo of the diagnostics panel): xHCI running, devices seen on ports 1/3/5/7 (two LS, two HS), all four
`FAIL address device`; keyboard and mouse never came up.
Cause: control transfers that carry data (GET_DESCRIPTOR right after Address Device) were queued with the CHAIN bit set
on the Setup TRB (a reserved bit) and on the Data TRB (which chains the Status TRB into the data stage). QEMU ignores
it; a real xHCI answers TRB Error, so every enumeration died at the first descriptor read.
- M018: no CHAIN on Setup/Data TRBs (`control_in_raw`, `control_out`); EP0 ring Link TRB now points to the ring start.
- M012/M015: scratchpad count decoded with Hi/Lo swapped (`Max = Hi[25:21]<<5 | Lo[31:27]`): this controller needs 16
  buffers, 512 were provided; controllers with Hi != 0 got too few. New `psre_m012_scratchpad_count()`.
- M049/M067: the panel now shows why a port failed: stage (Address Device command / descriptor read) and the xHCI
  completion code with its name (TRB error, USB transaction error, parameter error ...).
- M025: PS/2 polling stops once USB keyboard and mouse are both active (PS/2 port reads trap into BIOS emulation on some PCs).
- Tests: tests/m062 simulator now rejects what a real controller rejects (reserved/chain bits, directions, malformed
  Address Device / Evaluate Context contexts) and fails on the old code at the first HS device; tests/m059 validates
  every Configure Endpoint context and Normal TRB; tests/m069 (scratchpad decode); tests/m067, m064.

## Build 4.9.27 — taskbar clock keeps running without input
Symptom: the clock in the bottom-right corner advanced only while the mouse moved and froze when it stood still.
Cause: the desktop is only redrawn in response to input events; the clock was drawn as part of that redraw, so with no
events there was no redraw.
- M035 `psre_m035_refresh_clock()`: redraws when the second shown on the clock has changed (one cheap compare otherwise).
- M050 `clock_task` calls it every 100 ms, so the clock updates once per second whether or not there is any input.
- Tests: tests/m035 (only redraws on a new second, once), tests/m066 (real pixels of the clock change with no input).

## Build 4.9.26 — PS/2 keyboard and mouse fallback (M068)
- New polled i8042 driver: keyboard (scan set 1, modifiers, caps lock, typematic repeat, E0 keys, Pause) and mouse
  (3-byte, IntelliMouse 4-byte wheel, resync). Used when the USB keyboard/mouse is missing: laptops with an internal
  keyboard/touchpad, desktops with PS/2 ports. Events go through M025 (`psre_m025_inject_key/mouse`).
- M049 probes PS/2 at boot when USB did not provide both devices; a PC with only PS/2 input now reaches the desktop
  with working input.
- Test: `make test-m068` (fake i8042), PS/2-only scenario in tests/m064.

## Build 4.9.25 — on-screen USB/input diagnostics (M067)
- Panel on the desktop that opens by itself while the keyboard or mouse is missing or the mouse never reported:
  controller id/state, ports with a device, per-port result (speed, VID:PID, OK / FAIL stage, tries), keyboard/mouse
  (USB and PS/2), report counters, endpoint statistics and a hint. F12 toggles, Esc or a click on the title closes.
  PCs normally have no serial port, so this is how a failure can be read off the screen.
- Test: `make test-m067`; desktop integration test (M066) checks that the panel opens when there is no input.

## Build 4.9.24 — enumeration hardening for real hardware
- M015: Intel 7/8-series xHCI (Panther Point 1E31, Lynx Point 8C31, Lynx Point-LP 9C31): USB ports are routed from
  EHCI to xHCI (vendor registers 0xD0-0xDC, as Linux does); without it no device is visible.
- M049: USB reset recovery delay; each connected port gets two attempts with a 100 ms pause and is retried by later
  rescans up to four times (low-speed devices often fail the first transaction); empty ports are no longer reset.
- M049 records the result of every port (`psre_m049_get_port_info`).
- Test: extended tests/m064 (flaky device succeeds on a later try, hopeless device stops after four tries).

## Build 4.9.23 — fix: keyboard and mouse dead after the 3D desktop
Symptom: boot log showed `[M035] GUI shell initialized.` followed by `[M049] GUI initialization failed; serial
recovery retained.` and `[M055] No active USB input source`; keyboard and mouse were detected and active but never polled.
Cause: `psre_m035_initialize()` ended with `return psre_m035_render();` and since 4.9.20 the render result was the
`&&`-chain of every drawing primitive. One primitive reported "nothing drawn" (zero-height bars in the 22 px
taskbar monitor glyph), so GUI init counted as failed and M049 discarded the working USB input.
- M035: initialization no longer depends on the first render's result; glyph bars are at least 1 px; empty fills OK.
- M034: `psre_m034_render()` returns true while the framebuffer is available; clipped/empty primitives are counted in
  `draw_warnings` instead of failing the desktop.
- M062: `psre_m062_fill` (empty rectangle = success).
- Test: `make test-m066` runs the real GUI stack at six resolutions under AddressSanitizer/UBSan and checks that GUI
  initialization succeeds (fails on the old code); unit checks added to tests/m034 and tests/m035.

## Build 4.9.22 — 3D windows, widgets and controls
- M034: windows drawn with a soft drop shadow, rounded top corners, gradient glass title bar with gloss,
  glossy red close button, recessed body and a text shadow on the title. Focused and unfocused windows differ.
- M034: new arrow pointer with outline and shadow (M062 sprite); no full-screen clear (the wallpaper covers it).
- M037/M038: buttons are raised 3D pills (normal / hover / pressed / disabled), text fields and checkboxes are recessed.
- M040: recessed group frames and fields, gradient list selection, glossy progress bar, slider with a shaded 3D knob.
- M061: terminal scroll bar with raised thumb, 3D arrow buttons, grip lines and a recessed track.

## Build 4.9.21 — 3D desktop, icons, taskbar and Start menu
- M035: glossy rounded icon tiles with soft shadows and new glyphs (document, monitor, USB drive, terminal,
  gear, folder); labels with a drop shadow, centred under the tile.
- M035: frosted-glass taskbar (translucent, with highlight line and shadow), raised Start button that looks pressed
  while the menu is open, glossy quick-launch tiles, clock in a recessed tray.
- M035: Start menu with shadow, gradient panel, per-item icons and a glossy selection pill.

## Build 4.9.20 — modern wallpaper and 3D drawing foundation
- M031: `psre_m031_blend_rect` (alpha blending) and an off-screen wallpaper layer (`layer_begin/end/blit`).
- M062 UI 3D theme: gradients, anti-aliased rounded corners, translucent glass/gloss, soft shadows, bevels,
  raised buttons, recessed fields, glossy tiles, shaded orbs, text controls.
- Modern aurora wallpaper (teal / violet / blue / pink glows, vignette, ordered dithering) generated once
  (~16 ms) and cached; each frame it is one 3 MB copy (~0.25 ms). Falls back to a vertical gradient if memory is short.
- Tests: `make test-m065`, extended tests/m060.

## Build 4.9.19 — USB hot-plug
- M049 `psre_m049_rescan()`: every 2 s (M050 task) and on demand (`usb-rescan`, also from the GUI terminal) new
  root-port connections are enumerated. A wireless receiver plugged in after boot now works, also when the
  desktop was started without any input device (M030 `psre_m030_attach_source`).
- Each connection is examined once (non-HID devices are not retried); unplugging drops the device's endpoints
  (`psre_m025_remove_slot`, `psre_m022_remove_slot`) and frees the slot (`psre_m017_disable_slot`).
- Boot log is never drawn over a running desktop during a rescan.
- Event ring: code that waits for its own event (M017/M018) forwards foreign Transfer Events to M022
  (`psre_m015_set_transfer_event_sink`); previously a keyboard/mouse report seen during enumeration was lost and
  the endpoint stayed stuck.
- Boot screen shows "USB keyboard/mouse detected / not found".

## Build 4.9.18 — wireless receiver HID support
- M021: one unusable HID interface (vendor/HID++ ...) no longer fails the whole device; it is skipped.
  Boot-class interfaces with an unreadable report descriptor fall back to the boot protocol.
- M021/M028: report descriptors up to 1024 bytes (was 512).
- M021: Mouse/Keyboard collection detection is scoped to the collection; a consumer/vendor collection in the
  same interface is no longer mistaken for a mouse.
- M028: a mouse inside a multi-function interface (mouse + consumer/keyboard report IDs) is accepted; reports of
  other report IDs are ignored instead of counted as malformed; only mouse reports must fit the endpoint packet
  size; SET_PROTOCOL STALL is tolerated.
- M028 bug fix: X, Y and Wheel declared in one Input item were all mapped to consecutive usages, so the scroll
  wheel (0x38) became Z (0x32) and was never reported. Each element now has its own usage.
- Test: `make test-m063`.

## Build 4.9.17 — real-hardware endpoint robustness
- M022: xHCI Interval field for Low/Full-speed endpoints is now floor(log2(bInterval*8)) clamped to 3..10 (old
  formula produced 2 for bInterval=1, invalid on real xHCI).
- M022: an error completion (stall, USB transaction error ...) halts the endpoint; it is now recovered with
  Reset Endpoint + Set TR Dequeue Pointer instead of staying silent.
- M018: same recovery for EP0, so one unsupported control request cannot break enumeration.

## Build 4.9.16 — Low/Full-speed enumeration (wireless dongles)
- M018: initial EP0 max packet size LS=8, FS=64, HS=64, SS=512 (all non-HS devices were assumed 8, so Full-speed
  devices with a larger EP0 failed with Babble errors).
- M018: for LS/FS the device descriptor is read in two steps (8 bytes, Evaluate Context with the real EP0 max
  packet size, then 18 bytes).
- Test: `make test-m062` (simulated xHC that reproduces the babble error).

## Build 4.9.15 — terminal scroll bar
- M061: real scroll bar on the right edge of the terminal: up/down arrow buttons, draggable thumb sized to the
  visible fraction of the 256-line history, click on the track to page up/down. Mouse wheel, PgUp/PgDn unchanged.
- Scroll range is exact (cannot scroll past the oldest line), typing returns to the bottom.
- `psre_m061_get_scrollbar()` exposes the geometry (used by tests).

## Build 4.9.14 — larger desktop text
- M033: UI "large" mode. Every PSRE_M033_FONT_8X8 request is drawn with the 8x16 glyphs cropped to 13 rows
  (capital letters ~9 px instead of ~6 px). Character advance is unchanged, so horizontal layouts keep working.
  Line pitch 14 px (old 8 px lines overlapped).
- M035 enables it when the desktop starts; `m033-font [normal|large]` switches at runtime (also from the GUI terminal).
- Terminal uses 15 px rows in large mode (10 px in normal).
- Fixed clipped text: desktop icon labels (e.g. "Termina") are now centered and fully shown; taskbar clock
  no longer loses its last digit; Settings/USB/System windows anchor their controls below the taller body text.

## Build 4.9.13 — GUI terminal (M061)
- New desktop app "PSRE Terminal": Start menu entry, desktop icon, taskbar quick-launch, Ctrl+Alt+T and CLI `m061-open`.
- Runs every command of the recovery shell: `psre_m006_execute()` split out of the serial loop; its output is
  captured with the new `serial_set_sink()` tap and shown in the window (still mirrored to serial).
- Line editing (Left/Right/Home/End/Del/Backspace), history (Up/Down), scrollback (PgUp/PgDn, mouse wheel,
  256 lines), Ctrl+C / Ctrl+L, builtins `cls`, `exit`, `force CMD`.
- Commands that would break the running desktop (USB/input re-init, input polls, m050-pause) are blocked unless
  prefixed with `force`.
- Test: `make test-m061`.

## Build 4.9.12 — overlay painter (taskbar/widgets persist)
- M034 `psre_m034_set_overlay_painter()`: called on every render after windows, before the pointer.
- M035 draws application controls, then taskbar and Start menu through it. Previously input events re-rendered
  only the windows, so taskbar/widgets/app content disappeared after the first mouse move.
- Start menu now has 6 entries.

## Build 4.9.11 — smooth mouse
- M025: HID polling never blocks (timeout 0); events come from the xHCI event ring.
- M025: up to 16 queued mouse reports drained per poll; consecutive relative moves coalesced into one event
  (one desktop render per batch instead of per report).

## Build 4.9.10 — flicker-free desktop (double buffering)
- M031: off-screen back buffer (PMM contiguous pages via HHDM); `psre_m031_enable_backbuffer/present`.
  Drawing no longer touches the visible framebuffer; present copies only dirty rows once per main-loop pass.
- M031: `fill_rect` rewritten (direct 32-bit row fill) instead of per-pixel put_pixel (full-screen clear was slow
  and visibly flashed).
- main.c: enable back buffer at desktop handoff; present after `psre_m050_run_once()`.
- Test: `make test-m060`.

## Build 4.9.9 — multi-device USB HID
- M018/M020 re-enumerate per device (previously one attempt per xHCI init).
- M022 endpoints keyed by (slot, address); new `psre_m022_interrupt_in_slot`. Fixes keyboard/mouse both using 0x81.
- M025 `psre_m025_add_device()`; M049 scans all ports until keyboard and mouse are active.
- Slot Context "Context Entries" raised to the new endpoint DCI.
- `make run` adds qemu-xhci + usb-kbd + usb-mouse (`QEMU_USB=` to override).
- Version centralised in `kernel/include/psre/version.h`; banner prints version and tag.

## Build 4.9.8 — USB input fix
- `M049_AUTOSTART` default 0 -> 1 (USB input was never started).
- M022: interrupt TRB stays armed after idle timeout (endpoint no longer wedges), Short Packet (cc 13) accepted,
  transfer ring wraps via Link TRB, events routed per endpoint.
- M049 tries the next port if a device is not HID. Removed duplicate `psre_m058_initialize()` call.

## Build 4.9.7 — M058
- Added read-only xHCI/HID/input audit.
- Clarified M022 Endpoint Context CErr and Interrupt-IN field encoding.
- Preserved the existing Desktop boot, framebuffer handoff, and M050 event loop.
