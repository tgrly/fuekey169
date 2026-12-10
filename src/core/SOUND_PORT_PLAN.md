# sound.c 切り分け設計メモ（フェーズ1後半）

作成: 2026-12-06（フェーズ1後半。本体取り込みは次段）
対象: Miyoo版 `sound.c`（6,105行）/ `sound.h`（437行、
sha256先頭16桁: sound.c d7b4b3b32335d551 / sound.h 027e47df2826a512）

## 結論の要約

sound.c は「ミキサー中核」と「出力バックエンド群」の二層でできており、
全バックエンドが共通の描画入口 `mixer_render(float *out, int frames)`
（sound.c:1162）を呼ぶ構造になっている。macOS 移植は:

- **中核はそのまま取り込む**（ミキサー、バンク、QOA、ストリーミング）
- **出力は SDL バックエンド1本に削減する**（SDL コールバック経路は
  既存コード内にある: sound.c:1417/1433 の callback → mixer_render）
- Miyoo 固有バックエンド（OSS直接 / ALSA直接 / audioserver 管理）は
  関数単位で丸ごと削除する

## 残すモジュール境界（取り込み対象）

| 区分 | 中身 | 備考 |
|---|---|---|
| ミキサー中核 | `mixer_render`（sound.c:1162）、ボイス管理（VOICE_COUNT=64、リトリガー仕様）、マスター段（ステージング 0.55＋ピークリミッター）、`MixerStats` 診断、`sound_mix_tap_set` 検証タップ、§47 高速路（`snd_fastpath_enabled` / `sound_fastpath_override`） | 全バックエンド共通の描画入口。ここが境界線 |
| サンプル/バンク | `bank_load` / `bank_free`、WAV 自前ローダ、QOA ステレオ格納（`SAMPLE_FMT_QOA_STEREO`）、OGG（stb_vorbis、形式3保持）、分割読み込み（使用時刻テーブル＋先読み16秒＋ワーカースレッド、予算18MB） | 依存: `third_party/qoa.h`、`third_party/stb_vorbis.c`（`-DHAVE_STB_VORBIS` 時） |
| マスタークロック | `sound_clock_frames`（描画済みフレーム数）、暴走ガード `sound_clock_guard_*`（純粋関数） | player.c のクロック前提と一致。ガードは SDL 経路でも保険として残す |
| 手動モード | `sound_init_manual` / `sound_pump` / `sound_is_manual` | ヘッドレス検証の要。**製品コードでも残す**（テスト専用に分離しない） |
| SDL 出力 | `sound_try_open` 系の SDL_OpenAudioDevice 経路と callback（mixer_render 呼び出し） | macOS では CoreAudio バックエンドになる。spec は 44100Hz/F32/ステレオ（§29以降）/1024 samples を起点に実測調整 |
| その他 | `mixer_play` / `mixer_beep` / `mixer_stop_all`、`menubgm_*`（選曲BGM。ただし `sound_menu_sched` の CPU アフィニティ部は削除対象、下記） | menubgm 本体は残す |

## 捨てる Miyoo 固有経路の一覧（削除対象）

| 経路 | 実体（sound.c 内） | 理由 |
|---|---|---|
| 直接 OSS 出力 | `oss_try_open`（:2564〜）、`oss_writer_thread`（:2319）、`oss_update_consumed`、`oss_pacing_check`、`dsp_raw_probe`、`writer_render_chunk` / `sound_writer_render`（§47 OSSライター方式） | libpadsp 越し /dev/dsp は Miyoo/MinUI 固有。macOS に対応物なし。§47 の「ライター分割描画」は OSS 経路の作法なので一緒に落とす（ミキサー側の高速路は残す） |
| 直接 ALSA 出力 | `alsa_load`（dlopen libasound、:1633〜）、`alsa_probe_and_open`（:2086）、`alsa_writer_thread`（:1949）、`alsa_apply_config` / `alsa_check_pacing` / `alsa_probe_one` 等一式 | Linux 固有。macOS に対応物なし |
| audioserver 管理 | `audioserver_stop_self`、`find_audioserver_pid`（/proc 走査）、`audioserver_boost` | MinUI の audioserver 占有対策。macOS に存在しない |
| CPU アフィニティ / nice | `sound_menu_sched`、`sound_exp_main_sched`、`sched_setaffinity` 使用箇所 | Linux 前提。macOS では QoS への置換か削除（フェーズ1残件の movie と同方針） |
| 診断プローブ群 | sound_init 内の LD_PRELOAD / SDL_PATH_DSP / AUDIODEV ログ、ALSA 候補 spec 総当たり（alsa-48k-* 等）、dsp ドライバ再初期化フォールバック | Miyoo 実機の切り分け用。macOS では SDL 標準経路のみで足りる |
| Linux ヘッダ依存 | `<malloc.h>`（malloc_trim 系）、`<sys/soundcard.h>`、`_GNU_SOURCE` の CPU_SET 等 | macOS でコンパイル不可。要分離 |

