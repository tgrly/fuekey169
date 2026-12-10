#!/usr/bin/env python3
"""FUEKEY169 アップスケール変換の実行体（macOS アプリから起動される）

事前変換キャッシュ方式の「変換する側」。アプリ（SwiftUI シェル）の
選曲タイル ⋯ メニューから /usr/bin/python3 経由で起動される前提で、
標準ライブラリのみで書いてある（Air のシステム python3.9 でも動く）。

動画の手順（フェーズ4で実証した M1 パイプラインの一本化）:
    ffmpeg でフレーム分解（PNG）→ realesrgan-ncnn-vulkan で一括 SR
    → ffmpeg で H.264 再エンコード（元に音声があれば AAC で引き継ぐ）
静止画は realesrgan-ncnn-vulkan をそのまま1枚に適用する。

進捗プロトコル（stdout、1行ずつ flush）:
    PROGRESS <0.0-1.0>   全体進捗（動画: 分解 0-5% / SR 5-90% /
                         エンコード 90-100%。静止画は 0 → 1）
    DONE <出力パス>      成功時の最終行
失敗時は stderr に ERROR: ... を出して終了コード 1。

使い方:
  python3 upscale_convert.py --input IN --kind video \
      --ncnn-model realesr-animevideov3 --scale 4 --out OUT.mp4 \
      --ffmpeg /path/ffmpeg --realesrgan /path/realesrgan-ncnn-vulkan
  python3 upscale_convert.py --input IN --kind image \
      --ncnn-model realesrgan-x4plus --scale 4 --out OUT.png \
      --ffmpeg /path/ffmpeg --realesrgan /path/realesrgan-ncnn-vulkan
"""
import argparse, os, re, shutil, subprocess, sys, tempfile, threading, time


def log_progress(frac):
    if frac < 0.0:
        frac = 0.0
    if frac > 1.0:
        frac = 1.0
    sys.stdout.write("PROGRESS %.4f\n" % frac)
    sys.stdout.flush()


def fail(msg):
    sys.stderr.write("ERROR: %s\n" % msg)
    sys.stderr.flush()
    sys.exit(1)


def probe_video(ffmpeg, path):
    """ffmpeg -i の stderr から (fps, 音声有無) を取る。ffprobe 不要。"""
    p = subprocess.run([ffmpeg, "-i", path], stdout=subprocess.DEVNULL,
                       stderr=subprocess.PIPE)
    text = p.stderr.decode("utf-8", "replace")
    fps = 0.0
    m = re.search(r"(\d+(?:\.\d+)?)\s*fps", text)
    if m:
        fps = float(m.group(1))
    if fps <= 0.0:
        m = re.search(r"(\d+(?:\.\d+)?)\s*tbr", text)
        if m:
            fps = float(m.group(1))
    if fps <= 0.0:
        fps = 30.0  # 最後の保険（BGA は概ね 30fps 前提）
    return fps, ("Audio:" in text)


def count_files(d):
    try:
        return len([n for n in os.listdir(d) if n.endswith(".png")])
    except OSError:
        return 0


def run_with_dir_progress(cmd, out_dir, total, frac_lo, frac_hi, env=None):
    """cmd を実行しながら out_dir の PNG 数で進捗を出す。"""
    proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL,
                            stderr=subprocess.PIPE, env=env)
    stop = threading.Event()

    def watch():
        last = -1
        while not stop.is_set():
            n = count_files(out_dir)
            if n != last and total > 0:
                last = n
                log_progress(frac_lo + (frac_hi - frac_lo) *
                             min(1.0, n / float(total)))
            stop.wait(1.5)

    th = threading.Thread(target=watch)
    th.daemon = True
    th.start()
    _, err = proc.communicate()
    stop.set()
    th.join(timeout=3)
    if proc.returncode != 0:
        fail("command failed (%d): %s\n%s" %
             (proc.returncode, " ".join(cmd),
              err.decode("utf-8", "replace")[-2000:]))


