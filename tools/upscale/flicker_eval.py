#!/usr/bin/env python3
"""フレーム間フリッカー (時間方向のちらつき) の数値評価

フレーム独立SRは、動きの少ない場面でもフレーム毎に微妙に違う絵を出し、
それがちらつきとして見える。ここでは3フレーム組 (t-1, t, t+1) を使い、
    flicker(t) = mean | f(t) - (f(t-1) + f(t+1)) / 2 |
を測る。滑らかな動きでは中央フレームは前後の平均に近づくため、この値は
「時間方向の高周波ノイズ」成分だけを拾う。元動画と変換後で同じ時刻・
同じ領域 (全面＋中央クロップ) を比較する。

使い方:
  python flicker_eval.py SRC_FRAMES_DIR UP_FRAMES_DIR [--step 30] [--max-triplets 40]
フレームは同じ命名 (f%05d.png 等、ソート順で対応) を前提とする。
解像度が違う場合は変換後を元解像度へ縮小してから比較する (任意で --no-resize)。
"""
import argparse, json, os, sys
import cv2
import numpy as np


def load_gray(d, name, size=None):
    img = cv2.imread(os.path.join(d, name), cv2.IMREAD_GRAYSCALE)
    if img is None:
        return None
    if size is not None and (img.shape[1], img.shape[0]) != size:
        img = cv2.resize(img, size, interpolation=cv2.INTER_AREA)
    return img.astype(np.float32)


def center_crop(img, frac=0.5):
    h, w = img.shape
    ch, cw = int(h * frac), int(w * frac)
    y, x = (h - ch) // 2, (w - cw) // 2
    return img[y:y + ch, x:x + cw]


def flicker_stats(frames_dir, names, triplets, size=None):
    full_vals, crop_vals = [], []
    for i in triplets:
        a = load_gray(frames_dir, names[i - 1], size)
        b = load_gray(frames_dir, names[i], size)
        c = load_gray(frames_dir, names[i + 1], size)
        if a is None or b is None or c is None:
            continue
        resid = np.abs(b - (a + c) / 2.0)
        full_vals.append(float(resid.mean()))
        crop_vals.append(float(center_crop(resid).mean()))
    return {
        "triplets": len(full_vals),
        "full_mean": round(float(np.mean(full_vals)), 4),
        "full_std": round(float(np.std(full_vals)), 4),
        "center_mean": round(float(np.mean(crop_vals)), 4),
        "center_std": round(float(np.std(crop_vals)), 4),
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("src_dir")
    ap.add_argument("up_dir")
    ap.add_argument("--step", type=int, default=30)
    ap.add_argument("--max-triplets", type=int, default=40)
    args = ap.parse_args()

    src_names = sorted(f for f in os.listdir(args.src_dir) if f.endswith(".png"))
    up_names = sorted(f for f in os.listdir(args.up_dir) if f.endswith(".png"))
    n = min(len(src_names), len(up_names))
    if n < 3:
        print("frames too few", file=sys.stderr)
        return 1
    first = cv2.imread(os.path.join(args.src_dir, src_names[0]), cv2.IMREAD_GRAYSCALE)
    src_size = (first.shape[1], first.shape[0])

    idx = list(range(1, n - 1, args.step))[: args.max_triplets]
    src = flicker_stats(args.src_dir, src_names, idx)
    up = flicker_stats(args.up_dir, up_names, idx, size=src_size)
    ratio_full = up["full_mean"] / src["full_mean"] if src["full_mean"] else None
    ratio_crop = up["center_mean"] / src["center_mean"] if src["center_mean"] else None
    print(json.dumps({
        "src_frames": len(src_names), "up_frames": len(up_names),
        "compared_triplets": src["triplets"],
        "source": src, "upscaled": up,
        "ratio_up_over_src_full": round(ratio_full, 3) if ratio_full else None,
        "ratio_up_over_src_center": round(ratio_crop, 3) if ratio_crop else None,
        "note": "1.0 = 元と同程度の時間方向ノイズ。大きいほど変換後のちらつき成分が多い",
    }, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
