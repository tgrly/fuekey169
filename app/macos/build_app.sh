#!/bin/sh
# FUEKEY169.app の組み立て（フェーズ2）
#
#   ./build_app.sh           swift build (release) して FUEKEY169.app を作る
#   ./build_app.sh debug     debug ビルドで作る
#
# 署名・公証は現時点ではしない（ad-hoc 署名も付けない）。
# GitHub リリース配布を想定し、実行に必要な外部ツール
# （ffmpeg LGPL ビルド、Real-ESRGAN、ロゴ生成ランタイム）は
# .app へ同梱してユーザーの追加インストールを不要にする。
# 同梱物のライセンスは THIRD-PARTY-LICENSES.md と
# Resources/licenses/ 配下にまとめる。
#
# C コアの取り込み: 正本（../../src/{core,library,render,platform}）を
# 編集せず、ビルド時に Sources/CFuekeyCore/headers_gen/（ヘッダ）と
# src_gen/（ソース）へ生成コピーし、SwiftPM に別々の翻訳単位として
# コンパイルさせる。SDL2 は自前ビルドの prefix を参照し、出来上がった
# .app には libSDL2 を Contents/Frameworks へ同梱して相対 rpath で
# 読むようにする（prefix が消えてもアプリ単体で起動できるように）。
set -e
cd "$(dirname "$0")"

CONFIG="${1:-release}"
APP="FUEKEY169.app"
BIN=".build/$CONFIG/FUEKEY169"
SDL_PREFIX="${FUEKEY169_SDL2_PREFIX:-$HOME/fuekey169-build/sdl2-prefix}"
export FUEKEY169_SDL2_PREFIX="$SDL_PREFIX"

echo "== generate bridge headers (from src/core, src/library, src/render, src/platform)"
GEN="Sources/CFuekeyCore/headers_gen"
rm -rf "$GEN"
mkdir -p "$GEN"
for h in bms.h bmson.h judge.h sjis.h sjis_table.h player.h rewind.h \
         sound.h loadprog.h pathutil.h devhooks.h; do
    cp "../../src/core/$h" "$GEN/$h"
done
for h in library.h config.h i18n.h score.h favorites.h playlist.h; do
    cp "../../src/library/$h" "$GEN/$h"
done
for h in bga.h fontjp.h movie.h fx.h; do
    cp "../../src/render/$h" "$GEN/$h"
done
for h in fontpath.h game.h keycfg.h movie_avf.h; do
    cp "../../src/platform/$h" "$GEN/$h"
done
cp "../../src/render/playview.h" "$GEN/playview.h"
cp "../../src/core/third_party/stb_truetype.h" "$GEN/stb_truetype.h"

echo "== generate bridge sources (src_gen)"
SRC="Sources/CFuekeyCore/src_gen"
rm -rf "$SRC"
mkdir -p "$SRC/third_party"
for f in bms.c bmson.c judge.c sjis.c player.c rewind.c sound.c pathutil.c; do
    cp "../../src/core/$f" "$SRC/$f"
done
for f in loadprog.c fontpath.c game.c keycfg.c; do
    cp "../../src/platform/$f" "$SRC/$f"
done
for f in bga.c fontjp.c stb_truetype_impl.c playview.c fx.c movie.c \
         pl_mpeg_impl.c; do
    cp "../../src/render/$f" "$SRC/$f"
done
cp "../../src/platform/movie_avf.m" "$SRC/movie_avf.m"
for f in library.c config.c i18n.c favorites.c playlist.c score.c; do
    cp "../../src/library/$f" "$SRC/$f"
done
cp "../../src/core/third_party/stb_vorbis.c" "$SRC/third_party/stb_vorbis.c"
cp "../../src/core/third_party/qoa.h" "$SRC/third_party/qoa.h"
cp "../../src/core/third_party/stb_image.h" "$SRC/third_party/stb_image.h"
cp "../../src/core/third_party/pl_mpeg.h" "$SRC/third_party/pl_mpeg.h"

