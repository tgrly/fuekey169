#!/usr/bin/env python3
"""FUEKEY169 動画BGAアップスケール・パイプライン試作 (事前変換キャッシュ方式)

手順: 動画 -> フレーム分解(ffmpeg) -> dnn_superres で各フレームを SR
      -> 再エンコード(ffmpeg, H.264) -> cache/upscale/ へ出力。
再生中変換はしない。本スクリプトは変換側のみ。

使い方:
  python upscale_video.py INPUT_VIDEO --model fsrcnn --scale 4 --out OUT.mp4
モデル: fsrcnn (FSRCNN_x4.pb) / edsr (EDSR_x4.pb)。OpenCV 4.10 が必要
       (OpenCV 5.x は TensorFlow .pb インポータが無く読み込めない)。
"""
import argparse, json, os, subprocess, sys, tempfile, time
import cv2

MODELS = {
    "fsrcnn": ("models/FSRCNN_x4.pb", "fsrcnn"),
    "edsr": ("models/EDSR_x4.pb", "edsr"),
}
HERE = os.path.dirname(os.path.abspath(__file__))


def run(cmd):
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def probe_fps(path):
    out = subprocess.check_output([
        "ffprobe", "-v", "error", "-select_streams", "v:0",
        "-show_entries", "stream=avg_frame_rate,width,height",
        "-of", "json", path])
    st = json.loads(out)["streams"][0]
    num, den = st["avg_frame_rate"].split("/")
    return float(num) / float(den), st["width"], st["height"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("input")
    ap.add_argument("--model", default="fsrcnn", choices=list(MODELS))
    ap.add_argument("--scale", type=int, default=4)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    fps, w, h = probe_fps(args.input)
    t_all = time.time()
    with tempfile.TemporaryDirectory(dir=os.path.join(HERE, "work")) as td:
        fdir, udir = os.path.join(td, "f"), os.path.join(td, "u")
        os.makedirs(fdir); os.makedirs(udir)
        t0 = time.time()
        run(["ffmpeg", "-y", "-v", "error", "-i", args.input,
             os.path.join(fdir, "%04d.png")])
        frames = sorted(os.listdir(fdir))
        t_extract = time.time() - t0

        mp, mn = MODELS[args.model]
        sr = cv2.dnn_superres.DnnSuperResImpl_create()
        sr.readModel(os.path.join(HERE, mp))
        sr.setModel(mn, args.scale)
        t0 = time.time()
        for i, fn in enumerate(frames):
            img = cv2.imread(os.path.join(fdir, fn))
            cv2.imwrite(os.path.join(udir, fn), sr.upsample(img))
        t_sr = time.time() - t0

        t0 = time.time()
        os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
        run(["ffmpeg", "-y", "-v", "error", "-framerate", str(fps), "-i",
             os.path.join(udir, "%04d.png"),
             "-c:v", "libx264", "-crf", "18", "-pix_fmt", "yuv420p", args.out])
        t_enc = time.time() - t0

    n = len(frames)
    print(json.dumps({
        "input": args.input, "in_size": f"{w}x{h}", "fps": round(fps, 3),
        "frames": n, "model": args.model, "scale": args.scale,
        "out": args.out, "out_size": f"{w*args.scale}x{h*args.scale}",
        "extract_sec": round(t_extract, 2),
        "sr_sec": round(t_sr, 2), "sr_sec_per_frame": round(t_sr / n, 3),
        "encode_sec": round(t_enc, 2), "total_sec": round(time.time() - t_all, 2),
    }, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
