/*
 * sound.h - サウンド読み込みと自前ミキサー（設計メモ §9）
 *
 * - キー音は曲の読み込み時に全てデコードしてメモリ保持する
 *   （全て 44100Hz に統一。合計上限 64MB。2026-11-25: 格納に
 *   形式タグ（Sample.format）を導入し、複数形式が混在できる
 *   基盤にした。2026-11-26 夜: キー音の既定の格納は QOA
 *   ステレオ（§31 製品化。短いサンプルはサイズガードで PCM16
 *   モノラルのまま）。ADPCM は検証フックでのみ現れる）。
 *   ラウンドAC で float32 保持から変更し、保持メモリを半分にした。
 *   デコードとリサンプルは float で行い、格納時に丸めて変換する。
 *   16bit 音源と OGG（stb_vorbis の int16 出力経由）は往復で
 *   無劣化、24/32bit 音源のみ 16bit へ量子化される）。
 * - デコード総量が 64MB を超える譜面は分割読み込み（ウィンドウ
 *   方式ストリーミング）に倒す: ロード時は各定義のヘッダだけを
 *   プローブして総量を見積もり、超える場合のみ、使用時刻テーブル
 *   ＋先読みウィンドウ＋常駐予算でワーカースレッドが先行デコード
 *   する（BGA のラウンドAI と同じ考え方）。64MB に収まる譜面の
 *   経路は従来どおり全件ロードで、挙動は変わらない。
 * - WAV は自前ローダー（PCM 8/16/24/32bit, IEEE float, mono/stereo）。
 * - OGG は stb_vorbis（third_party/stb_vorbis.c、HAVE_STB_VORBIS 時）。
 *   譜面の定義拡張子と実ファイルの拡張子が違うケース（.wav 定義で実体 .ogg
 *   など）に備え、見つからなければ拡張子を差し替えて再試行する。
 * - ミキサーは SDL オーディオコールバック内で合成する（同時発音 64）。
 *   Phase 0 のビープ（サイン波合成）もボイスの一種として統合した。
 * - マスタークロックは「オーディオコールバックが描画した総フレーム数」。
 *   デバイスが無い環境向けに手動モード（sound_pump で時計を進める）を用意し、
 *   ヘッドレステストで再生スケジュールを決定的に検証できるようにしている。
 */

#ifndef SOUND_H
#define SOUND_H

#include <stdint.h>
#include <stddef.h>
#include "bms.h"

#define SOUND_RATE 44100

