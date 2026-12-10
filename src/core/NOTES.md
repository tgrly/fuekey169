# src/core NOTES（フェーズ1取り込み記録）

取り込み日: 2026-12-06
取り込み元: Miyoo Mini Plus 版 FUEKEY（無印版）の `src/`（読み取り専用。本プロジェクトでは一切変更していない）

## コピーしたモジュール（分類は design.md §2.1）

| ファイル | 分類 | コピー時点の sha256（先頭16桁） | FUEKEY169 側の改修 |
|---|---|---|---|
| bms.c / bms.h | B（中核はA寄り） | bms.c: e3f87f745555b404 / bms.h: （下記） | **7keys 一般化を実施**（次節） |
| judge.c / judge.h | B（ロジックはA） | judge.c: c70fab6059bcd479 | 無改修。レーン配列は `BMS_LANE_COUNT` 追随で自動的に 8 レーン化 |
| player.c / player.h | A | — | 無改修。ただし依存する sound.h はスタブに差し替え（下記） |
| sjis.c / sjis.h / sjis_table.h | A | — | 無改修 |
| pathutil.c / pathutil.h | A | — | 無改修。ただし SDL 依存が mutex/log のみ残っている（次節） |

sha256 の完全値は phase1-log.md 参照。

## sound.h スタブについて

player.h が `#include "sound.h"` するため、フェーズ1では実 sound.h を
持ち込まず、最小スタブを `src/core/sound.h` として新規作成した:

- 定義するのは `SOUND_RATE`、`SoundBank`（不透明型）、`mixer_play`（無音 no-op）のみ
- 実サウンド層の取り込み時に、design.md §2.2 の切り分け（ミキサー/QOA は
  流用、出力バックエンドは SDL のみに削減）に従って実ヘッダへ差し替える
- player の検証は on_note / on_bgm フックで発火を観測するので、
  スタブでも再生エンジンの検証は成立する

## pathutil.c の SDL 依存（未分離点）

pathutil.c はパス解決自体は純粋だが、ロックに `SDL_CreateMutex`、
ログに `SDL_Log` を使っている。フェーズ1のビルドでは SDL2 を
リンクしてそのまま使う（Makefile の pkg-config 流儀は Miyoo版と同じ）。
macOS 製品ビルドまでに、mutex/log を platform 層へ分離するのが残件。

## 7keys 一般化（bms.c / bms.h の改修内容）

設計方針（design.md §3.1 の先行実施分）:

1. **既存レーン値 0..5 は不変**（5keys 後方互換）。7keys 増分鍵は末尾に追加:
   - `BMS_LANE_BLACK3 = 6`（ch 18 / LN 58 / 不可視 38）
   - `BMS_LANE_WHITE4 = 7`（ch 19 / LN 59 / 不可視 39）
   - `BMS_LANE_COUNT` は SP 最大として 6 → 8 に拡張
   - DP 用に `BMS_LANE_2P_OFFSET = 8` / `BMS_LANE_COUNT_MAX = 16` を予約定義（未使用）
2. **チャンネルマッピング**: `channel_lane()` に 18/19・58/59 を追加。
   不可視は `channel_ghost_lane()` を新設して一元化（31..35/36/38/39）。
   ch 17/57/37 は 1P では使われないため対象外のまま
3. **キー数モード判定**: `BmsChart.key_mode`（5/7）と `lane_count`（6/8）を
   新設。判定は「7keys 増分チャンネルが 1 行でもあれば 7keys」
   （`channel_is_7k_extra()`）。#PLAYER では判定しない
4. judge / player は `BMS_LANE_COUNT` の固定配列なので、値の拡張だけで
   8 レーン対応になった（コード変更なし）

検証は tests/core_test.c（`make check` と実譜面）。結果は phase1-log.md。

## ライブラリ層（フェーズ1後半で取り込み、`src/library/`）

| ファイル | 由来 | 改修 |
|---|---|---|
| favorites.c / favorites.h | Miyoo版から無改修コピー（sha256先頭16桁: .c 089bdb17b36565c4 / .h 94abecf7a8d8f25a）。SDL非依存 | なし |
| playlist.c / playlist.h | Miyoo版から無改修コピー（.c 8eb78809e4e972e9 / .h 40684bba12fa4f6f）。依存は sjis のみ | なし |
| config.c / config.h | Miyoo版（.c 844649737a3299c0 / .h 4de3c9a6bb22d8c5）の key=value パース/保存構造を移植し項目を macOS 用に差し替え | Miyoo固有項目（brightness/backlight_path/headphone_mode）と KeyMap・i18n 依存を削除。追加: library_path / **tile_columns（3/4、既定3）** / upscale_mode（0/2/4）/ dark_mode。language は int 保持（i18n 取り込み時に LANG_* と対応付け） |
| library.c / library.h | **新規作成**。browser.c（5f62f608e1fe258d）の走査・メタデータ部からの抽出 | ヘッダ軽走査（header_value/trim_copy/scan_chart_header 相当＋GENRE/BPM/RANK）と再帰走査を抽出。状態機械・SP5keysフィルタ・codecprobe/moviecache 分類・scanstate 永続化・一覧キャッシュは分離して持ってこなかった。キー数/ノート数/演奏時間は軽量数えではなく既存コア bms_load で埋める2段構え（library_enrich） |

検証は tests/library_test.c（`make check` に組み込み済み）。
結果は phase1-log.md のフェーズ1後半の節を参照。

## sound.c 本体（フェーズ1後半の続きで取り込み、`src/core/`）

