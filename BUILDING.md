# FUEKEY169 をビルドする

macOS（Apple Silicon）上で `FUEKEY169.app` をビルドする手順です。
コア（C コード）の検証だけなら Linux でも `make check` が通ります
（末尾参照）。

## 前提

- Apple Silicon 搭載 Mac（M1 以降）
- macOS 13.0 以降
- Xcode（または Command Line Tools）— Swift ツールチェーンが必要です

アプリ本体のビルドは次の1コマンドです。

```sh
cd app/macos
./build_app.sh          # FUEKEY169.app ができる
open FUEKEY169.app
```

開発用フック（生成映像の描画ベンチ、開発ツリーへの
リソース探索パス、環境変数による直接プレイ・起動画面指定・
アップスケール確認・リザルト後自動終了と、C コア側の
チューニング／テスト用環境変数 `FUEKEY_SND_*`、
`FUEKEY_QOACACHE_DIR`、`FUEKEY169_FONT` /
`FUEKEY169_FONT_BOLD`、`FUEKEY169_PLAY_LOG`、
`FUEKEY169_UPSCALE_CACHE`）は、既定の
release（配布）ビルドでは無効です。`./build_app.sh debug` では
自動で有効になり、release でも計測したい場合は
`FUEKEY169_DEV_HOOKS=1 ./build_app.sh` で有効化できます。
`make check` のテストビルドでは常に有効です。

ただし、clone 直後のリポジトリには同梱物の一部が含まれていません。
下記の前提物をあらかじめ用意して配置してください。SDL2 は
**必須**で、無ければビルドが失敗します。残りの3点（ffmpeg、
Real-ESRGAN、ロゴ生成ランタイム）は、
無ければ警告が出るだけで
ビルドは通り、該当機能は実行時の外部解決（環境変数や既知パスからの
探索）に落ちます。配布用 zip と同じ構成にしたい場合は、3点すべてを
用意してください。生成映像用フォントはリポジトリに同梱されています。

## 前提物と配置

### 1. SDL2 2.30.0（入力・描画・サウンド）

SDL2 2.30.0 を deployment target 13.0 でビルドし、prefix に
インストールします。既定の prefix は `~/fuekey169-build/sdl2-prefix`
で、環境変数 `FUEKEY169_SDL2_PREFIX` で変更できます。

```sh
# SDL2 2.30.0 のソースを取得して展開したディレクトリで
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 \
  -DCMAKE_INSTALL_PREFIX="$HOME/fuekey169-build/sdl2-prefix"
cmake --build build
cmake --install build
```

`build_app.sh` はこの prefix の `lib/libSDL2-2.0.*.dylib` を
`.app` の `Contents/Frameworks` へ同梱します。SDL2 が無いと
ビルドは失敗します。

### 2. ffmpeg（動画 BGA の自動変換）

LGPL 構成の ffmpeg を同梱スクリプトでビルドします。

```sh
tools/ffmpeg/build_ffmpeg_lgpl.sh
```

成果物は既定で
`~/fuekey169-build/release-staging/ffmpeg-lgpl/ffmpeg`
（ライセンス文 `COPYING.LGPLv2.1` と構成記録 `ffmpeg-LICENSE.md` を
同じディレクトリに置く）に作られ、`build_app.sh` が `.app` へ
同梱します。配置先は環境変数 `FUEKEY169_FFMPEG_DIR` で変更できます。
構成の詳細は `tools/ffmpeg/README.md` を参照してください。
無ければ警告のみで、動画変換は外部の ffmpeg 解決に落ちます。

### 3. Real-ESRGAN（BGA の AI アップスケール）

upstream の
[realesrgan-ncnn-vulkan](https://github.com/xinntao/Real-ESRGAN-ncnn-vulkan)
の macOS 版バイナリと、モデル `realesr-animevideov3-x2`、ライセンス文を
次の構成で配置します。既定の配置先は
`~/fuekey169-build/release-staging/realesrgan/` で、環境変数
`FUEKEY169_REALESRGAN_DIR` で変更できます。

```
realesrgan/
  realesrgan-ncnn-vulkan      # macOS 版バイナリ（universal 可。
                              # build_app.sh が arm64 へ thin 化）
  models/                     # realesr-animevideov3-x2 の
                              # .param / .bin
  licenses/                   # 各成分のライセンス原文
  NOTICE.txt                  # 出所・ハッシュ・対応表
```

無ければ警告のみで、アップスケールは外部解決に落ちます。

### 4. logogen-runtime（曲名ロゴ生成）

[python-build-standalone](https://github.com/astral-sh/python-build-standalone)
の CPython 3.12（Apple Silicon 向け）に Pillow と NumPy を入れた
ランタイムを、既定で `~/fuekey169-build/logogen-runtime` に配置します。
環境変数 `FUEKEY169_LOGOGEN_RUNTIME` で変更できます。
`bin/python3` が実行でき、`PIL` と `numpy` が import できる状態に
してください。

無ければ警告のみで、ロゴ生成は外部の Python 解決に落ちます。

### 5. 生成映像（ZIDOEIZO）用フォント

BGA が無い譜面への生成映像で使うフォント32書体は、
`assets/fonts/gb/` にライセンス原文（`assets/fonts/gb/licenses/`、
SIL Open Font License 1.1）とあわせてリポジトリに同梱されています。
追加の配置は不要です。生成映像の JS 本体とホストスクリプトは
`tools/zidoeizo/` に同梱されています。

フォントを削除した場合は警告のみでビルドは通り、その場合アプリの
生成映像はフォント未登録のため無効化されます。

## コア検証（make check）

リポジトリ直下で次を実行します。SDL2 の pkg-config が必要です
（システムに SDL2 開発パッケージを入れるか、`PKG_CONFIG_PATH` で
SDL2 の `.pc` ファイルがあるディレクトリを指定してください）。

```sh
make check
```

同梱フィクスチャ（`tests/fixtures/`）のみで通ります。任意の外部
実曲テスト（実譜面フォルダや外部テスト素材がある場合のみ実行される
項目）は、ファイルが存在するときだけ自動で追加実行されます。
外部素材の場所は環境変数 `MIYOO_CHARTS` / `MIYOO_TESTS` で
上書きできます。
