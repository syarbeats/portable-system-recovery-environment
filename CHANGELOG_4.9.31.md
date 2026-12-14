# Build 4.9.31 — GUI window drawing fix
Closed windows no longer leave their table/progress controls drawn inside the next window (M038 container
generation + M040 orphan cleanup, which also stops a control-slot leak), and each window's controls are painted
right after that window, back to front, so background controls never show through (M034 window painter, M035).
See CHANGELOG.md.
