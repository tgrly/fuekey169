#!/bin/sh
# FUEKEY169 同梱用 ffmpeg（LGPL 構成）の再現ビルドスクリプト。
#
# 目的: libx264 等の GPL / nonfree 部品を含まない ffmpeg を自前ビルドし、
#       H.264 エンコードは macOS 標準の VideoToolbox
#       （h264_videotoolbox）に任せる。これによりバイナリ全体は
#       LGPL v2.1+（ffmpeg 本体の既定ライセンス）で配布できる。
#
# 用途（この構成がカバーする範囲）:
#   1. 動画BGA自動変換（CoreVideoConvert.swift）:
#      mpg/mpeg/m1v/m2v/mp4/m4v/avi/wmv/mov/webm/mkv（bga.c の動画拡張子）
#      → -an -c:v h264_videotoolbox -pix_fmt yuv420p
#        -movflags +faststart の mp4
#   2. アップスケール（tools/upscale/upscale_convert.py）:
#      入力動画 → PNG 連番分解（image2 muxer / png encoder）
#      PNG 連番＋元音声 → h264_videotoolbox + aac の mp4
#      probe は ffmpeg -i の stderr 解析（ffprobe は同梱しない）
#
# 使い方（Apple Silicon Mac 上で実行）:
#   sh build_ffmpeg_lgpl.sh
# 環境変数で上書き可能:
#   FFMPEG_VERSION   既定 9.1（ffmpeg.org 安定版 tarball）
#   FFMPEG_SHA256    tarball の sha256（バージョンを変えたら要更新）
#   WORK_DIR         既定 ~/fuekey169-build/ffmpeg-lgpl-build
#   OUT_BIN          既定 ~/fuekey169-build/release-staging/ffmpeg-lgpl/ffmpeg
#
# 注意:
#   - 既存の ffmpeg バイナリ（realesrgan/ffmpeg-mac 等）は上書きしない。
#     出力先は OUT_BIN のみ。
#   - --enable-gpl / --enable-version3 / --enable-nonfree は付けない。
#     外部ライブラリも一切リンクしない（システムの zlib と
#     VideoToolbox 等の Apple フレームワークのみ）。
#   - 最低 OS はアプリの deployment target に合わせ macOS 13.0。
set -eu

FFMPEG_VERSION="${FFMPEG_VERSION:-9.1}"
FFMPEG_SHA256="${FFMPEG_SHA256:-a7a5c7219a9232e2017f7584922b50e96c1d6d7b55737184f94e394a229d13c7}"
WORK_DIR="${WORK_DIR:-$HOME/fuekey169-build/ffmpeg-lgpl-build}"
OUT_BIN="${OUT_BIN:-$HOME/fuekey169-build/release-staging/ffmpeg-lgpl/ffmpeg}"
TARBALL="ffmpeg-${FFMPEG_VERSION}.tar.gz"
URL="https://ffmpeg.org/releases/${TARBALL}"
SRC_DIR="${WORK_DIR}/ffmpeg-${FFMPEG_VERSION}"

mkdir -p "$WORK_DIR" "$(dirname "$OUT_BIN")"
cd "$WORK_DIR"

if [ ! -f "$TARBALL" ]; then
    echo "downloading $URL"
    curl -fL --retry 2 -o "$TARBALL" "$URL"
fi
echo "${FFMPEG_SHA256}  ${TARBALL}" | shasum -a 256 -c -

if [ ! -d "$SRC_DIR" ]; then
    tar xzf "$TARBALL"
fi
cd "$SRC_DIR"
if [ -f config.h ]; then
    make distclean >/dev/null 2>&1 || true
fi

