# Build 4.9.27 — live taskbar clock
The desktop was only redrawn on input events, so the clock froze while the mouse stood still.
M035 psre_m035_refresh_clock() + M050 clock_task (every 100 ms) redraw when the displayed second changes.
Tests: tests/m035, tests/m066.
