# FUEKEY169 macOS アプリ（SwiftUI シェル）

FUEKEY169 の macOS アプリ本体です。UI 層は SwiftUI シェル、
譜面解析・判定・再生・描画のコアは C コード（リポジトリ直下の
`src/`）を埋め込んでいます。配布形態は未署名・未公証の
`FUEKEY169.app` を zip で配る形です（インストール手順は
リポジトリ直下の `INSTALL.md`）。

## 構成

```
app/macos/
  Package.swift                  SwiftPM パッケージ定義
  build_app.sh                   swift build → FUEKEY169.app の組み立て
                                 （SDL2 / ffmpeg / Real-ESRGAN /
                                   ロゴ生成ランタイム等の同梱もここ）
  Resources/                     Info.plist、アプリアイコン、
                                 アイコンフォントとライセンス文など
  Sources/
    FUEKEY169/                   SwiftUI 側（タイトル・選曲タイル・
                                 プレイ・リザルト・設定・マニュアル・
                                 About、お気に入り / プレイリスト等）
    CFuekeyCore/                 C コアのブリッジ（SwiftPM の C ターゲット）
      include/core_bridge.h        ライブラリ・設定・プレイ等の API
      core_bridge.c                ブリッジ実装
      headers_gen/                 build_app.sh が src/ の正本ヘッダを
                                   生成コピーする先（.gitignore 対象）
      src_gen/                     同じく正本ソースの生成コピー先
                                   （.gitignore 対象）
```

コアの正本はリポジトリ直下の `src/{core,library,render,platform}/`
で、`build_app.sh` がビルド時に `headers_gen/` と `src_gen/` へ
コピーして SwiftPM に別々の翻訳単位としてコンパイルさせます。
生成コピーは直接編集しないでください。

## ビルド

前提物（SDL2、ffmpeg、Real-ESRGAN、ロゴ生成ランタイム）の用意と
配置は、リポジトリ直下の `BUILDING.md` を参照してください。
SDL2 は必須で、無ければビルドが失敗します。残りの3点は無ければ
警告のみでビルドは通り、該当機能は実行時の外部解決に落ちます。

```sh
cd app/macos
./build_app.sh          # FUEKEY169.app ができる
open FUEKEY169.app
```

開発用: 環境変数 `FUEKEY169_START_LIBRARY=1` で選曲画面から
起動できます。
