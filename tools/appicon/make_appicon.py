#!/usr/bin/env python3
"""FUEKEY169 アプリアイコンの生成（2026-12-10 本人決定）。

正は本人が選んだモック原画2点:
  ライト = AG（第4ラウンド、左寄せロックアップ／Oswald／白地）
  ダーク = BA（第6ラウンド、AG の墨地反転）

モックはどちらも「角丸マスク（1024 キャンバス、半径 225）を
白地へ平坦化した PNG」で、マスク外側は実アイコンでは透明に
なる前提だった。本スクリプトはそのマスク形状をそのまま
アルファとして復元し、各サイズの PNG と .appiconset、
AppIcon.icns を生成する。

出力:
  app/macos/Resources/AppIcon.appiconset/       … AG（既定）
  app/macos/Resources/AppIcon-Dark.appiconset/  … BA（実行時切替用）
  app/macos/Resources/AppIcon.icns              … AG から生成

使い方: python3 tools/appicon/make_appicon.py
"""

import json
import os
import sys

from PIL import Image, ImageDraw, ImageFilter

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
MOCK = os.path.join(ROOT, "assets", "mock", "app-icon")
RES = os.path.join(ROOT, "app", "macos", "Resources")

SRC = {
    "light": os.path.join(MOCK, "app-icon-round4-AG-left-lockup.png"),
    "dark": os.path.join(MOCK, "app-icon-round6-BA-ink-reverse.png"),
}

SIZE = 1024
RADIUS = 225          # モック生成時（round4/round6）のマスク半径と同一
INK = (20, 20, 20)    # BA の地色。マスク縁の色にじみ除去に使う

# macOS .appiconset の構成（idiom=mac）
ENTRIES = [
    ("icon_16x16.png", 16, "16x16", "1x"),
    ("icon_16x16@2x.png", 32, "16x16", "2x"),
    ("icon_32x32.png", 32, "32x32", "1x"),
    ("icon_32x32@2x.png", 64, "32x32", "2x"),
    ("icon_128x128.png", 128, "128x128", "1x"),
    ("icon_128x128@2x.png", 256, "128x128", "2x"),
    ("icon_256x256.png", 256, "256x256", "1x"),
    ("icon_256x256@2x.png", 512, "256x256", "2x"),
    ("icon_512x512.png", 512, "512x512", "1x"),
    ("icon_512x512@2x.png", 1024, "512x512", "2x"),
]


def make_mask():
    """モックと同じ角丸マスクを 4 倍解像度で描いて縮小し、
    縁のなめらかなアルファを得る。"""
    ss = 4
    m = Image.new("L", (SIZE * ss, SIZE * ss), 0)
    d = ImageDraw.Draw(m)
    d.rounded_rectangle(
        [0, 0, SIZE * ss - 1, SIZE * ss - 1],
        radius=RADIUS * ss, fill=255)
    return m.resize((SIZE, SIZE), Image.LANCZOS)


def make_master(src_path, decontaminate_ink):
    img = Image.open(src_path).convert("RGB")
    if img.size != (SIZE, SIZE):
        raise SystemExit(f"想定外の原画サイズ: {src_path} {img.size}")
    alpha = make_mask()
    out = img.convert("RGBA")
    out.putalpha(alpha)
    if decontaminate_ink:
        # BA はマスク縁のピクセルが「墨を白へブレンドした色」に
        # なっている。半透明ピクセルの色を地色そのものに戻し、
        # 暗い背景でも白いにじみが出ないようにする
        px = out.load()
        ap = alpha.load()
        for y in range(SIZE):
            for x in range(SIZE):
                if 0 < ap[x, y] < 255:
                    px[x, y] = INK + (ap[x, y],)
    return out


def write_appiconset(master, outdir):
    os.makedirs(outdir, exist_ok=True)
    images = []
    for fname, px, size_str, scale in ENTRIES:
        if px == SIZE:
            resized = master
        else:
            resized = master.resize((px, px), Image.LANCZOS)
        resized.save(os.path.join(outdir, fname))
        images.append({
            "size": size_str,
            "idiom": "mac",
            "filename": fname,
            "scale": scale,
        })
    with open(os.path.join(outdir, "Contents.json"), "w") as fp:
        json.dump({"images": images,
                   "info": {"version": 1, "author": "make_appicon.py"}},
                  fp, indent=2)
    return images


def main():
    masters = {
        "light": make_master(SRC["light"], decontaminate_ink=False),
        "dark": make_master(SRC["dark"], decontaminate_ink=True),
    }
    write_appiconset(masters["light"],
                     os.path.join(RES, "AppIcon.appiconset"))
    write_appiconset(masters["dark"],
                     os.path.join(RES, "AppIcon-Dark.appiconset"))
    # 既定アイコン（AG）の icns。Pillow の ICNS 書き出しは
    # 16/32 の 1x エントリが欠けるため、macOS では iconutil で
    # 作り直す（リポジトリに置いてある AppIcon.icns は
    # iconutil 製。手順: appiconset の PNG を適当な
    # X.iconset フォルダへコピーし iconutil -c icns X.iconset）
    icns_path = os.path.join(RES, "AppIcon.icns")
    masters["light"].save(
        icns_path, format="ICNS",
        sizes=[(16, 16), (32, 32), (64, 64), (128, 128),
               (256, 256), (512, 512), (1024, 1024)])
    print(f"wrote appiconsets + {icns_path} "
          "(icns は macOS で iconutil により再生成すること)")


if __name__ == "__main__":
    sys.exit(main())
