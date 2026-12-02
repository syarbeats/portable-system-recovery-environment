# Build 4.9.23 — input fix after the 3D desktop
Root cause: GUI init returned the render result; one primitive that had nothing to draw made it false, so M049
reported 'GUI initialization failed' and dropped the (working) USB keyboard/mouse.
Fixes: init independent of render, render succeeds while the framebuffer exists (draw_warnings counter),
no zero-height glyph bars, psre_m062_fill helper. Tests: tests/m066 (ASan, 6 resolutions), tests/m034, tests/m035.