/* サンプルの格納形式タグ（2026-11-25: ステレオ化の下準備として導入。
 * 本人の方針「格納形式はタグ付き混在可能にして手戻りを防ぐ」。
 * バンク内・ボイス内で形式の異なるサンプルが同居でき、ローダと
 * ミキサはタグで分岐する。ADPCM は検証フック経由でのみ生成
 * される。QOA は 2026-11-26 夜にキー音の製品既定になった）
 *
 * - SAMPLE_FMT_PCM16_MONO: 現行形式。int16 モノラル、SOUND_RATE に
 *   リサンプル済み（ラウンドAC: float32 保持から変更）。
 * - SAMPLE_FMT_ADPCM_STEREO: IMA-ADPCM ステレオ。格納レイアウトは
 *   256 フレーム単位のブロック列（ブロック = チャンネルごとの
 *   ヘッダ 4B {int16 predictor, uint8 step_index, uint8 予備} ×2 +
 *   L ニブル列 128B + R ニブル列 128B = 264B）。ブロック先頭の
 *   predictor/index はそのブロックの先頭フレームをデコードする
 *   直前のデコーダ状態で、全フレームがニブルで符号化される。
 *   ニブルは下位→上位の順（先のサンプルが下位）。再生はボイス側で
 *   デコードしながら行い、ステレオミキサ（§29）へは L/R を分離
 *   して渡す。
 * - SAMPLE_FMT_PCM16_STEREO: int16 ステレオインターリーブ、
 *   SOUND_RATE にリサンプル済み（§29。BGM-only の WAV ソースと
 *   メニュー BGM のステレオ読み込みで使う）。
 * - SAMPLE_FMT_OGG_VORBIS: OGG Vorbis の圧縮データ全体を保持し、
 *   再生時にボイス側でデコードする（§29。BGM-only の OGG ソース
 *   専用）。pcm は圧縮バイト列（int16 配列として保持、解放は
 *   free(pcm) で共通）、frames は SOUND_RATE 換算のデコード長、
 *   data_bytes / src_rate / src_channels が圧縮側の素性
 * - SAMPLE_FMT_QOA_STEREO: QOA（phoboslab、MIT）ステレオ。
 *   3.2 bit/sample 固定（§31）。格納は qoa_encode の出力
 *   バイト列そのもの（ファイルヘッダ＋フレーム列。フレーム =
 *   5120 フレーム単位で先頭に LMS 状態を持ち、ブロック再同期が
 *   可能）。pcm は圧縮バイト列（int16 配列として保持、解放は
 *   free(pcm) で共通）、data_bytes がバイト数、src_rate /
 *   src_channels が素性（常に SOUND_RATE / 2）。再生はボイス側で
 *   デコードしながら行う。2026-11-26 夜に製品化: キー音の既定の
 *   格納形式（全量ロード／分割読み込みの両経路。サイズガードで
 *   PCM のまま残る短いサンプルもある）。無効化は FUEKEY_SND_QOA=0 */
enum {
    SAMPLE_FMT_PCM16_MONO = 0,
    SAMPLE_FMT_ADPCM_STEREO = 1,
    SAMPLE_FMT_PCM16_STEREO = 2,
    SAMPLE_FMT_OGG_VORBIS = 3,
    SAMPLE_FMT_QOA_STEREO = 4
};

#define SAMPLE_ADPCM_BLOCK_FRAMES 256
#define SAMPLE_ADPCM_BLOCK_BYTES  (8 + SAMPLE_ADPCM_BLOCK_FRAMES / 2 * 2)

typedef struct {
    int16_t *pcm;       /* 格納データ本体。PCM16_MONO 時はモノラル
                           int16 列、PCM16_STEREO 時はインターリーブ
                           int16 列。ADPCM 時はブロック列のバイト列、
                           OGG 時は圧縮バイト列を int16 配列として
                           保持する（解放は free(pcm) で共通） */
    int    frames;      /* フレーム数（チャンネルあたり）。
                           OGG 時は SOUND_RATE 換算のデコード長 */
    uint8_t format;     /* SAMPLE_FMT_* */
    /* 以下は SAMPLE_FMT_OGG_VORBIS / SAMPLE_FMT_QOA_STEREO の
     * ときだけ意味を持つ */
    size_t   data_bytes;    /* 圧縮データのバイト数 */
    int      src_rate;      /* ソースのサンプルレート */
    uint8_t  src_channels;  /* ソースのチャンネル数 (1/2) */
} Sample;

/* 格納データの実バイト数（バンクの常駐量・上限の数え方に使う。
 * PCM16_MONO は frames * 2 で従来と同一。ADPCM はブロック数 * 264、
 * PCM16_STEREO は frames * 4、OGG / QOA は data_bytes） */
size_t sample_stored_bytes(const Sample *s);

/* OGG 形式の Sample を全量デコードして SOUND_RATE ステレオ int16
 * インターリーブ列にする（out は frames * 2 要素。検証用）。
 * 成功で 1 */
int sample_ogg_decode_all(const Sample *s, int16_t *out_interleaved);

/* ステレオ int16 インターリーブ列を IMA-ADPCM ステレオ形式へ
 * エンコードして Sample に格納する（検証用。エンコーダは変換
 * ツールと selftest、バンク変換フックから使う）。成功で 1 */
