#!/usr/bin/env python3
"""FUEKEY169 アップスケール変換キャッシュ (事前変換方式の入口)

変換済みファイルの命名規則:
    cache/upscale/{stem}__{model}__x{scale}__{sha256先頭16桁}.mp4
  - sha256 は元ファイル全体のハッシュ。元が変われば別キーになる
  - モデル名と倍率もキーに含むので、モデルを変えたら再変換される
  - 同名ファイルが既にあれば「変換済み」と判定し、変換を即座にスキップする
  - 併せて {同名}.json にメタデータ (元パス/ハッシュ/モデル/倍率/生成日時) を残す

使い方:
  # キャッシュ確認だけ (あれば cached、無ければ missing を返す)
  python upscale_cached.py INPUT --model realesr-animevideov3 --scale 4

  # 外部で生成した mp4 (例: M1 Air で変換したもの) をキャッシュへ登録
  python upscale_cached.py INPUT --model realesr-animevideov3 --scale 4 \
      --from-file PRODUCED.mp4

  # 変換コマンドを指定して実行 ({input} {output} が置換される)
  python upscale_cached.py INPUT --model fsrcnn --scale 4 \
      --converter "python upscale_video.py {input} --model fsrcnn --out {output}"
"""
import argparse, hashlib, json, os, shutil, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_CACHE = os.path.join(HERE, "..", "..", "cache", "upscale")


def sha256_of(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def cache_name(input_path, model, scale, digest):
    stem = os.path.splitext(os.path.basename(input_path))[0]
    return f"{stem}__{model}__x{scale}__{digest[:16]}.mp4"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("input")
    ap.add_argument("--model", default="realesr-animevideov3")
    ap.add_argument("--scale", type=int, default=4)
    ap.add_argument("--cache-dir", default=DEFAULT_CACHE)
    ap.add_argument("--from-file", help="既に生成済みの mp4 をキャッシュへ登録する")
    ap.add_argument("--converter", help="変換コマンド ({input} {output} 置換)")
    args = ap.parse_args()

    t0 = time.time()
    digest = sha256_of(args.input)
    name = cache_name(args.input, args.model, args.scale, digest)
    cache_dir = os.path.abspath(args.cache_dir)
    os.makedirs(cache_dir, exist_ok=True)
    out_path = os.path.join(cache_dir, name)
    meta_path = out_path + ".json"

    if os.path.isfile(out_path) and os.path.getsize(out_path) > 0:
        print(json.dumps({
            "status": "cached", "cache_file": out_path,
            "model": args.model, "scale": args.scale, "sha256": digest,
            "elapsed_sec": round(time.time() - t0, 3),
        }, ensure_ascii=False, indent=2))
        return 0

    if args.from_file:
        shutil.copyfile(args.from_file, out_path)
        how = f"registered from {args.from_file}"
    elif args.converter:
        tmp_out = out_path + ".tmp.mp4"
        cmd = args.converter.replace("{input}", args.input).replace("{output}", tmp_out)
        subprocess.run(cmd, shell=True, check=True)
        shutil.move(tmp_out, out_path)
        how = f"converter: {args.converter}"
    else:
        print(json.dumps({
            "status": "missing", "cache_file": out_path,
            "model": args.model, "scale": args.scale, "sha256": digest,
            "note": "--from-file か --converter を指定すると生成/登録できます",
        }, ensure_ascii=False, indent=2))
        return 2

    meta = {
        "source": os.path.abspath(args.input), "sha256": digest,
        "model": args.model, "scale": args.scale, "cache_file": name,
        "produced_by": how,
        "created_at": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
        "convert_sec": round(time.time() - t0, 2),
    }
    with open(meta_path, "w") as f:
        json.dump(meta, f, ensure_ascii=False, indent=2)
    print(json.dumps({"status": "created", **meta}, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