def convert_video(a):
    fps, has_audio = probe_video(a.ffmpeg, a.input)
    work = tempfile.mkdtemp(prefix="fuekey169-upscale-",
                            dir=a.workdir or None)
    try:
        fdir = os.path.join(work, "f")
        udir = os.path.join(work, "u")
        os.makedirs(fdir)
        os.makedirs(udir)

        # 1) フレーム分解
        log_progress(0.0)
        p = subprocess.run([a.ffmpeg, "-y", "-v", "error", "-i", a.input,
                            os.path.join(fdir, "%06d.png")],
                           stderr=subprocess.PIPE)
        if p.returncode != 0:
            fail("ffmpeg frame extract failed: %s" %
                 p.stderr.decode("utf-8", "replace")[-2000:])
        total = count_files(fdir)
        if total == 0:
            fail("no frames extracted from %s" % a.input)
        log_progress(0.05)

        # 2) SR（ディレクトリ一括。出力は入力と同名で出る）
        cmd = [a.realesrgan, "-i", fdir, "-o", udir,
               "-n", a.ncnn_model, "-s", str(a.scale), "-f", "png",
               "-m", a.models_dir]
        run_with_dir_progress(cmd, udir, total, 0.05, 0.90)
        done = count_files(udir)
        if done == 0:
            fail("realesrgan produced no frames")
        log_progress(0.90)

        # 3) 再エンコード（出力先と同階層の一時ファイルへ書いて差し替える）
        out_dir = os.path.dirname(os.path.abspath(a.out))
        os.makedirs(out_dir, exist_ok=True)
        tmp_out = os.path.join(out_dir, ".upscale-tmp-%d.mp4" % os.getpid())
        cmd = [a.ffmpeg, "-y", "-v", "error",
               "-framerate", "%.5f" % fps, "-start_number", "1",
               "-i", os.path.join(udir, "%06d.png"),
               "-i", a.input,
               "-map", "0:v:0", "-map", "1:a?",
               # 同梱 ffmpeg は LGPL 構成で libx264 が無いため
               # Apple の h264_videotoolbox を使う（-q:v 72 が
               # 従来の crf 18 相当。tools/ffmpeg/README.md）
               "-c:v", "h264_videotoolbox", "-q:v", "72",
               "-pix_fmt", "yuv420p",
               "-c:a", "aac", "-movflags", "+faststart",
               "-shortest", tmp_out]
        p = subprocess.run(cmd, stderr=subprocess.PIPE)
        if p.returncode != 0:
            try:
                os.remove(tmp_out)
            except OSError:
                pass
            fail("ffmpeg encode failed: %s" %
                 p.stderr.decode("utf-8", "replace")[-2000:])
        os.replace(tmp_out, a.out)
        log_progress(1.0)
        sys.stdout.write("DONE %s\n" % a.out)
        sys.stdout.flush()
    finally:
        if not a.keep_work:
            shutil.rmtree(work, ignore_errors=True)


def convert_image(a):
    log_progress(0.0)
    out_dir = os.path.dirname(os.path.abspath(a.out))
    os.makedirs(out_dir, exist_ok=True)
    tmp_out = os.path.join(out_dir, ".upscale-tmp-%d.png" % os.getpid())
    cmd = [a.realesrgan, "-i", a.input, "-o", tmp_out,
           "-n", a.ncnn_model, "-s", str(a.scale), "-f", "png",
           "-m", a.models_dir]
    p = subprocess.run(cmd, stdout=subprocess.DEVNULL,
                       stderr=subprocess.PIPE)
    if p.returncode != 0 or not os.path.isfile(tmp_out):
        try:
            os.remove(tmp_out)
        except OSError:
            pass
        fail("realesrgan failed (%d): %s" %
             (p.returncode, p.stderr.decode("utf-8", "replace")[-2000:]))
    os.replace(tmp_out, a.out)
    log_progress(1.0)
    sys.stdout.write("DONE %s\n" % a.out)
    sys.stdout.flush()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--input", required=True)
    ap.add_argument("--kind", choices=["video", "image"], required=True)
    ap.add_argument("--ncnn-model", required=True,
                    help="realesrgan-ncnn-vulkan の -n 名")
    ap.add_argument("--scale", type=int, required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--ffmpeg", required=True)
    ap.add_argument("--realesrgan", required=True)
    ap.add_argument("--models-dir",
                    help="既定は realesrgan バイナリと同じ階層の models/")
    ap.add_argument("--workdir", help="作業ディレクトリの親（既定は TMPDIR）")
    ap.add_argument("--keep-work", action="store_true")
    a = ap.parse_args()

    if not os.path.isfile(a.input):
        fail("input not found: %s" % a.input)
    if not os.path.isfile(a.ffmpeg):
        fail("ffmpeg not found: %s" % a.ffmpeg)
    if not os.path.isfile(a.realesrgan):
        fail("realesrgan not found: %s" % a.realesrgan)
    if not a.models_dir:
        a.models_dir = os.path.join(
            os.path.dirname(os.path.abspath(a.realesrgan)), "models")
    if not os.path.isdir(a.models_dir):
        fail("models dir not found: %s" % a.models_dir)

    t0 = time.time()
    if a.kind == "video":
        convert_video(a)
    else:
        convert_image(a)
    sys.stdout.write("ELAPSED %.1f\n" % (time.time() - t0))
    sys.stdout.flush()
    return 0


if __name__ == "__main__":
    sys.exit(main())
