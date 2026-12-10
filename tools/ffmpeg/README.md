# 同梱 ffmpeg（LGPL 構成）

FUEKEY169 に同梱する ffmpeg を、GPL / nonfree 部品を含まない LGPL 構成で
自前ビルドするためのスクリプトと記録。H.264 エンコードは libx264 では
なく macOS 標準の VideoToolbox（`h264_videotoolbox`）を使う。

- ビルド: `sh build_ffmpeg_lgpl.sh`（Apple Silicon Mac 上で実行）
- 成果物（既定）: `~/fuekey169-build/release-staging/ffmpeg-lgpl/ffmpeg`
  ＋同階層に `COPYING.LGPLv2.1` / `ffmpeg-LICENSE.md`
- 既存バイナリ（`~/fuekey169-build/realesrgan/ffmpeg-mac` 等）は
  上書きしない。差し替えはコード変更と合わせて別途行う。

## 現行バイナリの状態（2026-12-10 実測、Air）

`~/fuekey169-build/realesrgan/ffmpeg-mac`:

- ffmpeg 6.0、arm64、45,568,216 bytes、minos 12.0
- configure: `--enable-gpl --enable-version3 --enable-nonfree
  --enable-libx264 --enable-libx265 --enable-libvpx ...`（外部ライブラリ多数）
- `ffmpeg -L` の出力: "This version of ffmpeg has nonfree parts compiled
  in. Therefore it is not legally redistributable."
  → そのままでは配布不可（GPL 以前に nonfree）。

## LGPL 構成の選定

ffmpeg 9.1（2026-11-20 リリース、ffmpeg.org 安定版 tarball
`ffmpeg-9.1.tar.gz`、sha256
`a7a5c7219a9232e2017f7584922b50e96c1d6d7b55737184f94e394a229d13c7`）を
`--disable-everything` から必要分だけ有効化。`--enable-gpl` /
`--enable-version3` / `--enable-nonfree` は付けず、外部ライブラリも
リンクしない（システム zlib と Apple フレームワークのみ）。
configure の判定: `License: LGPL version 2.1 or later`。

用途は2箇所（＋probe）:

1. 動画BGA自動変換（`CoreVideoConvert.swift`）: 動画拡張子
   mpg/mpeg/m1v/m2v/mp4/m4v/avi/wmv/mov/webm/mkv（`bga.c`）→ mp4
2. アップスケール（`tools/upscale/upscale_convert.py`）: PNG 連番分解、
   PNG 連番＋元音声 → mp4（aac）、probe は `ffmpeg -i` の stderr 解析

| 種別 | 有効化したもの |
|---|---|
| デコーダ（映像） | av1, bmp, cinepak, flv, h264, hevc, huffyuv, mjpeg, mpeg1video, mpeg2video, mpeg4, msmpeg4v1/2/3, png, prores, qtrle, svq1, svq3, theora, vc1, vp6f, vp8, vp9, wmv1, wmv2, wmv3 |
| デコーダ（音声） | aac, aac_latm, ac3, adpcm_ima_wav, adpcm_ms, alac, cook, dca, eac3, flac, mp2float, mp3float, opus, pcm_f32le/s16be/s16le/s24le/s32le/u8, vorbis, wmapro, wmav1, wmav2 |
| エンコーダ | h264_videotoolbox, aac, png, wrapped_avframe（null 出力・画質測定用） |
| デマルチプレクサ | asf（wmv）, avi, image2（PNG連番）, matroska（webm/mkv）, mov（mp4/m4v/mov）, mpegps（mpg/mpeg）, mpegvideo（m1v/m2v） |
| マルチプレクサ | mp4, image2, null（測定用） |
| パーサ | aac, aac_latm, ac3, av1, bmp, cook, dca, flac, h264, hevc, mjpeg, mpegaudio, mpeg4video, mpegvideo, opus, png, prores, vc1, vp8, vp9, vorbis |
| bsf | aac_adtstoasc, extract_extradata, h264_mp4toannexb, hevc_mp4toannexb, mpeg4_unpack_bframes, vp9_superframe |
| フィルタ | aformat, anull, aresample, atrim, crop, format, fps, hflip, null, pad, psnr, scale, setsar, settb, ssim, transpose, trim, vflip |
| プロトコル | file, pipe |