int sample_adpcm_encode(const int16_t *interleaved, int frames,
                        Sample *out);
/* ADPCM 形式の Sample をステレオ int16 インターリーブ列へ全量
 * デコードする（out は frames * 2 要素。検証用）。成功で 1 */
int sample_adpcm_decode_all(const Sample *s, int16_t *out_interleaved);

/* ステレオ int16 インターリーブ列を QOA ステレオ形式へエンコード
 * して Sample に格納する（検証用。エンコードは third_party/qoa.h
 * の qoa_encode を使う）。成功で 1 */
int sample_qoa_encode(const int16_t *interleaved, int frames,
                      Sample *out);
/* QOA 形式の Sample をステレオ int16 インターリーブ列へ全量
 * デコードする（out は frames * 2 要素。検証用。qoa_decode による
 * 参照デコードで、ボイス側の逐次デコードと一致する）。成功で 1 */
int sample_qoa_decode_all(const Sample *s, int16_t *out_interleaved);

/* bank_load の読み込み失敗理由（定義ごとに fail_reason へ残す。
 * 実機ログだけでの切り分け用: 「ファイルが無い」のか「形式が
 * 対応外」なのかを区別できるようにしてある） */
enum {
    BANK_FAIL_NONE = 0,     /* 成功（または未定義） */
    BANK_FAIL_OPEN,         /* ファイルが開けない（存在しない等） */
    BANK_FAIL_FORMAT,       /* RIFF/WAVE でない・data チャンクが無い等 */
    BANK_FAIL_UNSUPPORTED,  /* 形式タグ/チャンネル数/ビット数が対応外 */
    BANK_FAIL_DECODE        /* デコード処理自体の失敗（OGG 等） */
};

/* 分割読み込み（音源ストリーミング）の常駐状態 */
enum {
    SND_ST_NONE = 0,    /* 未デコード */
    SND_ST_QUEUED,      /* ワーカーのキュー待ち */
    SND_ST_DECODING,    /* ワーカーがデコード中 */
    SND_ST_READY,       /* デコード済み・昇格待ち（st_staged に保持） */
    SND_ST_RESIDENT     /* samples[] に入り発音可能 */
};

/* ワーカーの実行時状態（SDL 同期オブジェクトとキュー。
 * sound.c 内に定義し、ここでは不透明ポインタだけ持つ） */
struct SndStreamRt;

typedef struct {
    Sample samples[BMS_MAX_DEFS];
    unsigned char loaded[BMS_MAX_DEFS];
    unsigned char fail_reason[BMS_MAX_DEFS];   /* BANK_FAIL_* */
    size_t total_bytes;         /* デコード済み PCM の合計バイト数 */
    int    loaded_count;
    int    failed_count;
    /* ---- 分割読み込み（音源ストリーミング） ----
     * streaming が 0 のバンクでは全て未使用（従来経路）。
     * streaming 時、loaded[] は「登録できた定義」を指し、実際に
     * 鳴らせるかは st_state == SND_ST_RESIDENT（samples[].pcm の
     * 有無）が決める。total_bytes は常駐中 PCM の合計に一致する */
    int           streaming;
    const BmsChart *st_chart;   /* 参照専用（バンクより長生きする） */
    size_t        st_budget;    /* 常駐予算（バイト） */
    double       *st_use_times; /* 使用時刻テーブル（全音源分を連結） */
    int           st_use_total;
    int           st_use_off[BMS_MAX_DEFS];
    int           st_use_cnt[BMS_MAX_DEFS];
    unsigned char st_state[BMS_MAX_DEFS];   /* SND_ST_* */
    unsigned char st_keep[BMS_MAX_DEFS];    /* 計画が予算内と判定した集合（トリムで保護） */
    unsigned      st_gen[BMS_MAX_DEFS];     /* デコード依頼の世代 */
    size_t        st_est[BMS_MAX_DEFS];     /* 見積り（昇格後は実バイト） */
    Sample        st_staged[BMS_MAX_DEFS];  /* READY の受け皿 */
    size_t        st_resident_bytes;
    size_t        st_peak_bytes;
    int           st_promoted;
    int           st_evicted;
    int           st_decode_failed;
    double        st_last_full_ms;
    int           st_full_valid;
    struct SndStreamRt *st_rt;  /* ワーカー実行時状態 */
} SoundBank;