| ファイル | 由来 | 改修 |
|---|---|---|
| sound.c / sound.h | Miyoo版からコピー（取り込み元 sha256 先頭16桁: .c d7b4b3b32335d551 / .h 027e47df2826a512）。6,105行 → 移植後 約4,470行 | `SOUND_PORT_PLAN.md` の境界線どおり**実削除**: 直接OSS（oss_*・writer方式・dsp生診断、約1,390行ブロック）、直接ALSA（alsa_*・dlopen群）、audioserver管理、CPUアフィニティ（sound_menu_sched / sound_exp_main_sched は no-op 化、ワーカーの FUEKEY_EXP_SND_* 実験フックも削除）、診断プローブ群、`<malloc.h>`/mallopt、`<sys/soundcard.h>`。`sound_init` は「SDL 標準 spec を2回まで試行 → 手動フォールバック」に縮小。voice_lock は SDL デバイスロックのみ、clock は mixer_render 描画フレーム数一本化。menubgm の OSS タップ記録も削除。残した中核: mixer_render・バンク/QOA/ADPCM/OGG・分割読み込み・§47 高速路・マスタークロック＋暴走ガード・手動モード・SDL 出力。third_party 相対 include を `third_party/` へ付け替え。`Sample s = { NULL, 0 }` の2箇所は memset 化（-Wextra 警告消し、意味不変） |
| loadprog.h | Miyoo版から無改修コピー | 実体は `src/platform/loadprog.c`（新規）: 進捗コールバック NULL、mem_log 系 no-op |
| third_party/qoa.h / stb_vorbis.c | Miyoo版 third_party からコピー（MIT / public domain） | 無改修。stb_vorbis.c は `-DHAVE_STB_VORBIS` で別TU＋ヘッダオンリー参照 |
| third_party/stb_image.h / stb_image_write.h / stb_truetype.h | Miyoo版 third_party からコピー | 無改修。描画プロトタイプ（tests/play_prototype.c）が使用 |

これに伴い `src/core/sound.h` のスタブは実ヘッダへ差し替え済み。
core_test は player に NULL バンクを渡していたため、空バンクを渡す
形にテスト側を修正した（実 mixer_play は bank->loaded を参照する）。

検証は tests/sound_test.c（`make check` に組み込み）: QOA/ADPCM 往復、
実音源 bank_load（外部実曲譜面 / 外部テスト素材）、ミキサの
ピーク/クロック整合、§47 高速路ビット完全性（Miyoo版 charttest
check_s47_fastpath の移植。OSS ライター方式 check_s47_writer_modes は
バックエンドごと削除のため**対象外**と明記）。結果は phase1-log.md。

## フェーズ3先行（2026-12-06）: リワインド＋PMS

| ファイル | 由来 | 改修 |
|---|---|---|
| rewind.c / rewind.h | Miyoo版から無改修コピー（sha256: .c 186ab8abdb330643… / .h 477bc7528161b512…）。judge のスナップショット機構は取り込み済みだったため、そのまま動作 | なし。検証は tests/rewind_test.c（`make check` 組み込み） |
| bms.c / bms.h（PMS 9keys） | 既存一般化の延長 | `BMS_LANE_COUNT` 8→9、`BmsChart.pms_variant`（BMS_PMS_*）新設、`channel_lane/channel_is_ln/channel_ghost_lane` にモード引数を追加。PMS レーンは表示順 K1..K9 を 0..8 に再利用（beat とモード排他）。判定根拠と出典は phase3-log.md |

PMS のチャンネル解釈（要約。詳細と出典は phase3-log.md）:
- Standard: K1-K5=11-15、K6-K9=22-25（LN 51-55/62-65、不可視 31-35/42-45）
- BME-type: K6=18 K7=19 K8=16 K9=17（LN 58/59/56/57、不可視 38/39/36/37）
- 判定: 拡張子 .pms は PMS 確定（形式は Standard 優先）。`.bms` 等は
  Standard の K6-K9 を使い DP の兆候（#PLAYER 3 / 21・26-29 等）が
  無い場合のみ PMS とする。混在時は BME-type 側オブジェクトを落とす

## まだ取り込んでいないもの（次段以降）
- bga.c / movie.c / genbga.c / fontjp.c: 描画抽象の設計とセット
- i18n.c / autoplay.c / fx.c: 分類Aで流用見込みだが未取り込み
- charttest.c: 資産価値は高いが 11k 行あり SDL/実ファイル前提部分の
  調整が要るため未取り込み。当面の回帰検証は tests/core_test.c と
  tests/library_test.c が担う

## フェーズ3（2026-12-06）: bmson＋DP（10/14keys）

| 対象 | 種別 | 内容 |
|---|---|---|
| bmson.c / bmson.h（新規） | 完全新規 | bmson 1.0 系を BmsChart へ読み込む。JSON は依存追加なしの自前 DOM パーサ。`chart_load()` で拡張子振り分け。対応範囲と非対応は bmson.h 冒頭に明記 |
| bms.c / bms.h（DP） | 既存一般化の延長 | 2P チャンネル（21-26/28/29、LN 61-66/68/69、不可視 41-46/48/49）を `BMS_LANE_2P_OFFSET` 以降へ。`key_mode` に 10/14 を追加（判定は #PLAYER 3 または PMS と重ならない 2P 専用チャンネル。PMS 判定が優先）。judge/player のレーン配列は `BMS_LANE_COUNT_MAX`（18）へ拡張 |
| library.c | 小改修 | 走査拡張子に .pms / .bmson を追加し、enrich を `chart_load` 経由にした |
