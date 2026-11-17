#!/usr/bin/env python3
"""
ttf_to_c.py - Convert TTF font to Saturn 1bpp C arrays.

Renders ASCII 32-126 using Pillow at the target pixel size,
thresholds to 1bpp, and produces fonts/font_<name>.c.

Usage:
  python3 ttf_to_c.py fonts/source/ttf/alagard.ttf \
      --name alagard_16x16 --cell 16x16 --size 16 \
      --license "CC-BY 3.0" --author "Hewett Tsoi / PIX3M" \
      --output fonts/
"""

import argparse
import os
from PIL import Image, ImageFont, ImageDraw
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fontc import write_font_c  # noqa: E402


def render_font_1bpp(ttf_path, font_size, cell_w, cell_h,
                     first_char=32, char_count=95, threshold=128):
    """Render TTF at given size, extract 1bpp data for each character.

    Uses Pillow's text rendering with proper baseline alignment.
    Characters are centered horizontally within the cell.
    """
    font = ImageFont.truetype(ttf_path, font_size)
    ascent, descent = font.getmetrics()
    bytes_per_row = cell_w // 8
    data = bytearray()

    for code in range(first_char, first_char + char_count):
        ch = chr(code)

        # Render character on a large canvas at origin (0, 0)
        # Pillow draws text with the top of the ascent at the given Y
        canvas_w = cell_w * 3
        canvas_h = cell_h * 3
        img = Image.new('L', (canvas_w, canvas_h), 0)
        draw = ImageDraw.Draw(img)

        # Draw at a known position so we can compute placement
        draw_x = cell_w
        draw_y = cell_h
        draw.text((draw_x, draw_y), ch, font=font, fill=255)

        # Get the character's bbox from the font (not from rendered pixels)
        font_bbox = font.getbbox(ch)

        # Create the cell-sized output
        cell = Image.new('L', (cell_w, cell_h), 0)

        if font_bbox and (font_bbox[2] - font_bbox[0]) > 0:
            char_x0 = draw_x + font_bbox[0]
            char_y0 = draw_y + font_bbox[1]
            char_x1 = draw_x + font_bbox[2]
            char_y1 = draw_y + font_bbox[3]

            rendered = img.crop((char_x0, char_y0, char_x1, char_y1))
            rw, rh = rendered.size

            # Center horizontally
            x_off = max(0, (cell_w - rw) // 2)

            # Vertical placement: baseline at ascent line from top of cell
            # font_bbox[1] is the top of the char relative to the draw origin
            # For proper baseline alignment, place so that baseline = ascent
            y_off = font_bbox[1]  # offset from top of text drawing
            if y_off < 0:
                y_off = 0

            # Clip to cell
            paste_h = min(rh, cell_h - y_off)
            if paste_h > 0 and paste_h != rh:
                rendered = rendered.crop((0, 0, rw, paste_h))

            if paste_h > 0:
                cell.paste(rendered, (x_off, y_off))

        # Convert to 1bpp
        char_bytes = bytearray(bytes_per_row * cell_h)
        for y in range(cell_h):
            for byte_idx in range(bytes_per_row):
                byte_val = 0
                for bit in range(8):
                    px = byte_idx * 8 + bit
                    if px < cell_w:
                        pixel = cell.getpixel((px, y))
                        if pixel >= threshold:
                            byte_val |= (0x80 >> bit)
                char_bytes[y * bytes_per_row + byte_idx] = byte_val

        data.extend(char_bytes)

    return bytes(data)


def main():
    parser = argparse.ArgumentParser(description='Convert TTF font to Saturn 1bpp C array')
    parser.add_argument('input', help='TTF file path')
    parser.add_argument('--name', required=True, help='Font name (e.g. alagard_16x16)')
    parser.add_argument('--cell', required=True, help='Cell size WxH (e.g. 16x16)')
    parser.add_argument('--size', type=int, required=True, help='Font rendering size in pixels')
    parser.add_argument('--advance', type=int, help='Horizontal advance (default: cell width)')
    parser.add_argument('--first-char', type=int, default=32)
    parser.add_argument('--char-count', type=int, default=95)
    parser.add_argument('--threshold', type=int, default=128)
    parser.add_argument('--license', default='')
    parser.add_argument('--author', default='')
    parser.add_argument('--output', default='.')

    args = parser.parse_args()

    cw, ch = [int(x) for x in args.cell.lower().split('x')]
    advance = args.advance or cw

    print(f"Rendering {args.input} at size {args.size}px into {cw}x{ch} cells...")
    data = render_font_1bpp(args.input, args.size, cw, ch,
                            args.first_char, args.char_count, args.threshold)

    write_font_c(data, args.name, cw, ch, advance,
                 args.first_char, args.char_count, args.output,
                 args.license, args.author, 'ttf_to_c.py')


if __name__ == '__main__':
    main()
