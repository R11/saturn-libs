# saturn-base

Shared foundation used by every other lib in this repo:

- **`saturn_result_t`** — common return type. Zero is success, negatives
  are documented errors.
- **`saturn_font_8x8`** — a 95-glyph (ASCII 32..126) 1bpp font plus a
  4bpp converter the saturn-vdp2 NBG0 path consumes at boot. The lobby's
  web frontend gets the same bytes through `lobby_font_dump`.
- **Fonts** — a 1bpp font descriptor (`saturn_font_desc_t`, any cell up
  to 32x32 px, width a multiple of 8), a registry that lays fonts out in a
  4bpp texture area, 1bpp -> 4bpp conversion, and ten shipped fonts. The
  VDP1 text path in saturn-vdp1 draws with them.
- **`sgl_defs.h`** — minimal SGL declarations for the SGL shells.

## Public API

| Header                     | What it provides                                   |
|----------------------------|----------------------------------------------------|
| `saturn_base/result.h`     | `saturn_result_t`, `SATURN_OK`, `SATURN_ERR_*`     |
| `saturn_base/font_8x8.h`   | the 8x8 font, 1bpp -> 4bpp helpers, `saturn_font_lobby_8x8` |
| `saturn_base/font.h`       | descriptor, registry, conversion, `saturn_font_text_width` |
| `saturn_base/fonts.h`      | the shipped fonts; `saturn_font_default`           |
| `sgl_defs.h`               | minimal SGL declarations and constants             |

## Fonts

| Descriptor                     | Cell  | Advance | Licence    | Notes |
|--------------------------------|-------|---------|------------|-------|
| `saturn_font_builtin_8x8`      | 8x8   | 8       | MIT        | default; real lowercase |
| `saturn_font_spleen_5x8`       | 8x8   | 5       | BSD-2-Clause | |
| `saturn_font_spleen_8x16`      | 8x16  | 8       | BSD-2-Clause | |
| `saturn_font_alagard_16x16`    | 16x16 | 8       | CC-BY 3.0  | |
| `saturn_font_buch_4x6`         | 8x8   | 4       | CC0        | uppercase only |
| `saturn_font_buch_8x12`        | 8x12  | 9       | CC0        | |
| `saturn_font_buch_16x24`       | 16x24 | 16      | CC0        | uppercase only |
| `saturn_font_geebeeyay_8x8`    | 8x8   | 8       | CC-BY 4.0  | partial ASCII |
| `saturn_font_bubblemad_8x8`    | 8x8   | 8       | CC-BY 4.0  | partial ASCII |
| `saturn_font_kromasky_16x16`   | 16x16 | 16      | CC-BY 4.0  | partial ASCII |

Credits and licences: `fonts/CREDITS`, `fonts/source/bdf/LICENSE.spleen`,
`fonts/source/png/zingot/license.txt`. A program that ships a CC-BY font
must carry its attribution.

Each font is one file, `fonts/font_<name>.c`; compile only the ones you
use. Sources are under `fonts/source/`; `scripts/regen_fonts.sh [outdir]`
regenerates them (Python 3 + Pillow) and `make check-fonts` diffs the
result against `fonts/`. New fonts: `scripts/bdf_to_c.py`, `png_to_c.py`
or `ttf_to_c.py`, then add an `extern` to `fonts.h`.

## Integration

```make
LIB_BASE = /path/to/saturn-libs/saturn-base
CCFLAGS += -I$(LIB_BASE)/include
SRCS    += $(LIB_BASE)/font.c $(LIB_BASE)/fonts/font_builtin_8x8.c
```

## Build / test

```sh
make test          # host tests
make test-tap
make check-fonts   # needs Pillow
make clean
```

## Layer

L1. Imports nothing else. Every other lib in this repo depends on it.