# --- コンポーネント選定 -------------------------------------------------
# デコーダ: 動画拡張子のコンテナに入り得る映像・音声コーデック。
#   映像: mpeg1/2（mpg）, mpeg4/msmpeg4（avi/mov）, wmv1/2/3・vc1（wmv）,
#         vp8/vp9・av1（webm/mkv）, h264/hevc（mp4/mov/mkv）,
#         mjpeg/prores/qtrle/svq/flv/vp6f/theora/cinepak/huffyuv（旧 avi/mov）,
#         png/bmp（静止画・フレーム分解の再入力）
#   音声: アップスケール時に aac へ再エンコードするため入力側だけ必要。
#         aac/ac3/eac3/dca/alac/flac/mp2/mp3/opus/vorbis/wmav1/2/wmapro/
#         cook/adpcm/pcm 系
DECODERS="av1,bmp,cinepak,flv,h264,hevc,huffyuv,mjpeg,mpeg1video,mpeg2video,mpeg4,msmpeg4v1,msmpeg4v2,msmpeg4v3,png,prores,qtrle,svq1,svq3,theora,vc1,vp6f,vp8,vp9,wmv1,wmv2,wmv3"
DECODERS="${DECODERS},aac,aac_latm,ac3,adpcm_ima_wav,adpcm_ms,alac,cook,dca,eac3,flac,mp2float,mp3float,opus,pcm_f32le,pcm_s16be,pcm_s16le,pcm_s24le,pcm_s32le,pcm_u8,vorbis,wmapro,wmav1,wmav2"
# エンコーダ: h264_videotoolbox（本体）, aac（音声引き継ぎ）,
#             png（フレーム分解）, wrapped_avframe（null 出力・psnr 測定用）
ENCODERS="aac,h264_videotoolbox,png,wrapped_avframe"
# デマルチプレクサ: asf=wmv, avi, matroska=webm/mkv, mov=mp4/m4v/mov,
#                   mpegps=mpg/mpeg, mpegvideo=m1v/m2v, image2=PNG連番
DEMUXERS="asf,avi,image2,matroska,mov,mpegps,mpegvideo"
# マルチプレクサ: mp4（変換出力）, image2（フレーム分解）, null（測定用）
MUXERS="image2,mp4,null"
# mpegaudio は mpg（mpegps）内の mp2/mp3 音声に必須（無いと
# "Header missing" でデコード失敗する。2026-12-10 実測）
PARSERS="aac,aac_latm,ac3,av1,bmp,cook,dca,flac,h264,hevc,mjpeg,mpegaudio,mpeg4video,mpegvideo,opus,png,prores,vc1,vp8,vp9,vorbis"
BSFS="aac_adtstoasc,extract_extradata,h264_mp4toannexb,hevc_mp4toannexb,mpeg4_unpack_bframes,vp9_superframe"
# フィルタ: scale/format（pix_fmt 変換・偶数寸法化）, transpose/hflip/vflip
#           （回転メタデータの自動回転）, pad/crop, fps, trim/atrim,
#           aresample/aformat（aac 用）, psnr/ssim（画質測定用）, null/anull
FILTERS="aformat,anull,aresample,atrim,crop,format,fps,hflip,null,pad,psnr,scale,setsar,settb,ssim,transpose,trim,vflip"
PROTOCOLS="file,pipe"

./configure \
    --arch=arm64 \
    --cc=clang \
    --extra-cflags="-mmacosx-version-min=13.0" \
    --extra-ldflags="-mmacosx-version-min=13.0" \
    --enable-static \
    --disable-shared \
    --disable-gpl \
    --disable-version3 \
    --disable-nonfree \
    --enable-videotoolbox \
    --disable-audiotoolbox \
    --disable-coreimage \
    --disable-metal \
    --disable-ffplay \
    --disable-ffprobe \
    --disable-doc \
    --disable-network \
    --disable-avdevice \
    --disable-bzlib \
    --disable-lzma \
    --disable-iconv \
    --disable-sdl2 \
    --disable-xlib \
    --enable-zlib \
    --disable-debug \
    --disable-everything \
    --enable-ffmpeg \
    --enable-decoder="$DECODERS" \
    --enable-encoder="$ENCODERS" \
    --enable-demuxer="$DEMUXERS" \
    --enable-muxer="$MUXERS" \
    --enable-parser="$PARSERS" \
    --enable-bsf="$BSFS" \
    --enable-filter="$FILTERS" \
    --enable-protocol="$PROTOCOLS"

make -j"$(sysctl -n hw.ncpu)"

# シンボル除去後に ad-hoc 署名（arm64 は署名なしでは実行できない。
# .app 同梱時はアプリ側の署名・公証で上書きされる想定）
strip -x ffmpeg
codesign --force --sign - ffmpeg

cp ffmpeg "$OUT_BIN"
chmod +x "$OUT_BIN"
# ライセンス文も成果物の隣に置く（.app 同梱時の素材）
cp COPYING.LGPLv2.1 "$(dirname "$OUT_BIN")/COPYING.LGPLv2.1"
cp LICENSE.md "$(dirname "$OUT_BIN")/ffmpeg-LICENSE.md"

echo "---- built: $OUT_BIN"
ls -l "$OUT_BIN"
shasum -a 256 "$OUT_BIN"
"$OUT_BIN" -hide_banner -version
"$OUT_BIN" -hide_banner -L
otool -L "$OUT_BIN"
