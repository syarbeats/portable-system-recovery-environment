# M062 3D desktop theme

Everything on the desktop is drawn with the helpers in `kernel/include/psre/m062/ui3d.h`.

| Helper | Effect |
|---|---|
| `psre_m062_draw_background` | aurora wallpaper (cached layer, one 3 MB copy per frame) |
| `psre_m062_tile` | glossy rounded icon tile with soft shadow |
| `psre_m062_button[_text]` | raised pill (normal/hover/pressed/disabled), label shadow |
| `psre_m062_inset`, `_textfield`, `_checkbox`, `_progress` | recessed fields and controls |
| `psre_m062_shadow`, `_round_shadow` | soft drop shadows (only the visible part is painted) |
| `psre_m062_round_gradient`, `_round_blend` | anti-aliased rounded shapes, glass/gloss overlays |
| `psre_m062_orb` | shaded sphere (slider knob) |
| `psre_m062_draw_cursor` | arrow pointer with outline and shadow |

The look can be tuned in three places: wallpaper colours in `generate_wallpaper()` (the `def[]` glow table),
icon colours in `kind_color()` (M035) and window colours in `draw_window_3d()` (M034).
Text size is independent: `m033-font normal|large`.

Cost (native -O2, 1024x768, two windows open): about 2 ms per full redraw; the wallpaper is generated once (~16 ms).