/* 分割読み込みのパラメータ（先読み/猶予は BGA ストリーミングと
 * 同値に揃える）。常駐予算は格納バイト（sample_stored_bytes、
 * 形式タグ準拠。§31 製品化で QOA 化されたキー音は QOA の
 * バイト数で数える）で数える。
 * デコード済み・未昇格（staged）の上限は予算の 3/8。ピーク RSS は
 * 「常駐＋未昇格＋単一ファイルのデコード中間バッファ（float 変換
 * で実サイズの数倍に膨らむ）」で決まる。当初は実機の空き（約84MB）
 * と VM 検証の実測（ブルームーン: 予算16MBでピーク72.1MB）から
 * 逆算して 12MB に置いたが、2026-11-28 の実機 A/B（IT'S MY PLAY、
 * 見積り39.8MB・115音）で 12MB では退避→再デコードの空転
 * （昇格232回/退避228回）とデコード待ちの無音（miss 3）が起き、
 * 18MB では空転が減って（191/187回）miss 0 になったため 18MB へ
 * 上げる。ピーク RSS は同曲で 59.1→62.1MB（+3MB）。空きの
 * 厳しい曲では従来より最小空きが数MB減る点に注意 */
#define SOUND_STREAM_BUDGET_BYTES   (18u * 1024u * 1024u)
#define SOUND_STREAM_LOOKAHEAD_MS   16000.0   /* ラウンドEB: 8000→16000。密集区間の初回使用バーストをワーカーが先行して捌けるよう先読みを倍化（初期同期ウィンドウも広がり、バースト読みがロード側へ寄る） */
#define SOUND_STREAM_GRACE_MS       2000.0
/* 同期ウィンドウ（初期・シーク）で、予算超過時も同期読み込みを
 * 続ける「差し迫った使用」の範囲。2026-12-09 実機実測で、bmson
 * の WAV ステム譜面（Spaceship beginner: 全27ステムが t=1500ms
 * に一斉開始、各 4.3MB・デコード+QOA変換に約0.3〜0.5秒）では
 * 従来の pos+1000ms 免除では予算到達後のステムがワーカー待ちに
 * なり、序盤の発音が miss=26（KDWYKT では miss=54）になった。
 * 曲頭 5 秒以内の使用は、予算に関わらず同期で用意してから
 * 演奏開始へ進む（ロード時間と引き換えに序盤の音抜けを無くす。
 * ロード進捗は load_progress で通知される） */
#define SOUND_STREAM_SYNC_EXEMPT_MS 5000.0

/* デバイスを開く。FUEKEY169 では SDL のみに削減: 標準 spec
 * （44100Hz / F32 / ステレオ / 1024 samples）で開き、失敗したら
 * 手動モードへフォールバックする。成功で 1、失敗（手動モード）で 0。
 * （Miyoo版の OSS/ALSA/audioserver 試行順序は SOUND_PORT_PLAN.md） */
int  sound_init(void);
/* デバイスを開かず手動モードで初期化する（テスト用）。 */
void sound_init_manual(void);
int  sound_is_manual(void);
/* 手動モードで時計を進め、ミキサーを frames 分レンダリングする（結果は破棄）。 */
void sound_pump(int frames);
/* ラウンドY: ヒッチ計測用。ミックス処理（mixer_render の全経路）に
 * かかった PerformanceCounter ティックの累積を返し、0 に戻す。
 * フレーム境界での pump/ミックス時間の集計に使う */
