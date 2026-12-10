#!/usr/bin/env python3
"""before/after 比較画像: 同一フレーム (frame_0013) の
原寸(256) / FSRCNN x4 / EDSR x4 を並置し、下段に中心クロップ拡大を置く。"""
import cv2
from PIL import Image, ImageDraw

SRC = "work/frame_0013.png"
FS = "work/test1/frame_0013_fsrcnn_x4.png"
ED = "work/test1/frame_0013_edsr_x4.png"
OUT = "../../tests/output/upscale_compare.png"
PANEL = 512
CROP = 80          # 原寸でのクロップ一辺
CROP_PANEL = 512   # クロップ表示一辺 (x6.4)

def sharp(path):
    g = cv2.imread(path, cv2.IMREAD_GRAYSCALE)
    return round(float(cv2.Laplacian(g, cv2.CV_64F).var()), 1)

orig = Image.open(SRC).convert("RGB")
bicubic = orig.resize((1024, 1024), Image.BICUBIC)
bicubic.save("work/test1/frame_0013_bicubic_x4.png")
fs = Image.open(FS).convert("RGB")
ed = Image.open(ED).convert("RGB")

labels = [
    ("BEFORE  256x256  (shown via bicubic x4)", f"sharpness {sharp('work/test1/frame_0013_bicubic_x4.png')}"),
    ("FSRCNN x4  1024x1024  (pipeline model)", f"sharpness {sharp(FS)}"),
    ("EDSR x4  1024x1024  (high quality, slow)", f"sharpness {sharp(ED)}"),
]
imgs = [bicubic, fs, ed]

W = PANEL * 3 + 40
H = 40 + PANEL + 90 + CROP_PANEL + 20
canvas = Image.new("RGB", (W, H), (24, 24, 28))
d = ImageDraw.Draw(canvas)
for i, (im, (lab, sub)) in enumerate(zip(imgs, labels)):
    x = 10 + i * (PANEL + 10)
    canvas.paste(im.resize((PANEL, PANEL), Image.LANCZOS), (x, 40))
    d.text((x + 4, 12), lab, fill=(255, 255, 255))
    d.text((x + 4, 40 + PANEL + 8), sub, fill=(200, 200, 200))
    # 中心クロップ (原寸座標で中心 CROP px)
    cx, cy = 512, 512
    box = (cx - CROP * 2, cy - CROP * 2, cx + CROP * 2, cy + CROP * 2)  # 1024座標で 320px
    crop = im.crop(box).resize((CROP_PANEL, CROP_PANEL), Image.NEAREST if i == 0 else Image.LANCZOS)
    canvas.paste(crop, (x, 40 + PANEL + 90))
    d.text((x + 4, 40 + PANEL + 62), "center crop", fill=(200, 200, 200))
canvas.save(OUT)
print("saved", OUT, canvas.size)
for (lab, sub), _ in zip(labels, imgs):
    print(lab, "|", sub)
