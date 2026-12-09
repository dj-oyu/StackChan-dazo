"""Grid of the hand renders: python hands_sheet.py <render folder> <out.png>

Poses are numbered (rows 1-5) and views lettered (columns A-D), and each cell is tagged (1A, 3C, ...)
so a shape can be named in feedback.
"""
import sys
from PIL import Image, ImageDraw, ImageFont

src, out = sys.argv[1], sys.argv[2]
poses = ["open", "relaxed", "half", "fist", "thumbs_up"]
views = ["palm", "back", "side", "three_q"]
s, lab, left = 200, 28, 110


def font(size):
    try:
        return ImageFont.truetype("arial.ttf", size)
    except OSError:
        return ImageFont.load_default()


big, small = font(30), font(15)
sheet = Image.new("RGB", (left + len(views) * s, lab + len(poses) * s), (20, 20, 24))
d = ImageDraw.Draw(sheet)
for j, v in enumerate(views):
    d.text((left + j * s + 6, 5), f"{chr(65 + j)}  {v}", fill=(230, 230, 230), font=small)
for i, p in enumerate(poses):
    y = lab + i * s
    d.text((8, y + s // 2 - 28), str(i + 1), fill=(255, 255, 255), font=big)
    d.text((8, y + s // 2 + 8), p, fill=(200, 200, 200), font=small)
    for j, v in enumerate(views):
        x = left + j * s
        sheet.paste(Image.open(f"{src}/{p}_{v}.png").convert("RGB").resize((s, s)), (x, y))
        d.rounded_rectangle((x + 5, y + 5, x + 41, y + 27), 5, fill=(20, 20, 24))
        d.text((x + 10, y + 7), f"{i + 1}{chr(65 + j)}", fill=(255, 255, 255), font=small)
sheet.save(out)
print(out)