uint64_t sound_mix_ticks_take(void);
/* マスタークロック: 再生済みフレーム数（コールバック/手動共通）。 */
uint64_t sound_clock_frames(void);
/* ポーズ: 実デバイスはオーディオを止める（クロックも止まる）。
 * 手動モードでは何もしなくてよい（sound_pump を呼ばなければ時計は進まない）。 */
void sound_set_paused(int paused);
void sound_shutdown(void);

/* 開いているデバイスを閉じて手動モードへ強制移行する。時計暴走ガードが
 * 作動したときの復旧用。クロックのフレーム数は保持され、以後は
 * sound_pump（実時間駆動）で進む。 */
void sound_force_manual(void);

/* ---- マスタークロック暴走ガード ----
 * 実機で観測された故障: デバイスが「開ける」が再生ペーシングをせず、
 * コールバックが実時間の約24倍速で回って曲が数秒で終わる（音も出ない）。
 * 音声クロックの進みが実時間（ウォールクロック）を大きく上回る状態が
 * 続くデバイスは壊れていると判定し、呼び出し側がデバイスを無効化して
 * 手動時計へ切り替えられるようにする。純粋関数として実装し、テストで
 * 暴走デバイスを模して検証できるようにしてある。
 *
 * 作動条件（すべて満たしたとき）:
 *   - 監視開始から実時間が 1000ms 以上経過している
 *   - 音声クロックが実時間より 1000ms 以上先行している
 *   - 音声クロックの進みが実時間の 1.5 倍以上
 * 通常デバイスのバッファ先行（数百 ms 以内）や僅かなレートずれ
 * （1.1 倍程度）では作動しない。ポーズ中は音声クロックが止まるため
 * 「先行」にはならず誤作動しない。 */
typedef struct {
    uint64_t base_frames;   /* 監視開始時点のマスタークロック */
    uint32_t base_ms;       /* 監視開始時点のウォールクロック (ms) */
    int      armed;         /* sound_clock_guard_arm 済みか */
    int      tripped;       /* 作動済み（ラッチ） */
} SoundClockGuard;

void   sound_clock_guard_arm(SoundClockGuard *g, uint64_t clock_frames,
                             uint32_t wall_ms);
/* 現在の音声クロック/実時間の比を返す（監視前・実時間 0 では 1.0）。 */
double sound_clock_guard_ratio(const SoundClockGuard *g,
                               uint64_t clock_frames, uint32_t wall_ms);
/* 暴走と判定したら 1 を返す（作動はラッチされ、1 を返すのは最初の
 * 1 回だけ）。ratio_out には現在の比が入る（NULL 可）。 */
int    sound_clock_guard_check(SoundClockGuard *g, uint64_t clock_frames,
                               uint32_t wall_ms, double *ratio_out);

/* 譜面で定義された WAV/OGG を読み込む。まず各定義をデコードせずに
 * プローブしてデコード総量を見積もり、64MB に収まる譜面は従来
 * どおり全件デコードする（この経路で 64MB を超えた場合は従来
 * どおり失敗する）。総量が 64MB を超える譜面は分割読み込み
 * （bank_stream_update / bank_stream_seek 参照）へ倒し、登録と
 * 初期ウィンドウの同期読み込みだけで成功を返す。
 * ラウンドBF: base62 譜面（chart->base62）は見積り総量に関係
 * なく常時分割読み込みへ倒す（本人の決定）。
 * 個別定義の読み込み失敗は致命傷にせず、定義ごとの理由を
 * bank->fail_reason に残し、失敗の内訳を SDL_Log（実機では
 * FUEKEY.txt）へ「定義名＋理由」付きで出力する。成功時は
 * サマリ行のみ（sounds loaded X/Y）。 */
int  bank_load(SoundBank *bank, const BmsChart *chart, char *err, size_t err_size);
void bank_free(SoundBank *bank);

