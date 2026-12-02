#!/usr/bin/env python3
"""Make the macOS-style login wallpaper with a round avatar."""
import sys
from PIL import Image, ImageDraw, ImageFilter, ImageFont

W, H = 1920, 1200
AVATAR = 150
AVATAR_CY = 430  # avatar center Y; login box sits below it
LETTER = sys.argv[1] if len(sys.argv) > 1 else "D"
OUT = sys.argv[2] if len(sys.argv) > 2 else "daniwm-login.png"

img = Image.new("RGB", (W, H), (14, 18, 48))
blobs = Image.new("RGB", (W, H), (0, 0, 0))
d = ImageDraw.Draw(blobs)
for (x, y, rx, ry, col) in [
    (300, 1150, 900, 520, (232, 98, 60)),
    (1700, 1100, 800, 500, (214, 64, 120)),
    (1500, 150, 900, 520, (60, 90, 230)),
    (200, 100, 700, 450, (40, 150, 220)),
    (960, 700, 700, 300, (120, 70, 200)),
]:
    d.ellipse((x - rx, y - ry, x + rx, y + ry), fill=col)
blobs = blobs.filter(ImageFilter.GaussianBlur(220))
img = Image.blend(img, blobs, 0.85)
# Darken the middle a little so white text reads well.
shade = Image.new("L", (W, H), 0)
ImageDraw.Draw(shade).ellipse((W / 2 - 700, H / 2 - 500, W / 2 + 700, H / 2 + 500), fill=90)
shade = shade.filter(ImageFilter.GaussianBlur(200))
img = Image.composite(Image.new("RGB", (W, H), (0, 0, 0)), img, shade)

# Round avatar with the user initial.
S = AVATAR * 4
av = Image.new("RGBA", (S, S), (0, 0, 0, 0))
ad = ImageDraw.Draw(av)
ad.ellipse((0, 0, S - 1, S - 1), fill=(255, 255, 255, 60))
ad.ellipse((10, 10, S - 11, S - 11), fill=(142, 142, 160, 255))
try:
    font = ImageFont.truetype("/usr/share/fonts/abattis-cantarell-vf-fonts/Cantarell-VF.otf", int(S * 0.45))
except OSError:
    font = ImageFont.load_default()
ad.text((S / 2, S / 2), LETTER, font=font, fill=(255, 255, 255, 255), anchor="mm")
av = av.resize((AVATAR, AVATAR), Image.LANCZOS)
sh = Image.new("RGBA", (AVATAR + 80, AVATAR + 80), (0, 0, 0, 0))
ImageDraw.Draw(sh).ellipse((40, 48, 40 + AVATAR, 48 + AVATAR), fill=(0, 0, 0, 110))
sh = sh.filter(ImageFilter.GaussianBlur(14))
img = img.convert("RGBA")
img.alpha_composite(sh, (W // 2 - AVATAR // 2 - 40, AVATAR_CY - AVATAR // 2 - 40))
img.alpha_composite(av, (W // 2 - AVATAR // 2, AVATAR_CY - AVATAR // 2))
img.convert("RGB").save(OUT)
print(OUT)
