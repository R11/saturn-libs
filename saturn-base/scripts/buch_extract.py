#!/usr/bin/env python3
"""
buch_extract.py - Extract buch fonts from the Three Little Bitmap Fonts spritesheet.

The buch_fonts.png spritesheet is a visual showcase with variable-width characters.
This script extracts each character, centers it in a fixed-width cell, and outputs
Saturn-compatible 1bpp C data.

Three fonts are extracted:
  - buch_8x12: Medium font (7px wide chars in 8px cell, 11px tall in 12px cell)
  - buch_4x6: Small font (3px wide chars in 8px cell, 5px tall in 8px cell)
  - buch_16x24: Large font (16x24 uppercase only, rest blank)
"""

import os
from PIL import Image
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fontc import write_font_c  # noqa: E402


def extract_char(img, x0, y0, char_w, char_h):
    """Extract a single character's pixel data from the image."""
    rows = []
    for y in range(char_h):
        row = []
        for x in range(char_w):
            px = x0 + x
            py = y0 + y
            if 0 <= px < img.width and 0 <= py < img.height:
                r, g, b, a = img.getpixel((px, py))
                row.append(1 if a > 128 else 0)
            else:
                row.append(0)
        rows.append(row)
    return rows


def center_in_cell(char_pixels, char_w, char_h, cell_w, cell_h):
    """Center character pixels in a cell, return 1bpp byte data."""
    bytes_per_row = cell_w // 8
    cell_bytes = bytearray(bytes_per_row * cell_h)

    # Center horizontally
    x_off = (cell_w - char_w) // 2
    # Center vertically (slight top bias)
    y_off = (cell_h - char_h) // 2

    for cy, row in enumerate(char_pixels):
        dst_y = y_off + cy
        if 0 <= dst_y < cell_h:
            for cx, pixel in enumerate(row):
                if pixel:
                    dst_x = x_off + cx
                    if 0 <= dst_x < cell_w:
                        byte_idx = dst_x // 8
                        bit_idx = dst_x % 8
                        cell_bytes[dst_y * bytes_per_row + byte_idx] |= (0x80 >> bit_idx)

    return bytes(cell_bytes)


def find_chars_in_band(img, y0, y1, x_start, x_end):
    """Find character boundaries by scanning for blank columns."""
    chars = []
    in_char = False
    char_start = 0
    for x in range(x_start, x_end):
        has_pixel = False
        for y in range(y0, y1):
            r, g, b, a = img.getpixel((x, y))
            if a > 128:
                has_pixel = True
                break
        if has_pixel and not in_char:
            char_start = x
            in_char = True
        elif not has_pixel and in_char:
            chars.append((char_start, x - 1))
            in_char = False
    if in_char:
        chars.append((char_start, x_end - 1))
    return chars


def alias_lower_to_upper(char_data):
    """For fonts with uppercase only, copy uppercase data to lowercase slots."""
    for upper in range(ord('A'), ord('Z') + 1):
        lower = upper + 32  # a=97, A=65
        if upper in char_data and lower not in char_data:
            char_data[lower] = char_data[upper]


