#!/usr/bin/env bash
# Regenerates every converted font into OUT (default: saturn-base/fonts).
# Needs python3 with Pillow. alagard_16x16 does not reproduce byte-for-byte
# under current Pillow/FreeType, so it is only written when ALAGARD=1.
set -euo pipefail
BASE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${1:-$BASE/fonts}"
S="$BASE/scripts"
SRC="$BASE/fonts/source"
mkdir -p "$OUT"

python3 "$S/bdf_to_c.py" "$SRC/bdf/spleen-5x8.bdf" --name spleen_5x8 --cell 8x8 --advance 5 \
    --license BSD-2-Clause --author "Frederic Cambus" --output "$OUT"
python3 "$S/bdf_to_c.py" "$SRC/bdf/spleen-8x16.bdf" --name spleen_8x16 --cell 8x16 \
    --license BSD-2-Clause --author "Frederic Cambus" --output "$OUT"
python3 "$S/buch_extract.py" "$SRC/png/buch_fonts.png" "$OUT"
for f in geebeeyay-8x8:geebeeyay_8x8:8x8 bubblemad_8x8:bubblemad_8x8:8x8 kromasky_16x16:kromasky_16x16:16x16; do
    IFS=: read -r src name cell <<<"$f"
    python3 "$S/png_to_c.py" "$SRC/png/zingot/$src.png" --name "$name" --cell "$cell" --layout strip \
        --license "CC-BY 4.0" --author "ZiNGOT / Zingot Games" --output "$OUT"
done
if [ "${ALAGARD:-0}" = 1 ]; then
    python3 "$S/ttf_to_c.py" "$SRC/ttf/alagard_by_pix3m-d6awiwp.ttf" --name alagard_16x16 --cell 16x16 \
        --size 14 --advance 8 --license "CC-BY 3.0" --author "Hewett Tsoi / PIX3M" --output "$OUT"
fi
