"""Generate an original SbulkLens icon (no third-party trade dress).

Usage: python scripts/generate_icon.py
Requires Pillow. Outputs resources/sbulklens.ico.
"""
from pathlib import Path
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
SIZE = 512


def rounded_mask(size, radius):
    mask = Image.new("L", (size, size), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, size - 1, size - 1), radius=radius, fill=255)
    return mask


def make_icon():
    img = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    # Diagonal blue -> teal gradient background.
    px = img.load()
    for y in range(SIZE):
        for x in range(SIZE):
            t = (x + y) / (2.0 * SIZE)
            r = int(31 + (14 - 31) * t)
            g = int(78 + (165 - 78) * t)
            b = int(216 + (233 - 216) * t)
            px[x, y] = (r, g, b, 255)
    draw = ImageDraw.Draw(img)
    # Outer glass highlight
    draw.rounded_rectangle((28, 28, SIZE - 28, SIZE - 28), radius=96, outline=(255, 255, 255, 70), width=8)
    # White rounded card
    card = (56, 56, SIZE - 56, SIZE - 56)
    draw.rounded_rectangle(card, radius=86, fill=(248, 250, 252, 255))
    # Inner treemap tiles with gaps
    x0, y0, x1, y1 = 92, 92, SIZE - 92, SIZE - 92
    gap = 16
    W = x1 - x0
    H = y1 - y0
    # left column ~46%
    lw = int(W * 0.46)
    rx = x0 + lw + gap
    rw = x1 - rx
    # left column blocks
    lh1 = int(H * 0.55)
    draw.rounded_rectangle((x0, y0, x0 + lw, y0 + lh1), radius=24, fill=(59, 130, 246, 255))
    # nested inside top-left
    nx0, ny0 = x0 + 18, y0 + 18
    nw, nh = lw - 36, lh1 - 36
    draw.rounded_rectangle((nx0, ny0, nx0 + int(nw * 0.60) - gap // 2, ny0 + nh), radius=16, fill=(230, 144, 58, 255))
    rx2 = nx0 + int(nw * 0.60) + gap // 2
    rw2 = nx0 + nw - rx2
    draw.rounded_rectangle((rx2, ny0, rx2 + rw2, ny0 + int(nh * 0.52) - gap // 2), radius=14, fill=(139, 92, 246, 255))
    draw.rounded_rectangle((rx2, ny0 + int(nh * 0.52) + gap // 2, rx2 + rw2, ny0 + nh), radius=14, fill=(214, 79, 122, 255))
    # lower-left two blocks
    ly = y0 + lh1 + gap
    lh2 = y1 - ly
    draw.rounded_rectangle((x0, ly, x0 + int(lw * 0.54) - gap // 2, y1), radius=22, fill=(14, 165, 164, 255))
    draw.rounded_rectangle((x0 + int(lw * 0.54) + gap // 2, ly, x0 + lw, y1), radius=22, fill=(75, 97, 122, 255))
    # right column blocks
    rh1 = int(H * 0.60)
    draw.rounded_rectangle((rx, y0, x1, y0 + rh1), radius=24, fill=(75, 97, 122, 255))
    draw.rounded_rectangle((rx + 18, y0 + 18, x1 - 18, y0 + rh1 - 18), radius=18, fill=(59, 130, 246, 255))
    nrx = rx + 30
    nry = y0 + 30
    nrw = rw - 60
    nrh = rh1 - 60
    draw.rounded_rectangle((nrx, nry, nrx + int(nrw * 0.60) - gap // 2, nry + nrh), radius=14, fill=(230, 144, 58, 255))
    draw.rounded_rectangle((nrx + int(nrw * 0.60) + gap // 2, nry, nrx + nrw, nry + nrh), radius=14, fill=(214, 79, 122, 255))
    ry = y0 + rh1 + gap
    rh2 = y1 - ry
    draw.rounded_rectangle((rx, ry, rx + int(rw * 0.40) - gap // 2, y1), radius=22, fill=(16, 185, 129, 255))
    draw.rounded_rectangle((rx + int(rw * 0.40) + gap // 2, ry, x1, y1), radius=22, fill=(176, 137, 104, 255))
    # White magnifier lens / spark accent, original geometric mark
    cx, cy = int(SIZE * 0.72), int(SIZE * 0.72)
    r = 66
    draw.ellipse((cx - r, cy - r, cx + r, cy + r), fill=(15, 23, 42, 240))
    draw.ellipse((cx - r + 16, cy - r + 16, cx + r - 16, cy + r - 16), fill=(255, 255, 255, 255))
    draw.ellipse((cx - r + 31, cy - r + 31, cx + r - 31, cy + r - 31), fill=(37, 99, 235, 255))
    # handle
    draw.line((cx + 46, cy + 46, cx + 104, cy + 104), fill=(15, 23, 42, 255), width=26)
    draw.ellipse((cx + 93, cy + 93, cx + 115, cy + 115), fill=(15, 23, 42, 255))
    # Apply rounded outer mask
    mask = rounded_mask(SIZE, 108)
    img.putalpha(mask)
    return img


def main():
    img = make_icon()
    out = ROOT / "resources" / "sbulklens.ico"
    sizes = [(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)]
    img.save(out, format="ICO", sizes=sizes)
    print(f"Wrote {out} ({out.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