echo "== swift build ($CONFIG)"
# 開発用フック（生成映像ベンチ・開発ツリー探索パス・環境変数
# による直接プレイ等と、C コア側のチューニング／テスト用
# 環境変数 FUEKEY_SND_* 等）は debug ビルドでは自動で有効。
# release でも計測したい場合は
# FUEKEY169_DEV_HOOKS=1 ./build_app.sh で有効化できる。
# 既定の release（配布）ビルドでは無効になる。
# Swift 側は DEBUG / FUEKEY169_DEV_HOOKS、C 側は
# FUEKEY169_DEV_HOOKS 定義で切り替える（src/core/devhooks.h）
SWIFT_FLAGS=""
if [ "$CONFIG" = "debug" ] || [ "${FUEKEY169_DEV_HOOKS:-0}" = "1" ]; then
    SWIFT_FLAGS="-Xswiftc -DFUEKEY169_DEV_HOOKS -Xcc -DFUEKEY169_DEV_HOOKS"
    echo "dev hooks: enabled ($CONFIG)"
fi
swift build -c "$CONFIG" $SWIFT_FLAGS

echo "== assemble $APP"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources" \
         "$APP/Contents/Frameworks"
cp "$BIN" "$APP/Contents/MacOS/FUEKEY169"
cp Resources/Info.plist "$APP/Contents/Info.plist"
# アプリアイコン（2026-12-10 本人決定: 既定=AG（ライト）、
# 実行時のダークモード連動切替用に BA も単体 PNG で同梱する。
# .appiconset と icns の生成は tools/appicon/make_appicon.py）
cp Resources/AppIcon.icns "$APP/Contents/Resources/AppIcon.icns"
cp Resources/AppIcon.appiconset/icon_512x512@2x.png \
   "$APP/Contents/Resources/AppIcon-Light.png"
cp Resources/AppIcon-Dark.appiconset/icon_512x512@2x.png \
   "$APP/Contents/Resources/AppIcon-Dark.png"
echo "bundled: AppIcon.icns (AG) + AppIcon-Light/Dark.png"
# タイトル画面のロゴ（透明背景版アイコン v3、2026-12-10 本人決定で
# 小見出しテキストから差し替え。素材の正本は assets/mock/
# title-icon-transparent/fuekey169-title-icon-transparent.png。
# ダークモード用に白版 TitleIcon-Dark.png も同梱し、設定の
# dark_mode で切り替える（2026-12-10 本人指示））
cp Resources/TitleIcon.png "$APP/Contents/Resources/TitleIcon.png"
cp Resources/TitleIcon-Dark.png "$APP/Contents/Resources/TitleIcon-Dark.png"
echo "bundled: TitleIcon.png + TitleIcon-Dark.png (title screen logo)"
# アイコンフォント（Material Symbols Outlined、Apache License 2.0。
# 使うグリフだけにサブセット化＋FILL 0/1 の静的インスタンス化
# したもの。生成手順は tools/iconfont/README.md）とライセンス表記
cp Resources/MaterialSymbolsOutlined.ttf \
   Resources/MaterialSymbolsOutlined-Filled.ttf \
   Resources/LICENSE-MaterialSymbols.txt \
   "$APP/Contents/Resources/"
echo "bundled: Material Symbols icon fonts + license"
# アップスケール変換の実行体（選曲 ⋯ メニューから python3 で起動する）
cp "../../tools/upscale/upscale_convert.py" \
   "$APP/Contents/Resources/upscale_convert.py"
