#!/usr/bin/env python3
"""
bdf_to_c.py - Convert BDF font files to Saturn 1bpp C arrays.

Extracts ASCII 32-126 (95 printable chars) from a BDF file and
produces fonts/font_<name>.c holding the 1bpp array and its descriptor.

Usage:
  python3 bdf_to_c.py fonts/source/bdf/spleen-5x8.bdf \
      --name spleen_5x8 --cell 8x8 --advance 5 \
      --license "BSD-2-Clause" --author "Frederic Cambus" \
      --output fonts/
"""

import argparse
import os
import re
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fontc import write_font_c  # noqa: E402


def parse_bdf(path):
    """Parse a BDF file and return font properties + dict of encoding -> glyph data."""
    glyphs = {}
    encoding = None
    bitmap_lines = []
    in_bitmap = False
    bbx = None
    font_ascent = None
    font_descent = None

    with open(path, 'r') as f:
        for line in f:
            line = line.strip()
            if line.startswith('FONT_ASCENT '):
                font_ascent = int(line.split()[1])
            elif line.startswith('FONT_DESCENT '):
                font_descent = int(line.split()[1])
            elif line.startswith('ENCODING '):
                encoding = int(line.split()[1])
            elif line.startswith('BBX '):
                parts = line.split()
                bbx = (int(parts[1]), int(parts[2]), int(parts[3]), int(parts[4]))
            elif line == 'BITMAP':
                in_bitmap = True
                bitmap_lines = []
            elif line == 'ENDCHAR':
                if encoding is not None and in_bitmap:
                    glyphs[encoding] = {
                        'bitmap': bitmap_lines,
                        'bbx': bbx,
                    }
                in_bitmap = False
                encoding = None
                bitmap_lines = []
                bbx = None
            elif in_bitmap:
                bitmap_lines.append(int(line, 16))

    return glyphs, font_ascent, font_descent


def extract_font_data(glyphs, cell_w, cell_h, font_ascent=None,
                      first_char=32, char_count=95):
    """Extract 1bpp font data from parsed BDF glyphs.

    Each character is stored as cell_h rows of (cell_w/8) bytes.
    BDF bitmap data is placed within the cell according to the BBX offset
    and the font's ascent value.

    BDF coordinate system:
      - yoff is the Y offset from the baseline (positive = above baseline)
      - font_ascent is the distance from the top of the cell to the baseline
      - Top of glyph in cell = font_ascent - (yoff + glyph_h)
    """
    bytes_per_row = cell_w // 8
    data = bytearray()

    # Fall back: if no font_ascent provided, derive from cell height
    if font_ascent is None:
        font_ascent = cell_h - 1

    for code in range(first_char, first_char + char_count):
        char_bytes = bytearray(bytes_per_row * cell_h)

        if code in glyphs:
            g = glyphs[code]
            bitmap = g['bitmap']
            bbx = g['bbx']  # (w, h, xoff, yoff)

            if bbx:
                glyph_h = bbx[1]
                yoff = bbx[3]
                # BDF: yoff is Y offset from baseline.
                # baseline is at row font_ascent (from top of cell).
                # Bottom of glyph = baseline - yoff = font_ascent - yoff
                # Top of glyph = bottom - glyph_h = font_ascent - yoff - glyph_h
                y_start = font_ascent - yoff - glyph_h
                if y_start < 0:
                    y_start = 0
            else:
                y_start = 0

            for row_idx, row_val in enumerate(bitmap):
                y = y_start + row_idx
                if 0 <= y < cell_h:
                    if bytes_per_row == 1:
                        char_bytes[y] = row_val & 0xFF
                    else:
                        for b in range(bytes_per_row):
                            shift = 8 * (bytes_per_row - 1 - b)
                            char_bytes[y * bytes_per_row + b] = (row_val >> shift) & 0xFF

        data.extend(char_bytes)

    return bytes(data)


def main():
    parser = argparse.ArgumentParser(description='Convert BDF font to Saturn 1bpp C array')
    parser.add_argument('input', help='BDF file path')
    parser.add_argument('--name', required=True, help='Font name (e.g. spleen_5x8)')
    parser.add_argument('--cell', required=True, help='Cell size WxH')
    parser.add_argument('--advance', type=int, help='Horizontal advance (default: cell width)')
    parser.add_argument('--first-char', type=int, default=32)
    parser.add_argument('--char-count', type=int, default=95)
    parser.add_argument('--license', default='')
    parser.add_argument('--author', default='')
    parser.add_argument('--output', default='.')

    args = parser.parse_args()

    cw, ch = [int(x) for x in args.cell.lower().split('x')]
    advance = args.advance or cw

    print(f"Parsing {args.input}...")
    glyphs, font_ascent, font_descent = parse_bdf(args.input)
    print(f"  Found {len(glyphs)} glyphs (ascent={font_ascent}, descent={font_descent})")

    data = extract_font_data(glyphs, cw, ch, font_ascent,
                             args.first_char, args.char_count)

    write_font_c(data, args.name, cw, ch, advance,
                 args.first_char, args.char_count, args.output,
                 args.license, args.author, 'bdf_to_c.py')


if __name__ == '__main__':
    main()