/* 次曲プリロード（プレイリスト連続再生用）: chart の定義済み音源を
 * 全件、分割読み込みの1ファイル経路（QOA ディスクキャッシュ読み →
 * デコード → QOA 化 → キャッシュ書き）で一度ずつ処理して即破棄し、
 * QOA ディスクキャッシュと OS ページキャッシュを温める。次曲の
 * bank_load が分割読み込みに倒れる譜面では、デコード＋エンコードが
 * キャッシュ読みに置き換わる（全量ロードに倒れる譜面ではキャッシュ
 * は使われず、ページキャッシュ温めだけが効く）。
 *
 * 演奏中のバックグラウンドスレッドから呼ぶ前提で、演奏中セッション
 * には一切触れない:
 *   - SoundBank を作らない（サンプルは1件ずつ確保・解放するので
 *     常駐量は単一ファイル分だけ。bank_free も呼ばないため
 *     mixer_stop_all で演奏中のボイスを止めることもない）
 *   - g_snd_live / mixer 統計 / g_snd_stream_miss を更新しない
 *   - load_progress（miyoo_load_progress_cb）を通知しない
 *   - ストリーミング判定もワーカースレッド起動もしない（全件を
 *     呼び出しスレッドで同期デコードする。初期ウィンドウ分だけ
 *     温める分割読み込み経路より温め範囲が広く、ワーカー競合も無い）
 * 個別音源の失敗（ファイル不在等）は bank_load と同じく致命傷に
 * せず数えるだけ。戻り値は温められた音源数（キャッシュヒット
 * 含む）。chart が NULL のときだけ -1。defined_out / failed_out が
 * 非 NULL なら定義数と失敗数を書く */
int  bank_load_preload(const BmsChart *chart, int *defined_out,
                       int *failed_out);

/* 実行中の bank_load_preload をファイル単位で早期中断させる
 * （任意スレッドから呼んでよい）。連続再生を中断して別曲を
 * ロードする際に、低優先度プリロードの完了待ちで前面ロードが
 * 待たされるのを防ぐ。次回 bank_load_preload 開始時に解除される */
void bank_preload_cancel(void);
int  bank_preload_cancelled(void);

/* バンク内の常駐済み PCM16 サンプルを、その場で ADPCM ステレオ
 * （L=R=元のモノラル）へ変換する（検証フック FUEKEY_SND_ADPCM_TEST
 * と selftest 専用。通常の譜面読み込みでは呼ばれない）。
 * バンクのバイト数カウンタも差分調整する。分割読み込み中のバンク
 * と未常駐の定義には使えない。成功で 1 */
int bank_adpcm_convert(SoundBank *bank, int wav_id);

/* バンク内の常駐済み PCM16 サンプルを、その場で QOA ステレオ
 * （L=R=元のモノラル）へ変換する（検証フック FUEKEY_SND_QOA_TEST
 * と selftest 用。bank_adpcm_convert と同じ契約）。製品経路の
 * QOA 化はサイズガード付きの内部実装が担い、この関数は無ガード
 * の従来契約を維持する。成功で 1 */
int bank_qoa_convert(SoundBank *bank, int wav_id);

/* 演奏フレームごとのウィンドウ維持（分割読み込み用）。
 * pos_ms は譜面位置、paused の間はウィンドウを凍結する。
 * ストリーミングでないバンクでは無処理で戻る。発音より前に
 * 呼ぶこと（昇格済みの音がそのフレームの発音に間に合う） */
void bank_stream_update(SoundBank *bank, double pos_ms, int paused);

/* 位置の跳躍（リワインド・曲の頭出し）への追随（分割読み込み用）。
 * ワーカーの世代を進めて古い依頼を無効化し、移動先周辺の
 * ウィンドウを同期的に作り直す */
void bank_stream_seek(SoundBank *bank, double pos_ms);

/* 分割読み込みの統計（bank_free の stats 行と同じ内容をテスト等
 * から読むためのもの。miss は「登録できたのに発音時点で常駐して
 * いなかった」件数で、恒久的に不在の定義は数えない） */