# 動画BGA自動変換／アップスケール再エンコード用の ffmpeg 同梱。
# LGPL 構成の自前ビルド（tools/ffmpeg/build_ffmpeg_lgpl.sh で
# 再現可能。libx264 は含まず、H.264 は h264_videotoolbox）。
# ビルド機にステージングがあれば Resources へ入れ、ライセンス
# 文も併せて同梱する。無ければ警告のみ（実行時は環境変数
# FUEKEY169_FFMPEG や既知パスから解決する）
FFMPEG_DIR="${FUEKEY169_FFMPEG_DIR:-$HOME/fuekey169-build/release-staging/ffmpeg-lgpl}"
if [ -x "$FFMPEG_DIR/ffmpeg" ]; then
    cp "$FFMPEG_DIR/ffmpeg" "$APP/Contents/Resources/ffmpeg"
    chmod +x "$APP/Contents/Resources/ffmpeg"
    mkdir -p "$APP/Contents/Resources/licenses/ffmpeg"
    cp "$FFMPEG_DIR/COPYING.LGPLv2.1" "$FFMPEG_DIR/ffmpeg-LICENSE.md" \
       "$APP/Contents/Resources/licenses/ffmpeg/"
    echo "bundled: ffmpeg LGPL build (from $FFMPEG_DIR)"
else
    echo "WARNING: ffmpeg not found at $FFMPEG_DIR/ffmpeg (video auto-convert will rely on external resolution)"
fi
# AI アップスケール（Real-ESRGAN ncnn-vulkan）の同梱。
# ステージング（バイナリ＋realesr-animevideov3-x2 モデル＋
# ライセンス文）を Resources/realesrgan/ へ入れる。バイナリは
# universal なので arm64 へ thin 化する（本体は arm64 専用）。
# モデルはバイナリ隣の models/ に置かれ、upscale_convert.py の
# 既定解決がそのまま効く。無ければ警告のみ
REALESRGAN_DIR="${FUEKEY169_REALESRGAN_DIR:-$HOME/fuekey169-build/release-staging/realesrgan}"
if [ -x "$REALESRGAN_DIR/realesrgan-ncnn-vulkan" ]; then
    mkdir -p "$APP/Contents/Resources/realesrgan"
    cp -R "$REALESRGAN_DIR/models" "$REALESRGAN_DIR/licenses" \
          "$REALESRGAN_DIR/NOTICE.txt" \
          "$APP/Contents/Resources/realesrgan/"
    lipo -thin arm64 "$REALESRGAN_DIR/realesrgan-ncnn-vulkan" \
         -output "$APP/Contents/Resources/realesrgan/realesrgan-ncnn-vulkan"
    chmod +x "$APP/Contents/Resources/realesrgan/realesrgan-ncnn-vulkan"
    echo "bundled: realesrgan-ncnn-vulkan + realesr-animevideov3-x2 (from $REALESRGAN_DIR)"
else
    echo "WARNING: realesrgan not found at $REALESRGAN_DIR (upscale will rely on external resolution)"
fi
# 本体のライセンス（GPL-3.0）とサードパーティライセンスのまとめ、
# SDL2 のライセンス文
if [ -f "../../LICENSE" ]; then
    cp "../../LICENSE" "$APP/Contents/Resources/LICENSE"
    echo "bundled: LICENSE (GPL-3.0)"
fi
if [ -f "../../THIRD-PARTY-LICENSES.md" ]; then
    cp "../../THIRD-PARTY-LICENSES.md" \
       "$APP/Contents/Resources/THIRD-PARTY-LICENSES.md"
    echo "bundled: THIRD-PARTY-LICENSES.md"
fi
if [ -f "Resources/LICENSE-SDL2.txt" ]; then
    cp "Resources/LICENSE-SDL2.txt" "$APP/Contents/Resources/"
    echo "bundled: LICENSE-SDL2.txt"
fi
# 曲名ロゴ生成（BGA 素材が無い曲のサムネイル／ホバー GIF）の同梱。
# スクリプト＋フォント21書体は常時入れる。生成ランタイム
# （CPython + Pillow/numpy）はビルド機にあれば丸ごと入れ、無ければ
# 警告のみ（実行時は環境変数 FUEKEY169_LOGOGEN_PYTHON や開発パス
# から解決する。LogoGenTools と同じ流儀）
mkdir -p "$APP/Contents/Resources/logogen"
cp "../../tools/logogen/make_title_logos.py" \
   "$APP/Contents/Resources/logogen/make_title_logos.py"
