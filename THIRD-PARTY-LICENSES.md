# Third-Party Licenses

FUEKEY169 本体は GNU General Public License v3.0（GPL-3.0、
Copyright (C) 2026 tigerlily (tgrly)。原文はリポジトリ直下の `LICENSE`、
.app 内では `Contents/Resources/LICENSE`）で公開する。
名前・ロゴの使用には許可が必要（詳細は `README.md` の
ライセンス節）。本ファイルはそれとは別に、同梱・利用する
第三者ソフトウェアと素材のライセンスをまとめる。

ライセンス原文の置き場所は、配布物（.app）とリポジトリで異なる。
各項目の「原文」は、特に断らない限り **.app 内**
（`Contents/Resources/` 配下）のパスを指す。ffmpeg /
Real-ESRGAN / CPython 等の実行体とそのライセンス原文は
リポジトリには含まれず、ビルド時に外部から配置して .app へ
同梱する（手順は `BUILDING.md`）。リポジトリ側で辿れるのは、
`tools/` 配下の構成・入手元の記録（ffmpeg は `tools/ffmpeg/`、
アイコンフォントは `tools/iconfont/`、ロゴ用フォントは
`tools/logogen/fonts/licenses/`）と、ソース同梱物
（`src/core/third_party/`）および `app/macos/Resources/` の
ライセンス文である。

## ライブラリ / 実行体

### SDL2 2.30.0
- 用途: 入力・描画・サウンド（`Contents/Frameworks/libSDL2-2.0.0.dylib`）
- ライセンス: zlib License
- 原文: `LICENSE-SDL2.txt`（Resources 直下／リポジトリ
  `app/macos/Resources/LICENSE-SDL2.txt`）
- Copyright (C) 1997-2024 Sam Lantinga

### ffmpeg 9.1（LGPL 構成の自前ビルド）
- 用途: 動画 BGA の自動変換、アップスケール再エンコード
  （`Contents/Resources/ffmpeg`、別プロセスとして実行）
- ライセンス: GNU Lesser General Public License v2.1 or later
- 原文（.app 内）: `Contents/Resources/licenses/ffmpeg/COPYING.LGPLv2.1`
  と `Contents/Resources/licenses/ffmpeg/ffmpeg-LICENSE.md`
  （構成・入手元の記録。リポジトリ側の記録は下記 `tools/ffmpeg/`）
- 対応ソース: ffmpeg.org の公式 tarball（無改変）。
  バージョン・SHA-256・ビルド手順はリポジトリの
  `tools/ffmpeg/README.md` と `tools/ffmpeg/build_ffmpeg_lgpl.sh`
- H.264 エンコードは Apple の VideoToolbox 経由

### Real-ESRGAN / realesrgan-ncnn-vulkan
- 用途: BGA の AI アップスケール
  （`Contents/Resources/realesrgan/`、別プロセスとして実行。
  モデルは realesr-animevideov3-x2 のみ同梱）
- ライセンス:
  - Real-ESRGAN 本体・モデル重み: BSD-3-Clause
    （Copyright (c) 2021, Xintao Wang）
  - realesrgan-ncnn-vulkan: MIT（Copyright (c) 2021 Xintao Wang。
    realsr-ncnn-vulkan の MIT、Copyright (c) 2019 nihui を含む）
  - ncnn: BSD-3-Clause（Tencent）
  - 静的リンク成分 MoltenVK / SPIRV-Cross / SPIRV-Tools: Apache-2.0、
    glslang: 複合ライセンス、libwebp: BSD-3-Clause
- 原文（.app 内）: `Contents/Resources/realesrgan/licenses/` 配下の
  各 LICENSE ファイルと `Contents/Resources/realesrgan/NOTICE.txt`
  （出所・ハッシュ・対応表。リポジトリには含まれず、配置手順は
  `BUILDING.md` を参照）

### CPython 3.12.16 / Pillow 13.0.0 / NumPy 2.5.5
- 用途: 曲名ロゴ生成とアップスケール変換スクリプトの実行
  （`Contents/Resources/logogen-runtime/`）
- ライセンス: PSF License（CPython）、MIT-CMU（Pillow）、
  BSD 系（NumPy）
- 原文（.app 内）: ランタイム内に同梱
  （`Contents/Resources/logogen-runtime/lib/python3.12/LICENSE.txt`、
  `Contents/Resources/logogen-runtime/` 配下の
  `site-packages/pillow-13.0.0.dist-info/licenses/LICENSE`、
  `site-packages/numpy-2.5.5.dist-info/licenses/` 配下。
  リポジトリには含まれず、配置手順は `BUILDING.md` を参照）

### stb_image / stb_image_write / stb_truetype / stb_vorbis
- 用途: 画像読み込み、フォント描画、OGG Vorbis デコード
  （`src/core/third_party/` にソース同梱）
