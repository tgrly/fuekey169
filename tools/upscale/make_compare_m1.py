#!/usr/bin/env python3
"""M1実機 Real-ESRGAN と VM FSRCNN の同一フレーム (frame_0013) 比較。
BEFORE(bicubic) / FSRCNN x4 (VM) / Real-ESRGAN x4plus (M1 GPU) / realesr-animevideov3 x4 (M1 GPU)"""
import cv2
from PIL import Image, ImageDraw

def sharp(path):
    g = cv2.imread(path, cv2.IMREAD_GRAYSCALE)
    return round(float(cv2.Laplacian(g, cv2.CV_64F).var()), 1)

orig = Image.open("work/frame_0013.png").convert("RGB")
bicubic = orig.resize((1024, 1024), Image.BICUBIC)
bicubic.save("work/test1/frame_0013_bicubic_x4.png")

panels = [
    ("BEFORE 256 (bicubic x4)", "work/test1/frame_0013_bicubic_x4.png", bicubic),
    ("FSRCNN x4 (VM CPU)", "work/test1/frame_0013_fsrcnn_x4.png", Image.open("work/test1/frame_0013_fsrcnn_x4.png").convert("RGB")),
    ("Real-ESRGAN x4plus (M1 GPU)", "work/m1/frame_0013_x4plus.png", Image.open("work/m1/frame_0013_x4plus.png").convert("RGB")),
    ("animevideov3 x4 (M1 GPU)", "work/m1/frame_0013_animevideo.png", Image.open("work/m1/frame_0013_animevideo.png").convert("RGB")),
]
PANEL = 384
CROP_PANEL = 384
W = PANEL * 4 + 50
H = 40 + PANEL + 90 + CROP_PANEL + 20
canvas = Image.new("RGB", (W, H), (24, 24, 28))
d = ImageDraw.Draw(canvas)
for i, (lab, path, im) in enumerate(panels):
    x = 10 + i * (PANEL + 10)
    canvas.paste(im.resize((PANEL, PANEL), Image.LANCZOS), (x, 40))
    d.text((x + 4, 12), lab, fill=(255, 255, 255))
    d.text((x + 4, 40 + PANEL + 8), f"sharpness {sharp(path)}", fill=(200, 200, 200))
    box = (512 - 160, 512 - 160, 512 + 160, 512 + 160)
    crop = im.crop(box).resize((CROP_PANEL, CROP_PANEL), Image.NEAREST if i == 0 else Image.LANCZOS)
    canvas.paste(crop, (x, 40 + PANEL + 90))
    d.text((x + 4, 40 + PANEL + 62), "center crop", fill=(200, 200, 200))
canvas.save("../../tests/output/upscale_compare_m1.png")
print("saved upscale_compare_m1.png", canvas.size)
for lab, path, _ in panels:
    print(lab, "| sharpness", sharp(path))
