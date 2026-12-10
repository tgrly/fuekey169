# アイコンフォント（Material Symbols）のサブセット生成

画面アイコンは、Google の Material Symbols Outlined
（Apache License 2.0）を単色で描く。

同梱フォントは可変フォント（約10.7MB）をそのまま入れず、
`make_subset.py` で実際に使うグリフ（46種）だけにサブセット化し、
FILL 0 / FILL 1（wght 400 / GRAD 0 / opsz 24 の
インスタンス）の静的フォント2本に変換したもの:

- `app/macos/Resources/MaterialSymbolsOutlined.ttf`（約9KB）
- `app/macos/Resources/MaterialSymbolsOutlined-Filled.ttf`（約9KB）
- ライセンス表記は `app/macos/Resources/LICENSE-MaterialSymbols.txt`
  （Apache License 2.0 全文）。build_app.sh が3点とも
  .app の Contents/Resources へ同梱する。

再生成には、upstream（google/material-design-icons）の可変フォント
`MaterialSymbolsOutlined.ttf` が必要（リポジトリには含めていない）。
取得してパスを指定して実行する:

```
cd tools/iconfont
python3 make_subset.py /path/to/MaterialSymbolsOutlined.ttf
# または環境変数 MATERIAL_SYMBOLS_TTF で指定。
# 既定の入力は tools/iconfont/fonts/MaterialSymbolsOutlined.ttf、
# 既定の出力先は app/macos/Resources/（引数2 / ICONFONT_OUT_DIR で変更可）
```

グリフを追加するときは、スクリプトの GLYPHS に名前とコードポイント
（upstream の codepoints 一覧で確認する）を足し、
`app/macos/Sources/FUEKEY169/JuiceIcon.swift` の対応表にも
同じ名前を足す。
