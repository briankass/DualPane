"""Draws the DualPane icon (a window with two panes) and saves it as an .ico."""
import sys
from PIL import Image, ImageDraw

def draw(size):
    scale = 4
    s = size * scale
    img = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    pad = s * 0.06
    radius = s * 0.16
    # Window frame
    d.rounded_rectangle([pad, pad, s - pad, s - pad], radius=radius, fill=(0, 103, 192, 255))
    # Title strip
    top = pad + s * 0.20
    inner = s * 0.11
    gap = s * 0.06
    bottom = s - pad - inner
    mid = s / 2
    r = s * 0.06
    d.rounded_rectangle([pad + inner, top, mid - gap / 2, bottom], radius=r, fill=(255, 255, 255, 255))
    d.rounded_rectangle([mid + gap / 2, top, s - pad - inner, bottom], radius=r, fill=(204, 228, 247, 255))
    # Three small dots in the title strip
    dot = s * 0.035
    for i in range(3):
        cx = pad + inner + dot + i * dot * 3
        cy = pad + s * 0.10
        d.ellipse([cx - dot, cy - dot, cx + dot, cy + dot], fill=(255, 255, 255, 200))
    return img.resize((size, size), Image.LANCZOS)

sizes = [16, 20, 24, 32, 40, 48, 64, 256]
big = draw(256)
big.save(sys.argv[1], format="ICO", sizes=[(n, n) for n in sizes],
         append_images=[draw(n) for n in sizes[:-1]])
