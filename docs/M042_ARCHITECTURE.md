# M042 — Architecture (File Explorer, Windows Explorer style)

Since build 4.9.32 the File Explorer looks and works like the Windows 11 File Explorer in details view. It is
custom drawn (like the M061 terminal) instead of being assembled from M038/M040 widgets, which could not show
icons, a navigation pane, a scrollable list of thousands of items, hover and selection highlights or a status bar.

## Window

| Area | Contents |
|---|---|
| Toolbar | Back, Forward, Up, Refresh; address bar with breadcrumbs (This PC > Local Disk (C:) > folder); search box |
| Command bar | Open, Recover (copy to RAM, M043), Add to queue (M009), Export, Clear queue, Properties - greyed when they do not apply (for example files over the 128 KB RAM limit) |
| Navigation pane | This PC, the drives (FAT32/NTFS volumes, letters C:, D:, ...), Recovery queue (n) |
| Content | Details view (Name / Type / Size, folders first, sortable) or "This PC" drive tiles; scroll bar |
| Status bar | "N items", selection size, the last message; recovery-queue usage on the right |

Small windows drop the search box, then the command labels (icons only), then the navigation pane and the Type
column. The window opens at about 80% of the screen width (640..1180 px) and 78% of the height above the taskbar.

## Data paths

* Folders: `M042 -> psre_m007_read_dir() -> M006 FAT32 or M071 NTFS -> M005 ATA / M070 AHCI / M047 USB`.
  Up to 4,096 entries per folder are kept (sorted with a merge sort); larger folders show the first 4,096 and say so.
* Drives: `M042 -> psre_fs_scan_volumes() / psre_fs_mount_scanned() -> M071 partition scanner` (GPT, MBR, logical
  partitions, whole disk). Opening a drive mounts it read-only.
* Queue: `M042 -> M009 queue info/entries/add/export/clear`. Recover: `M042 -> M043 staging job`.

## Rendering and input

* The shell's per-window painter (M035, back to front) calls `psre_m042_render_window()`, so the explorer is drawn
  in stacking order and windows in front cover it correctly.
* `psre_m042_handle_event()` receives every input event from the shell; it acts only while the explorer window has
  the focus, and only on clicks inside its client area. It requests a redraw when something changed.
* The explorer remembers its container's generation (M038) and stops drawing and handling input once its window
  has closed, even if the container slot is reused.
* Hover highlights are computed while drawing from the current pointer position, so they never lag behind.

## Interaction

Mouse: click selects, double-click (500 ms) opens, right-click opens a context menu, wheel scrolls three rows,
the scroll bar can be dragged or clicked (page), column headers sort (click again to reverse), breadcrumb segments
navigate, a click on the empty part of the address bar edits the path.

Keyboard: arrows, Home, End, Page Up/Down select; Enter opens; Backspace or Alt+Up goes up (and selects the folder
you came from); Alt+Left/Right go back and forward; F5 refreshes; Ctrl+L, Alt+D or F4 edit the address
(`This PC`, `Recovery queue`, `/path`, `C:\path` or `C:/path`); Ctrl+F or F3 search; Esc cancels; a letter jumps to
the next item starting with it.

All file access stays read-only: Recover and Add to queue copy file data into RAM only.