typedef struct {
    int    promoted;
    int    evicted;
    int    decode_failed;
    long   miss;
    size_t peak_resident;
    size_t resident;
} SoundStreamStats;

void bank_stream_stats(const SoundBank *bank, SoundStreamStats *out);

/* ラウンドCO: 演奏中のサウンド常駐量 [MB]（fps 行の観測用。
 * バンクが無い間は 0） */
double sound_live_resident_mb(void);

/* キー音/BGM を即時発音する（gain は 0..1 程度、#VOLWAV は呼び出し側
 * で反映）。同一 #WAV ID が再生中なら、それを止めて頭から鳴らし直す
 * （BMS プレイヤーの標準的なリトリガー仕様。長いループ材の打ち直し
 * 譜面が前提とする挙動で、重ね鳴らしはしない）。 */
void mixer_play(const SoundBank *bank, int wav_id, float gain);
/* bmson スライス再生用: ファイル内の offset_ms から開始し、
 * end_ms（0 = ファイル末尾まで）で打ち切る。叩いたノートの
 * 区間だけが鳴り、ミスした区間は無音になる（他の BMS プレイヤー
 * のキー音仕様。2026-12-07）。cont=1（継続ノート）は境界が無い
 * 場合に限り「再生中なら何もしない」 */
void mixer_play_slice(const SoundBank *bank, int wav_id, float gain,
                      double offset_ms, int cont, double end_ms);
/* Phase 0 互換のサイン波ビープ。 */
void mixer_beep(float freq, int ms);
/* ファイル単体を SOUND_RATE ステレオ int16 インターリーブ列へ
 * 全量デコードする（選曲プレビューの解析用）。成功で 1 を返し、
 * out は呼び出し側が free する */
int sound_decode_file(const char *path, int16_t **out, int *out_frames);
/* メニュー BGM（選曲画面など）: 指定ファイルをデコードしてループ
 * 再生する（再生中なら何もしない）。停止時はボイスを止めて PCM を
 * 解放する。演奏に入る前とアプリ終了時に呼ぶこと */
int  menubgm_start(const char *path);
void menubgm_stop(void);
/* FUEKEY169: CPU アフィニティは macOS に無いため両方とも no-op
 * （Miyoo版の宣言互換のため残す）。menubgm_start/stop が内部で呼ぶ */
void sound_menu_sched(int menu);
void sound_exp_main_sched(void);
int  menubgm_playing(void);

/* 発音中のボイスを全て即座に止める（Phase 4 リワインドの復元用）。
 * マスタークロックは止めない（時刻は player_seek で付け替える）。 */
void mixer_stop_all(void);
/* 発音中のボイス数（テスト/デバッグ用）。 */
int  mixer_active_voices(void);
/* 発音中の OGG デコードボイス数（テスト/デバッグ用。同時デコード
 * 上限 OGG_VOICE_MAX の確認に使う。§29） */
int  mixer_ogg_voices(void);
/* OGG ボイスの集計（検証用。§30）: スロット確保成功数、最古ボイス
 * 奪い（＝鳴っていた OGG 音の途中停止）回数、確保失敗で無音に
 * なった発音数。同時デコード上限は通常 OGG_VOICE_MAX=4 で、
 * 検証フック FUEKEY_SND_OGG_SLOTS の設定時のみ広がる */
void mixer_ogg_stats(long *acquires, long *steals, long *drops);
void mixer_ogg_stats_reset(void);
/* OGG デコーダプールの集計（検証用）: デコーダ開設の回数と
 * 累計 ms、seek 再利用の回数と累計 ms、LRU 追い出し回数。
 * プールは製品既定で有効（§30 製品化） */
void mixer_ogg_pool_stats(long *opens, long *reuses, long *evicts,
                          double *open_ms, double *seek_ms);