補足:

- `mpegaudio` パーサは必須。無いと mpg（mpegps）内の mp2 音声が
  "Header missing" でデコード失敗する（実測して追加）。
- transpose/hflip/vflip は回転メタデータ付き mov の自動回転用。
- psnr/ssim/null/wrapped_avframe は画質測定用（同梱しても小さい）。
- ffprobe/ffplay、ネットワーク、avdevice は無効。最低 OS はアプリの
  deployment target に合わせ macOS 13.0、arm64 のみ。
- `-q:v`（constant quality）は Apple Silicon でのみ有効
  （ffmpeg ソース `libavcodec/videotoolboxenc.c` の
  `vtenc_qscale_enabled`）。アプリ自体が M1 以降専用なので問題ない。

成果物（2026-12-10、Air M1 でビルド）:

- 9,310,960 bytes（現行 45,568,216 bytes の約 1/5）
- sha256 `f5e382e8882a11dc97443ac6bab6ab8230c96f77b61484fda33cd0d47286e4ea`
- リンク先は libSystem / libz / VideoToolbox / CoreFoundation /
  CoreMedia / CoreVideo / CoreServices のみ
- strip 後に ad-hoc 署名済み（配布時はアプリ側の署名で上書きする）

## 検証結果（2026-12-10、Air M1、ステージング側のみ）

### WMV → mp4（実素材 Ghost.wmv のコピー）

対象: `Ghost.wmv`（wmv3、512×512、24fps、163.8 秒、音声なし、
56MB）をステージングへコピーして変換。PSNR/SSIM は変換結果と
元 WMV のデコード結果との比較（LGPL 版の psnr/ssim フィルタ）。

フル長:

| 方式 | 時間 | 出力サイズ | PSNR | SSIM |
|---|---|---|---|---|
| 現行 libx264 crf18（preset 既定 medium） | 14.03 秒 | 26,530,273 B | 46.36 dB | 0.98883 |
| h264_videotoolbox `-q:v 72` | 4.05 秒 | 27,193,702 B（+2.5%） | 46.06 dB | 0.98693 |

30 秒区間（30 秒地点から）での `-q:v` 掃引（参考）:
q40=0.81MiB/37.70dB、q50=1.24MiB/39.76dB、q60=2.18MiB/42.41dB、
q65=2.72MiB/43.40dB、q70=4.00MiB/45.04dB、q72=4.65MiB/45.65dB、
q75=5.24MiB/46.20dB、q80=7.63MiB/47.64dB。
同区間の libx264 crf18 は 4.42MiB/45.87dB、VT 既定（q/b 指定なし）は
6.31MiB/45.61dB。→ 推奨は `-q:v 72`（crf18 とほぼ同サイズ・同画質で
約 3.5 倍速い。単一素材・単一区間の実測であり、素材により前後する）。

### PNG 連番 → mp4（aac 音声付き）

合成素材（testsrc2 512×384 30fps 6 秒＋440Hz sine、旧 ffmpeg で生成）
で `upscale_convert.py` と同じコマンド形を再現:

- probe（`ffmpeg -i` stderr から fps と `Audio:` 有無）: 取得可
- フレーム分解 `-i in %06d.png`: 180 枚成功
- 再エンコード（PNG 連番＋元音声 → VT q72 + aac）: 成功、
  h264 High / yuv420p / aac LC の mp4（1,035,178 B。
  同条件 libx264 crf18 veryfast は 761,913 B。testsrc2 は
  高精細パターンのため実 BGA より差が大きく出る）