- ライセンス: MIT / Public Domain (Unlicense) のデュアル
- Copyright (c) 2017 Sean Barrett
- 原文: 各ファイル末尾に全文を保持

### pl_mpeg / QOA
- 用途: MPEG-1 動画デコード、キー音デコード
  （`src/core/third_party/pl_mpeg.h`、`qoa.h`）
- ライセンス: MIT（SPDX-License-Identifier: MIT）
- Copyright: Dominic Szablewski（QOA は Copyright (c) 2023）
- MIT ライセンス本文:

```
Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

### ZIDOEIZO（生成映像）
- 用途: 土台 BGA が無い譜面への生成映像のリアルタイム描画
  （`Contents/Resources/zidoeizo/`。JS 本体は無改変で同梱し、
  JavaScriptCore 上で実行する）
- 著作権: Copyright (C) 2026 tigerlily (tgrly)。
  Powered by GOT TO BE REAL, ZIDOEIZO
- ライセンス: 本体と同じ GPL-3.0（リポジトリ `tools/zidoeizo/`）
- 生成映像用フォント32書体は下記「Google Fonts 32 書体
  （生成映像用）」のとおり

## フォント / アイコン

### Material Symbols Outlined（サブセット）
- 用途: 画面アイコン（`MaterialSymbolsOutlined.ttf` ほか）
- ライセンス: Apache License 2.0
- 原文: `LICENSE-MaterialSymbols.txt`（.app 内は
  `Contents/Resources/` 直下、リポジトリでは
  `app/macos/Resources/LICENSE-MaterialSymbols.txt`）
- 備考: 使用グリフのみにサブセット化し、FILL 0/1 の静的
  インスタンス化を行っている（改変の明示。生成手順は
  リポジトリの `tools/iconfont/README.md`）

### Google Fonts 21 書体（曲名ロゴ生成用）
- 書体: Anton / Archivo Black / Bebas Neue / Alfa Slab One /
  Michroma / Monoton / Bangers / Bungee / Rubik Mono One /
  Wallpoet / Zen Dots / Pirata One / Righteous / DotGothic16 /
  Kaisei Decol / Zen Maru Gothic / Shippori Mincho B1 /
  Train One / Zen Tokyo Zoo / M PLUS Rounded 1c / Zen Old Mincho
- ライセンス: SIL Open Font License 1.1
- 原文: `logogen/fonts/licenses/` 配下に書体ごとの
  `<書体名>-OFL.txt`（著作権表示＋本文。.app 内は
  `Contents/Resources/logogen/fonts/licenses/`、リポジトリでは
  `tools/logogen/fonts/licenses/`）。取得元は
  同ディレクトリの `README.md` に記録
- 書体自体は改変していない（サブセット化もしていない）

### Google Fonts 32 書体（生成映像用）
- 書体: Anton / Antonio / Archivo Black / Archivo /
  Libre Barcode 39 / Barlow Condensed / Bebas Neue /
  Big Shoulders Display / Bowlby One / Bungee Outline /
  DM Serif Display / Flow Block / Flow Circular / Inter Tight /
  JetBrains Mono / Josefin Sans / Major Mono Display / Monoton /
  M PLUS 1p / Oswald / Rampart One / Redacted / RocknRoll One /
  Rubik Glitch / Rubik Mono One / Shippori Mincho B1 /
  Silkscreen / Space Mono / Syne / Train One / Unbounded /
  Zen Kaku Gothic New
- 用途: 土台 BGA が無い譜面への生成映像（ZIDOEIZO）の文字描画
  （`Contents/Resources/zidoeizo/fonts/`、リポジトリでは
  `assets/fonts/gb/`）
- ライセンス: SIL Open Font License 1.1（全32書体。
  2026-12-19 に Google Fonts 公式リポジトリ `google/fonts` の
  `ofl/<family>/OFL.txt` とフォント内の著作権表示を照合して確認）
- 原文: `zidoeizo/fonts/licenses/` 配下に書体ごとの
  `<ファイル名>-OFL.txt`（.app 内は
  `Contents/Resources/zidoeizo/fonts/licenses/`、リポジトリでは
  `assets/fonts/gb/licenses/`）。取得元とハッシュは同ディレクトリの
  `README.md` に記録
- 備考: フォントファイルはサブセット（ラテン系は cmap 約200字、
  日本語系は約3,400字）であり、フルセットではない。
  Reserved Font Name の宣言がある書体は Bowlby One /
  Josefin Sans / Monoton と、DM Serif Display（'Source' のみ）

## OS 標準フレームワーク

AVFoundation 等の macOS 標準フレームワークは再配布対象ではない。
UI 描画フォントも同梱せず OS 標準を参照する。