/* OGG プールの製品状態（selftest 用）: 有効か（既定有効、
 * FUEKEY_SND_OGG_POOL=0 で無効）と保持上限（既定 8、
 * FUEKEY_SND_OGG_CACHE で変更可） */
int mixer_ogg_pool_enabled(void);
int mixer_ogg_cache_limit(void);

/* ミキサーの診断統計（ラウンドJ: 同一 WAV の重なりと音割れの計測用。
 * 本番でも常時蓄積するが、コストは毎サンプルの比較数回のみ）。
 * - peak_in:         マスター段に入る前の合成値 |mix| の最大
 * - peak_out:        マスター段通過後の |出力| の最大
 * - over_samples:    |mix| > 1.0 だったサンプル数（段前の素の超過）
 * - ceiling_samples: 出力が ±1.0 に張り付いたサンプル数
 *                    （ハードクリップ発生量そのもの。リミッター導入後は
 *                    0 になるはず）
 * - total_samples:   描画した総フレーム数（§29 以降もフレーム単位
 *                    で数える。peak は両チャンネルの最大値）
 * - retrigger_stops: 同一 WAV ID の再トリガーで停止したボイス数
 * - limited_samples: マスター段リミッターがゲインを引き下げた
 *                    サンプル数（ラウンドK）
 * 書き込みはオーディオ描画側、読み出しは診断側（手動モードでは同一
 * スレッド）という前提の緩い統計で、厳密な同期は取らない。 */
typedef struct {
    double   peak_in;
    double   peak_out;
    uint64_t over_samples;
    uint64_t ceiling_samples;
    uint64_t total_samples;
    uint64_t retrigger_stops;
    uint64_t limited_samples;
    uint64_t voice_steals;   /* 空きが無く再生中ボイスを奪った回数 */
    uint64_t peak_voices;    /* 同時発音数の最大値（チャンク単位） */
} MixerStats;

/* マスター段のユーザーボリューム（1.0 = 100%。0.0〜2.0 に丸める）。
 * 実際の出力ゲインはステージング 0.55 × この値（ラウンドK。
 * リファレンス音声の動作点に合わせたステージング＋ピーク
 * リミッターがマスター段の構成）。曲の途中でも変更できる。 */
void sound_set_master_volume(double volume);

void mixer_stats_reset(void);
void mixer_stats_get(MixerStats *out);

/* §47 高速路（小数部0での第2フェッチ省略）の検証用 ON/OFF。
 * 1 = 高速路を使う（製品既定）、0 = §47 以前の常時補間動作、
 * -1 = 指定解除（env 既定に戻す）。
 * env FUEKEY_SND_NOFASTPATH=1 でも切れるが、本関数の指定が優先
 * する（selftest のビット完全性検証 check_s47_fastpath が使う） */
void sound_fastpath_override(int on);

/* FUEKEY169: OSS ライター方式（sound_writer_render）はバックエンド
 * ごと削除。§47 の残る検証対象は fastpath のビット完全性のみ */

/* ミックス波形タップ（開発/検証用）: mixer_render のブロックごとに
 * マスター段前の素の合成 (raw) と最終出力 (out) を受け取る。
 * §29 以降、raw/out はインターリーブステレオ（frames フレーム =
 * 2*frames 個の float、偶数=L / 奇数=R）。NULL で解除。本番再生
 * では未設定にすること（コストゼロ） */
typedef void (*MixTapFn)(void *ud, const float *raw, const float *out,
                         int frames);
void sound_mix_tap_set(MixTapFn fn, void *ud);
/* 現在、同一 WAV ID を重ねて鳴らしている「余分な」ボイス数
 * （ID ごとに (同時発音数 - 1) を合計したもの）。リトリガー仕様
 * （同一 ID は頭出し）が守られていれば常に 0。オンデマンドで数える
 * 診断用。 */
int  mixer_overlap_voices(void);

#endif /* SOUND_H */
