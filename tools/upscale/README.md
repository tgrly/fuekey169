# tools/upscale — 動画BGAアップスケール試作

事前変換キャッシュ方式（再生中変換はしない）の変換側プロトタイプ。

## 構成

- `upscale_video.py` — 動画 → フレーム分解(ffmpeg) → dnn_superres SR → 再エンコード(H.264) を通しで回す
- `bench_one.py` — 単フレームのモデル別ベンチ（FSRCNN / EDSR）
- `make_compare.py` — before/after 比較画像（`tests/output/upscale_compare.png`）生成
- `bin/` — realesrgan-ncnn-vulkan 20220424 ubuntu 版（このVMでは Vulkan デバイスが無く実行不可。M1 では MoltenVK 経由が本命）
- `models/` — FSRCNN_x4.pb / EDSR_x4.pb（OpenCV dnn_superres 用）
- `venv/` — python venv（opencv-contrib-python-headless **4.10.0.84** に固定。5.x は TF .pb インポータが無く不可）

## 使い方

```sh
cd tools/upscale
./venv/bin/python upscale_video.py INPUT.mp4 --model fsrcnn --scale 4 \
  --out ../../cache/upscale/OUT_x4.mp4
```

## 出力済みサンプル

- `cache/upscale/` 配下の変換サンプル — 256×256 BGA の 1 秒区間を ×4（1024×1024）化したもの
- `tests/output/upscale_compare.png` — 同一フレームの BEFORE / FSRCNN x4 / EDSR x4 比較
