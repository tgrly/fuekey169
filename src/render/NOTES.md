# src/render/ 移植ノート（フェーズ1仕上げ、2026-12-06）

描画まわり（bga / fontjp）を Miyoo Mini Plus 版 FUEKEY（無印版）の
`src/`（読み取りのみ・無変更）から FUEKEY169 へ移植した記録。

## 由来（取り込み元の sha256）

| ファイル | 由来 | sha256（取り込み元） |
|---|---|---|
| bga.c / bga.h | Miyoo版 bga.c (bd50470a…) / bga.h (2bb057a2…) | **中核のみ新規に書き起こし**（下記） |
| fontjp.c | Miyoo版 fontjp.c | b0b69817ef7eca93505554bf6e20a5bb169bb555d2b00a2147d262b2f972574e |
| fontjp.h | Miyoo版 fontjp.h | d9f93c3d88ec07b2d76cde9efb2a56f949ea457467a3cbf0f84667abbb5b3004 |
| stb_truetype_impl.c | Miyoo版 stb_truetype_impl.c | 2299857e576c7e436985b6a20589ce13544905446076a448223e31e17eeb3c9f |

## bga: 切り分け

Miyoo版は 3,966 行＋動画・ストリーミング・合成キャッシュを含むため、
ファイル単位のコピーではなく「中核ロジックの移植＋新規実装」とした。

持ち込んだ中核:
- `bga_state_at()` の状態計算（土台/レイヤー/ミスの最新イベント＋
  POOR から 250ms のミス表示。ロジックは Miyoo版と同一）
- デコード: BMP は SDL ローダー、PNG 等は stb_image、相互フォールバック。
  失敗は読み飛ばして継続
- 透過仕様: 土台は不透明、レイヤー/ミスは PNG α / BMP 黒 (0,0,0) 透過
- 描画順「黒 → 土台 → レイヤー → ミス」と `bga_fit_rect`
  （アスペクト維持フィット。play_prototype の引き伸ばし表示とは
  異なり、こちらが Miyoo版の正規仕様）
- テクスチャの遅延生成（不透明版/透過版の2版を画像ごとにキャッシュ）

切り離した Miyoo 固有部:
- 512x512 上限 → **BGA_MAX_DIM 1920**。保持形式は RGB565/ARGB1555
  ではなく **RGBA32（RGB888+α）** に統一
- 分割読み込み（先読みウィンドウ＋ワーカー＋帯転送）、fitted LRU、
  合成キャッシュ、moviecache オーバーライド、malloc_trim 等の
  128MB 機向けメモリ対策一式（全量デコードに置換。上限は
  BGA_BANK_LIMIT_BYTES 256MB）
- fbdev 固有コードは元々 bga 側に無い（SDL 標準 API のみ）ことを確認

動画（movie.c）の範囲（本フェーズ）:
- 動画デコード本体は**次フェーズ送り**
- 本モジュールでは #BMP 定義のうち動画拡張子（mpg/mpeg/m1v/m2v/mp4/
  m4v/avi/wmv/mov/webm/mkv）を `is_movie` として検出・登録だけし、
  デコードも描画もしない。静止画BGA＋レイヤー合成の実時間検証に
  必要な範囲はこの形で満たす

## 動画再生の統合（2026-12-06 追記）

新規モジュール `movie.c/h`（src/render）で動画デコードを実装し、
bga へ統合した。方式選定の詳細は movie.h 先頭と phase2-log.md。

- MPEG-1 (.mpg 等): pl_mpeg（`src/core/third_party/pl_mpeg.h`、
  Miyoo版 third_party から無改修コピー、sha256
  30b3cbe3204e1e10167a3807ab618e2cc9a88b7fcb9f3eea4fe29e9020905f8b、
  ライセンスはヘッダ表記の MIT、Dominic Szablewski 作）。
  実装 TU は `pl_mpeg_impl.c`（PL_MPEG_IMPLEMENTATION）
- H.264 (.mp4): macOS の AVFoundation（`src/platform/movie_avf.m`、
  OS 標準フレームワーク、同梱物なし）。非 macOS では開けず、
  movie_open_bga が原素材へフォールバックする
- アップスケール済みキャッシュ（tools/upscale の命名規則
  `{stem}__{model}__x{scale}__{sha256先頭16}.mp4`）があれば優先。
  探索順は API で知らされた置き場所（movie_set_upscale_cache_dir）
  → 環境変数 FUEKEY169_UPSCALE_CACHE（開発ビルドのみ）→ 素材隣接 → CWD
- フレームは BgaImage.surf（RGBA32）に保持し、静止画と同じ
  フィット＋余白合成で描く。テクスチャはフレーム更新時に作り直す
- BgaState に pos_ms / miss_since_ms を追加（動画の相対時刻計算用）

## fontjp: 切り分け

- 描画中核（stb_truetype ラスタライズ、白＋α で焼いて ColorMod で
  色付け、文字列テクスチャ LRU 64件）は Miyoo版からほぼそのまま移植
- 持ち込まなかったもの: GENBGA 実験用の計測キャッシュ
  （FUEKEY_EXP_GB_FASTTEXT / fontjp_set_metrics_cache）と実験
  プロファイル（FUEKEY_EXP_GB_PROF / fontjp_prof_*）。描画結果に
  影響しない観測専用フックのため削除した
- フォントファイルは任意の TTF/OTF パスを受け取る形のまま。
  製品フォントの選定（Miyoo版サブセット noto-jp.ttf の流用か、
  フルセット同梱か、システムフォント参照か）は design.md §2.1
  のとおり未決。検証では Miyoo版 noto-jp.ttf を読み取りで使用
- pixel_size のクランプ（6..96）は Miyoo版のまま。1920x1080 の
  UI で 96px 超の見出しが要る場合は製品化時に見直す