### コンテナ網羅（合成 3 秒クリップ、旧 ffmpeg で生成 → LGPL 版で変換）

avi（mpeg4+mp3）/ webm（vp9+opus）/ mkv（h264+aac）/ mpg（mpeg2+mp2）/
mov（h264+aac）/ wmv（wmv2+wmav2）: `-an` 変換・aac 音声付き変換とも
全て成功。vc1 は旧 ffmpeg にエンコーダが無く合成できなかったため未実測
（デコーダ自体は同梱。wmv3 は Ghost.wmv で実測済み）。
奇数寸法（511×383 PNG 連番）→ VT は 510×382 に丸めて成功。

### AVFoundation 再生可否

Swift（AVURLAsset）で確認: 上記出力はいずれも `isPlayable=true`、
映像 avc1・音声 aac として認識。`-movflags +faststart` 指定時は
ボックス順 `ftyp,moov,free,mdat`（moov 先行）を確認。

## 差し替えに必要なコード変更案（未実装）

`-crf` / `-preset` は h264_videotoolbox では未知オプションで即エラーに
なる（実測）ため、エンコーダ名と合わせて置き換える。

1. `CoreVideoConvert.swift`（変換コマンド）:
   `-an -c:v libx264 -crf 18 -pix_fmt yuv420p -movflags +faststart`
   → `-an -c:v h264_videotoolbox -q:v 72 -pix_fmt yuv420p -movflags +faststart`
2. `tools/upscale/upscale_convert.py`（再エンコード）:
   `-c:v libx264 -pix_fmt yuv420p -crf 18 -preset veryfast -c:a aac`
   → `-c:v h264_videotoolbox -pix_fmt yuv420p -q:v 72 -c:a aac`
   （あわせて `-movflags +faststart` 追加を推奨。現行は無し）
3. `CoreUpscale.swift` の `UpscaleTools.ffmpegPath` は `.app` 同梱
   （Resources/ffmpeg）を見ていない（`VideoConvert.ffmpegPath` は見て
   いる）。配布形態でアップスケールも同梱 ffmpeg を使うなら、
   同梱チェックの追加が必要。
4. `build_app.sh`: `FFMPEG_SRC` の既定を
   `~/fuekey169-build/release-staging/ffmpeg-lgpl/ffmpeg` に変更し、
   ライセンス文（下記）も Resources へコピーする。
   （開発用 `tools/upscale/upscale_video.py` にも libx264 指定が
   残るが、これは .app 非同梱の開発ツール）

注意: 環境変数や既知パスで外部 ffmpeg（libx264 有無不明）が解決される
経路が残るため、引数を VT 前提に変えると、外部 ffmpeg が古い／
VideoToolbox 無効ビルドの場合に変換が失敗する。配布時は同梱を
最優先にするのが安全。

## ライセンス同梱方法

ffmpeg 本体は LGPL v2.1+（一部 MIT/X11/BSD）。アプリとは別プロセスの
実行ファイルとして同梱する形なので、以下を揃える:

- `Contents/Resources/` に `COPYING.LGPLv2.1`（LGPL 本文）と
  `ffmpeg-LICENSE.md`（ffmpeg のライセンス表記）を置く
  （ビルドスクリプトが成果物の隣に両方出力する）。
  Material Symbols の `LICENSE-MaterialSymbols.txt` と同じ流儀。
- About 画面に「ffmpeg 9.1（LGPL v2.1 or later）」の表記と
  入手元（ffmpeg.org）を追加する。
- 対応ソースの入手可能性を保つ: 無改変の公式 tarball
  （バージョン＋sha256）と本ビルドスクリプトをリポジトリに残し、
  配布時にソースの入手方法（ffmpeg.org の当該 tarball）を案内する。
- H.264 の特許ライセンスは著作権ライセンスとは別問題。
  エンコードは Apple の VideoToolbox 経由になる。