def extract_medium_font(img, output_dir):
    """Extract the medium buch font (8x12 cell, 9px advance)."""
    cell_w, cell_h = 8, 12
    advance = 9
    char_height = 11  # actual glyph height

    # Character map: which ASCII chars appear in which row/position
    # Row 0 (y=145-155): Aa Bb Cc Dd 1 2 3 4 5
    # Row 1 (y=161-171): Ee Ff Gg Hh 6 7 8 9 0
    # Row 2 (y=177-187): Ii Jj Kk Ll ! ? , . %
    # Row 3 (y=193-203): Mm Nn Oo Pp
    # Row 4 (y=209-219): Qq Rr Ss Tt
    # Row 5 (y=225-235): Uu Vv Ww Xx
    # Row 6 (y=241-251): Yy Zz

    rows = [
        (145, 156, 0, 160, list('AaBbCcDd') + list('12345')),
        (161, 172, 0, 160, list('EeFfGgHh') + list('67890')),
        (177, 188, 0, 160, list('IiJjKkLl') + list('!?,.%')),
        (193, 204, 0, 100, list('MmNnOoPp')),
        (209, 220, 0, 100, list('QqRrSsTt')),
        (225, 236, 0, 100, list('UuVvWwXx')),
        (241, 252, 0, 100, list('YyZz')),
    ]

    # Build character data: ASCII code -> cell bytes
    char_data = {}
    for y0, y1, x_start, x_end, char_labels in rows:
        char_bounds = find_chars_in_band(img, y0, y1, x_start, x_end)
        for i, (cx0, cx1) in enumerate(char_bounds):
            if i < len(char_labels):
                ch = char_labels[i]
                cw = cx1 - cx0 + 1
                pixels = extract_char(img, cx0, y0, cw, y1 - y0)
                cell = center_in_cell(pixels, cw, y1 - y0, cell_w, cell_h)
                char_data[ord(ch)] = cell

    # Build full 95-char array
    bytes_per_char = (cell_w // 8) * cell_h
    data = bytearray()
    for code in range(32, 127):
        if code in char_data:
            data.extend(char_data[code])
        else:
            data.extend(b'\x00' * bytes_per_char)

    write_font_c(bytes(data), "buch_8x12", cell_w, cell_h, advance,
                 32, 95, output_dir, "CC0", "buch", 'buch_extract.py')
    return char_data


def extract_small_font(img, output_dir):
    """Extract the small buch font (8x8 cell, 4px advance)."""
    cell_w, cell_h = 8, 8
    advance = 4
    char_height = 5  # actual glyph height

    # Small font character map (right side of image)
    # Row 0 (y=147-151): A B C D E F G H
    # Row 1 (y=155-159): I J K L M N O P
    # Row 2 (y=163-167): Q R S T U V W X
    # Row 3 (y=171-175): Y Z 0 1 2 3(?) ...
    rows = [
        (147, 152, 165, 200, list('ABCDEFGH')),
        (155, 160, 165, 200, list('IJKLMNOP')),
        (163, 168, 165, 200, list('QRSTUVWX')),
        (171, 176, 165, 210, list('YZ0123456789,.%')),
    ]

    char_data = {}
    for y0, y1, x_start, x_end, char_labels in rows:
        char_bounds = find_chars_in_band(img, y0, y1, x_start, x_end)
        for i, (cx0, cx1) in enumerate(char_bounds):
            if i < len(char_labels):
                ch = char_labels[i]
                cw = cx1 - cx0 + 1
                pixels = extract_char(img, cx0, y0, cw, y1 - y0)
                cell = center_in_cell(pixels, cw, y1 - y0, cell_w, cell_h)
                char_data[ord(ch)] = cell

    # Alias lowercase to uppercase (small font has no lowercase)
    alias_lower_to_upper(char_data)

    # Build full 95-char array
    bytes_per_char = (cell_w // 8) * cell_h
    data = bytearray()
    for code in range(32, 127):
        if code in char_data:
            data.extend(char_data[code])
        else:
            data.extend(b'\x00' * bytes_per_char)

    write_font_c(bytes(data), "buch_4x6", cell_w, cell_h, advance,
                 32, 95, output_dir, "CC0", "buch", 'buch_extract.py')
    return char_data


def extract_large_font(img, output_dir):
    """Extract the large buch font (16x24 cell, 16px advance)."""
    cell_w, cell_h = 16, 24

    # Large font (left variant only, x=0-140)
    # Row 0 (y=8-31): A B C D E F G H
    # Row 1 (y=36-59): I J K L M N O P
    # Row 2 (y=64-87): Q R S T U V W X
    # Row 3 (y=92-115): Y Z
    rows = [
        (8, 32, 0, 140, list('ABCDEFGH')),
        (36, 60, 0, 140, list('IJKLMNOP')),
        (64, 88, 0, 140, list('QRSTUVWX')),
        (92, 116, 0, 140, list('YZ')),
    ]

    char_data = {}
    for y0, y1, x_start, x_end, char_labels in rows:
        char_bounds = find_chars_in_band(img, y0, y1, x_start, x_end)
        for i, (cx0, cx1) in enumerate(char_bounds):
            if i < len(char_labels):
                ch = char_labels[i]
                cw = cx1 - cx0 + 1
                pixels = extract_char(img, cx0, y0, cw, y1 - y0)
                cell = center_in_cell(pixels, cw, y1 - y0, cell_w, cell_h)
                char_data[ord(ch)] = cell

    # Alias lowercase to uppercase (large font has no lowercase)
    alias_lower_to_upper(char_data)

    # Build full 95-char array
    bytes_per_char = (cell_w // 8) * cell_h
    data = bytearray()
    for code in range(32, 127):
        if code in char_data:
            data.extend(char_data[code])
        else:
            data.extend(b'\x00' * bytes_per_char)

    write_font_c(bytes(data), "buch_16x24", cell_w, cell_h, 16,
                 32, 95, output_dir, "CC0", "buch", 'buch_extract.py')
    return char_data


def main():
    if len(sys.argv) != 3:
        sys.exit("usage: buch_extract.py <buch_fonts.png> <output_dir>")
    img = Image.open(sys.argv[1]).convert('RGBA')
    output_dir = sys.argv[2]
    print(f"Loaded buch_fonts.png: {img.size}")

    med_chars = extract_medium_font(img, output_dir)
    print(f"  Medium: {len(med_chars)} chars extracted")

    small_chars = extract_small_font(img, output_dir)
    print(f"  Small: {len(small_chars)} chars extracted")

    large_chars = extract_large_font(img, output_dir)
    print(f"  Large: {len(large_chars)} chars extracted")


if __name__ == '__main__':
    main()
