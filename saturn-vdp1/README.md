# saturn-vdp1

VDP1 through a per-frame list of prims: filled coloured rectangles and
single-colour 4bpp glyph sprites. Text is drawn as glyph sprites at exact
pixel positions in any saturn-base font. The platform installs a PAL that
turns the list into VDP1 commands; apps never touch SGL or VDP1 registers.

## Public API

| Header                    | What it provides                                     |
|---------------------------|------------------------------------------------------|
| `saturn_vdp1.h`           | colour helper, quads, glyph sprites, upload, frame loop |
| `saturn_vdp1/text.h`      | `font_add`, `font_select`, `draw_text`, `text_width` |
| `saturn_vdp1/pal.h`       | `saturn_vdp1_pal_t` install hook                     |
| `saturn_vdp1/hw.h`        | VDP1 command encoding and table writer (portable)    |
| `saturn_vdp1/saturn.h`    | Saturn backend for SGL programs                      |
| `saturn_vdp1/regs.h`      | Saturn backend for programs without SGL              |
| `saturn_vdp1/host.h`      | host model: same command table, rasterised to RGB555 |

Frame: `begin_frame` -> any mix of `submit_quad`, `submit_glyph`,
`draw_text` -> `end_frame`. Draw order is submission order. Per frame:
`SATURN_VDP1_MAX_PRIMS` (1024) prims, `SATURN_VDP1_MAX_COLORS` (16)
distinct glyph colours; beyond either, `SATURN_ERR_NO_SPACE`.

## Backends

| Backend | Sources | Command slots | Texture area |
|---------|---------|---------------|--------------|
| SGL (`saturn_vdp1_register_saturn_pal`) | `core/saturn_vdp1_core.c`, `saturn/saturn_vdp1_saturn.c`, plus `core/saturn_vdp1_text.c` for text | 4..259 after SGL's own (255 prims) | from 0x10200 |
| No SGL (`saturn_vdp1_register_regs_pal`) | `core/*.c`, `saturn/saturn_vdp1_regs.c` | 2..1026 (whole list) | from 0x10200 |
| Host (`saturn_vdp1_host_install`) | `core/*.c`, `host/saturn_vdp1_host.c` | as No SGL | as No SGL |

The text path needs saturn-base's `font.c` and the font files you use.

The no-SGL backend expects the program to have set VDP1 to draw at every
frame change (PTMR = 2, FBCR = 0) and VDP2 SPCTL to sprite colour mode
"palette or RGB by MSB" (0x0020). Add fonts after any VRAM clear. Its
rectangles end at x + w - 1; the SGL backend's end at x + w.

## Example (no SGL)

```c
#include <saturn_vdp1.h>
#include <saturn_vdp1/regs.h>
#include <saturn_vdp1/text.h>
#include <saturn_base/fonts.h>

saturn_vdp1_register_regs_pal();
saturn_vdp1_init(320, 224);
saturn_vdp1_font_add(&saturn_font_default);      /* index 0, active */
saturn_vdp1_font_add(&saturn_font_spleen_8x16);  /* index 1 */

for (;;) {
    wait_vblank();
    saturn_vdp1_begin_frame();
    saturn_vdp1_submit_quad(0, 0, 320, 12, saturn_vdp1_rgb(0, 0, 96));
    saturn_vdp1_draw_text(3, 2, "Satiator menu", saturn_vdp1_rgb(255, 255, 255));
    saturn_vdp1_end_frame();
}
```

## Build / test

```sh
make test
make test-tap
make clean
```

## Layer

L1 Saturn-specific. Depends on `saturn-base`. Only the SGL backend uses
SGL; the core, the no-SGL backend and the host model do not.
