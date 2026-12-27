# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 WinTerminator authors
# Draws res/app.ico. Requires: pip install pillow
# Small sizes are stored as BMP: PNG frames below 256 pixels are not reliable in window titles.
import io
import struct

from PIL import Image, ImageDraw

SIZES = (16, 20, 24, 32, 40, 48, 64, 256)
SCALE = 8
FRAME, SCREEN = (78, 84, 96, 255), (16, 18, 24, 255)
RED, GRAY = (200, 38, 48, 255), (112, 120, 134, 255)
GREEN, WHITE = (74, 222, 128, 255), (236, 238, 242, 255)


def draw(size):
    """Two panes: the left one is active (red title) and shows a prompt."""
    unit = size * SCALE / 16
    image = Image.new("RGBA", (size * SCALE, size * SCALE))
    canvas = ImageDraw.Draw(image)

    def box(left, top, right, bottom, color):
        # Snap to whole target pixels so that edges stay sharp.
        points = [round(value * size / 16) * SCALE for value in (left, top, right, bottom)]
        canvas.rectangle((points[0], points[1], points[2] - 1, points[3] - 1), fill=color)

    box(0, 1, 16, 15, FRAME)
    box(1, 2, 10, 14, SCREEN)
    box(11, 2, 15, 14, SCREEN)
    box(1, 2, 10, 5, RED)
    box(11, 2, 15, 5, GRAY)
    chevron = [(2.6, 6.9), (5.2, 9.2), (2.6, 11.5)]
    canvas.line([(x_pos * unit, y_pos * unit) for x_pos, y_pos in chevron], fill=GREEN,
                width=round(1.5 * unit), joint="curve")
    box(6, 11, 9, 12, WHITE)
    return image.resize((size, size), Image.LANCZOS)


def bmp_frame(image):
    size = image.width
    header = struct.pack("<IiiHHIIiiII", 40, size, size * 2, 1, 32, 0, 0, 0, 0, 0, 0)
    pixels = image.transpose(Image.FLIP_TOP_BOTTOM).tobytes("raw", "BGRA")
    mask_row = (size + 31) // 32 * 4
    mask = bytearray(mask_row * size)
    for row in range(size):
        for column in range(size):
            if image.getpixel((column, size - 1 - row))[3] == 0:
                mask[row * mask_row + column // 8] |= 0x80 >> (column % 8)
    return header + pixels + bytes(mask)


def png_frame(image):
    stream = io.BytesIO()
    image.save(stream, "PNG")
    return stream.getvalue()


def main():
    frames = [(size, png_frame(draw(size)) if size == 256 else bmp_frame(draw(size))) for size in SIZES]
    offset = 6 + 16 * len(frames)
    directory, data = struct.pack("<HHH", 0, 1, len(frames)), b""
    for size, frame in frames:
        directory += struct.pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32, len(frame), offset + len(data))
        data += frame
    with open("res/app.ico", "wb") as output:
        output.write(directory + data)


if __name__ == "__main__":
    main()