`sound_init()` は上記を落とすと「SDL で開く → 駄目なら手動モード」の
数十行に縮む（現行は試行順序 (1)OSS (2)ALSA (3)SDL (4)audioserver停止
再試行 (5)手動 の約180行）。

## 取り込み手順（次段の作業計画）

1. sound.c/h を src/core へコピーし、削除対象を `#if defined(FUEKEY169_SDL_ONLY)`
   ではなく**実削除**で落とす（死コードを抱えない。由来は NOTES と
   本メモの行番号で追える）
2. 既存スタブ `src/core/sound.h` を実ヘッダへ差し替える
   （player.h の要求は実ヘッダで満たされる）
3. third_party 依存（qoa.h / stb_vorbis.c）をプロジェクト側へ取り込む
4. loadprog フック（`miyoo_load_progress_cb` / `mem_log` / `mem_log_comp`、
   実体は Miyoo版 main.c）を FUEKEY169 側の platform 層に置く
5. ビルド検証 → 下記ミキサ検証 → player 接続（マスタークロック）

## QOA/ミキサの検証方法（設計）

Miyoo版 charttest/selftest の流儀を、ヘッドレスで再現する:

1. **手動モードの決定性検証**（今回プローブで実証済み、下記）:
   `sound_init_manual()` → 発音 → `sound_pump(frames)` →
   `mixer_stats_get()` の peak_in / peak_out / total_samples と、
   `sound_mix_tap_set` で受けた波形のピーク/フレーム数が一致すること
2. **QOA 往復検証**: PCM ステレオ列 → `sample_qoa_encode` →
   `sample_qoa_decode_all` で参照デコードし、原音との誤差
   （ピーク誤差・RMS誤差）が QOA の想定範囲内にあること。
   ADPCM / OGG も同型（`sample_adpcm_*` / `sample_ogg_decode_all`）
3. **バンク検証**: 実譜面で `bank_load` し、loaded/failed 件数と
   fail_reason の内訳、total_bytes が Miyoo版の既知値と一致すること
4. **§47 高速路のビット完全性**: `sound_fastpath_override(0/1)` で
   同一入力のミックス結果が一致すること（Miyoo版 selftest
   check_s47_fastpath の移植）
5. **マスタークロック**: pump したフレーム数と `sound_clock_frames()`
   の一致、暴走ガードの純粋関数テスト（模擬比率で作動/非作動）

### 今回の最小ミキサ検証（プローブ）結果

Miyoo版 sound.c を**無改修**でこのVM（Linux x86_64）でコンパイルし、
手動モードで検証した（取り込みではなく実現可能性の確認。
プローブ: /tmp/sndprobe/main.c、リンク: sound.c + stb_vorbis.c
（-DHAVE_STB_VORBIS）+ fuekey169 の pathutil.c/sjis.c + loadprog スタブ）:

- `sound_init_manual()` → manual=1
- `mixer_beep(440Hz, 200ms)` → 発音中ボイス 1
- `sound_pump(44100)`（=1秒）後:
  - clock = 44100（pump 量と一致）
  - total_samples = 44100、peak_in = 0.5983、peak_out = 0.3291
    （マスター段ステージング 0.55 と整合）、over = 0、ceiling = 0
  - mix tap で受けた波形: 44100 フレーム、ピーク 0.3291
    （stats の peak_out と一致 → タップと統計の二経路が一致）
- 追加の `sound_pump(44100)`（ビープ終了後の無音区間）:
  さらに 44100 フレーム描画され、累積ピークは 0.3291 のまま上昇なし

つまり「無音〜数ボイスのミックス結果のピーク/長さ確認」は、
sound.c 本体を取り込めば既存の手動モード＋統計＋タップだけで
検証ハーネス化できる見通しが立った。次段では上記 1〜5 を
tests/sound_test.c として実装する。