cp -R "../../tools/logogen/fonts" "$APP/Contents/Resources/logogen/fonts"
echo "bundled: logogen script + fonts"
LOGOGEN_RT="${FUEKEY169_LOGOGEN_RUNTIME:-$HOME/fuekey169-build/logogen-runtime}"
if [ -x "$LOGOGEN_RT/bin/python3" ]; then
    cp -R "$LOGOGEN_RT" "$APP/Contents/Resources/logogen-runtime"
    echo "bundled: logogen-runtime (from $LOGOGEN_RT)"
else
    echo "WARNING: logogen-runtime not found at $LOGOGEN_RT (logo generation will rely on external resolution)"
fi
# zidoeizo 生成映像（BGA 無し譜面用）の同梱。JS 本体（無改変）＋
# ホストスクリプト＋フォント32書体を Resources/zidoeizo/ 配下へ入れる。
# 実行時の解決は ZidoeizoResources（環境変数 → 同梱 → 開発ツリー）
mkdir -p "$APP/Contents/Resources/zidoeizo/js" \
         "$APP/Contents/Resources/zidoeizo/fonts"
cp "../../tools/zidoeizo/host.js" \
   "$APP/Contents/Resources/zidoeizo/host.js"
cp ../../tools/zidoeizo/js/*.js "$APP/Contents/Resources/zidoeizo/js/"
# フォント32書体は Google Fonts (SIL OFL 1.1) で、ライセンス原文と
# あわせてリポジトリに同梱されている。無ければ警告して続行する
# （その場合、生成映像はフォント未登録で無効化される）
if ls ../../assets/fonts/gb/*.ttf >/dev/null 2>&1; then
    cp ../../assets/fonts/gb/*.ttf "$APP/Contents/Resources/zidoeizo/fonts/"
    if ls ../../assets/fonts/gb/licenses/*-OFL.txt >/dev/null 2>&1; then
        mkdir -p "$APP/Contents/Resources/zidoeizo/fonts/licenses"
        cp ../../assets/fonts/gb/licenses/*-OFL.txt \
           "$APP/Contents/Resources/zidoeizo/fonts/licenses/"
        [ -f ../../assets/fonts/gb/licenses/README.md ] && \
            cp ../../assets/fonts/gb/licenses/README.md \
               "$APP/Contents/Resources/zidoeizo/fonts/licenses/"
        echo "bundled: zidoeizo js + host.js + fonts + font licenses"
    else
        echo "WARNING: font licenses not found (fonts bundled without licenses)"
    fi
else
    echo "WARNING: assets/fonts/gb not found (zidoeizo fonts not bundled)"
fi

printf 'APPL????' > "$APP/Contents/PkgInfo"

echo "== bundle SDL2 (from $SDL_PREFIX)"
DYLIB="$(ls "$SDL_PREFIX"/lib/libSDL2-2.0.*.dylib 2>/dev/null | head -1)"
if [ -n "$DYLIB" ]; then
    BASE="$(basename "$DYLIB")"
    cp -L "$DYLIB" "$APP/Contents/Frameworks/$BASE"
    install_name_tool -id "@rpath/$BASE" "$APP/Contents/Frameworks/$BASE"
    # 実行ファイル内の SDL 参照を @rpath へ付け替える
    for ref in $(otool -L "$APP/Contents/MacOS/FUEKEY169" | \
                 awk '{print $1}' | grep -F "$SDL_PREFIX" || true); do
        install_name_tool -change "$ref" "@rpath/$BASE" \
            "$APP/Contents/MacOS/FUEKEY169"
    done
    install_name_tool -add_rpath "@executable_path/../Frameworks" \
        "$APP/Contents/MacOS/FUEKEY169" 2>/dev/null || true
    echo "bundled: $BASE"
else
    echo "WARNING: libSDL2 not found under $SDL_PREFIX/lib (app will rely on rpath at runtime)"
fi

echo "built: $APP"
