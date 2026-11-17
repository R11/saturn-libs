#!/usr/bin/env python3
"""
png_to_c.py - Convert PNG font spritesheet to Saturn 1bpp C arrays.

Extracts characters from a PNG spritesheet (horizontal strip or grid)
and produces fonts/font_<name>.c holding the 1bpp array and its descriptor.

Supports two layouts:
  --layout strip   : Single horizontal row, chars at x = index * cell_w
  --layout grid    : Grid starting at (grid-x, grid-y), chars_per_row columns

Characters not present in the spritesheet are filled with blank data.

Usage:
  python3 png_to_c.py fonts/source/png/zingot/geebeeyay-8x8.png \
      --name oga_8x8 --cell 8x8 --layout strip \
      --license "CC-BY 4.0" --author "ZiNGOT / Zingot Games" \
      --output fonts/
"""

import argparse
import os
from PIL import Image
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fontc import write_font_c  # noqa: E402


def extract_strip(img, cell_w, cell_h, first_char=32, char_count=95):
    """Extract chars from a single horizontal strip.

    Characters at x = index * cell_w, y = 0.
    Slot count = image_width // cell_w.
    If the strip has fewer slots than char_count, remaining chars are blank.
    """
    img = img.convert('RGBA')
    strip_slots = img.width // cell_w
    bytes_per_row = cell_w // 8
    data = bytearray()

    for i in range(char_count):
        char_bytes = bytearray(bytes_per_row * cell_h)

        if i < strip_slots:
            x0 = i * cell_w
            for y in range(min(cell_h, img.height)):
                for byte_idx in range(bytes_per_row):
                    byte_val = 0
                    for bit in range(8):
                        px = x0 + byte_idx * 8 + bit
                        if px < img.width:
                            r, g, b, a = img.getpixel((px, y))
                            if a > 128:
                                byte_val |= (0x80 >> bit)
                    char_bytes[y * bytes_per_row + byte_idx] = byte_val

        data.extend(char_bytes)

    return bytes(data)


def extract_grid(img, cell_w, cell_h, grid_x, grid_y, gap_x, gap_y,
                 cols, char_map, first_char=32, char_count=95):
    """Extract chars from a grid layout with explicit character mapping.

    char_map: string of characters in order they appear in the grid,
              read left-to-right, top-to-bottom.
    """
    img = img.convert('RGBA')
    bytes_per_row = cell_w // 8

    # Build lookup: ASCII code -> grid position
    code_to_pos = {}
    for idx, ch in enumerate(char_map):
        row = idx // cols
        col = idx % cols
        code_to_pos[ord(ch)] = (col, row)

    data = bytearray()
    for code in range(first_char, first_char + char_count):
        char_bytes = bytearray(bytes_per_row * cell_h)

        if code in code_to_pos:
            col, row = code_to_pos[code]
            x0 = grid_x + col * (cell_w + gap_x)
            y0 = grid_y + row * (cell_h + gap_y)

            for y in range(cell_h):
                src_y = y0 + y
                if 0 <= src_y < img.height:
                    for byte_idx in range(bytes_per_row):
                        byte_val = 0
                        for bit in range(8):
                            px = x0 + byte_idx * 8 + bit
                            if 0 <= px < img.width:
                                r, g, b, a = img.getpixel((px, src_y))
                                if a > 128:
                                    byte_val |= (0x80 >> bit)
                        char_bytes[y * bytes_per_row + byte_idx] = byte_val

        data.extend(char_bytes)

    return bytes(data)


def main():
    parser = argparse.ArgumentParser(description='Convert PNG font spritesheet to Saturn 1bpp C array')
    parser.add_argument('input', help='PNG file path')
    parser.add_argument('--name', required=True, help='Font name')
    parser.add_argument('--cell', required=True, help='Cell size WxH')
    parser.add_argument('--advance', type=int, help='Horizontal advance (default: cell width)')
    parser.add_argument('--layout', choices=['strip', 'grid'], default='strip')
    parser.add_argument('--grid-x', type=int, default=0, help='Grid start X')
    parser.add_argument('--grid-y', type=int, default=0, help='Grid start Y')
    parser.add_argument('--gap-x', type=int, default=0, help='Horizontal gap between cells')
    parser.add_argument('--gap-y', type=int, default=0, help='Vertical gap between cells')
    parser.add_argument('--cols', type=int, default=16, help='Columns in grid')
    parser.add_argument('--char-map', type=str, help='Character order string for grid layout')
    parser.add_argument('--first-char', type=int, default=32)
    parser.add_argument('--char-count', type=int, default=95)
    parser.add_argument('--license', default='')
    parser.add_argument('--author', default='')
    parser.add_argument('--output', default='.')

    args = parser.parse_args()

    cw, ch = [int(x) for x in args.cell.lower().split('x')]
    advance = args.advance or cw

    img = Image.open(args.input)
    print(f"Loaded {args.input}: {img.size}")

    if args.layout == 'strip':
        data = extract_strip(img, cw, ch, args.first_char, args.char_count)
    else:
        char_map = args.char_map or ''
        data = extract_grid(img, cw, ch, args.grid_x, args.grid_y,
                           args.gap_x, args.gap_y, args.cols, char_map,
                           args.first_char, args.char_count)

    write_font_c(data, args.name, cw, ch, advance,
                 args.first_char, args.char_count, args.output,
                 args.license, args.author, 'png_to_c.py')


if __name__ == '__main__':
    main()
