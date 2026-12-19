/*
 * sound.c - サウンド読み込みと自前ミキサー実装（設計メモ §9）。方針は sound.h 参照。
 *
 * FUEKEY169 移植版（2026-12-06）: Miyoo版 sound.c（6,105行）から
 * 出力バックエンドを SDL のみに削減した実削除版。削除した Miyoo 固有
 * 経路（OSS直接/ALSA直接/audioserver管理/アフィニティ/診断プローブ）と
 * 残した中核の境界は src/core/SOUND_PORT_PLAN.md、改修一覧は
 * src/core/NOTES.md を参照。
 */

/* unsetenv() の宣言を得る（-std=c99 では POSIX 宣言が隠れる） */
#define _POSIX_C_SOURCE 200809L

#include "sound.h"
#include "devhooks.h"
#include "loadprog.h"
#include "pathutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <SDL.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/resource.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef HAVE_STB_VORBIS
/* third_party/stb_vorbis.c が別TUとして実装を持ち、ここでは宣言
 * だけを取り込む（STB_VORBIS_HEADER_ONLY）。デコード用 API に
 * 加え、分割読み込みのプローブ用に open/get_info/stream_length
 * /close も使う */
#define STB_VORBIS_HEADER_ONLY
#include "third_party/stb_vorbis.c"
#undef STB_VORBIS_HEADER_ONLY
#endif

/* QOA（phoboslab、MIT。§31 の検証用）: 実装はこの TU だけが持ち
 * （QOA_IMPLEMENTATION）、エンコード（qoa_encode）と参照デコード
 * （qoa_decode）に使う。ボイス側の逐次デコードは qoa.h 内の
 * qoa_lms_predict / qoa_lms_update / qoa_dequant_tab（static）を
 * 同一 TU から直接使うため、数値的に必ず一致する */
#define QOA_NO_STDIO
#define QOA_IMPLEMENTATION
#include "third_party/qoa.h"
#undef QOA_IMPLEMENTATION

#define VOICE_COUNT 64
#define BANK_LIMIT_BYTES (64u * 1024u * 1024u)

/* 壊れた/細工された音源ヘッダへの防御（第2回レビュー指摘1）:
 * サンプルレートは現実的な範囲だけを受け付け、変換後フレーム数に
 * 上限を置く。rate=1 のような値を通すと、リサンプル後のフレーム数
 * 計算が int を溢れて小さなバッファへ大量に書くヒープ破壊になる。
 * 上限 64M フレームは 44.1kHz で約24分で、単一キー音/BGMステムの
 * 実用範囲を十分に超える（バンク総量上限 64MB とも整合する） */
#define SND_MIN_RATE 1000
#define SND_MAX_RATE 384000
#define SND_MAX_FRAMES (64 * 1024 * 1024)

static int snd_rate_ok(int rate)
{
    return rate >= SND_MIN_RATE && rate <= SND_MAX_RATE;
}

/* src_frames（rate Hz）を SOUND_RATE 換算したフレーム数を求める。
 * 溢れ・上限超過・不正レートなら 0。結果は int に収まる */
static int snd_converted_frames(int64_t src_frames, int rate, int *out)
{
    if (src_frames < 0 || !snd_rate_ok(rate)) return 0;
    int64_t oframes = src_frames * SOUND_RATE / rate;
    if (oframes > SND_MAX_FRAMES) return 0;
    if (out) *out = (int)oframes;
    return 1;
}

/* 絶対量の上限（2026-11-27 本人決定・選択肢A、design.md §32）:
 * 推定総量がこの値を超えるバンクは、その時点の空きメモリに
 * 関わらず分割読み込み（streaming）に倒す。根拠: 2026-11-26 の
 * ソークで isover（推定 42.2MB）が全量ロードに倒れて空き最小
 * 約 3.9MB まで行った一方、同規模の adansonia8th SP（推定
 * 38.5MB）は streaming で音常駐 peak 6.0MB と余裕だった。
 * 全量／streaming の分岐が判定時点の空きだけに依存すると、
 * 大きなバンクが上限際に入りうるため、絶対量でも倒す */
#define BANK_FULLLOAD_CAP_BYTES (25u * 1024u * 1024u)

/* ------------------------------------------------------------------ */
/* ミキサー                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    int          active;
    /* サンプル再生 */
    const int16_t *pcm;
    int          frames;
    uint8_t      format;    /* SAMPLE_FMT_*（Sample からコピー） */
    double       pos;       /* フレーム位置（線形補間用に double） */
    double       end_pos;   /* 再生打ち切り位置（フレーム）。bmson
                               スライス再生用で、pos がここに達したら
                               ファイル末尾でなくても止める。
                               -1 = 制限なし（ファイル末尾まで） */
    float        gain;
    int          wav_id;    /* 再生中の #WAV ID（リトリガー判定用。ビープは -1） */
    int          loop;      /* 1 = 末尾で先頭へ巻き戻して再生し続ける（メニューBGM用） */
    /* ADPCM 逐次デコード状態（format が ADPCM のときのみ使用。
     * ap_expect は「次にデコードするフレーム番号」で、-1 は未同期
     * （次の取得でブロックヘッダから再同期する）。ap_last は
     * ap_last_idx フレームのデコード済みステレオ値のキャッシュ
     * （ミキサは idx と idx+1 を交互に要求するため） */
    int          ap_pred[2];
    int          ap_idx[2];
    int          ap_expect;
    int          ap_last_idx;
    int16_t      ap_last[2];
    /* QOA 逐次デコード状態（format が QOA のときのみ使用。ADPCM と
     * 同型: qoa_expect は「次にデコードするフレーム番号」で、-1 は
     * 未同期（次の取得でフレームヘッダから再同期する）。qoa_last は
     * qoa_last_idx フレームのデコード済みステレオ値のキャッシュ。
     * qoa_lms は現フレームの LMS 状態、qoa_slice / qoa_sf は現
     * スライス（20 フレーム分）の残りビットとスケールファクタ） */
    qoa_lms_t    qoa_lms[2];
    uint64_t     qoa_slice[2];
    int          qoa_sf[2];
    int          qoa_expect;
    int          qoa_last_idx;
    int16_t      qoa_last[2];
    /* OGG デコード状態（format が OGG_VORBIS のときのみ使用。
     * og_slot はデコーダスロット（後述 OggSlot）の番号で、
     * -1 は未確保。スロットの所有権は「このボイスが active かつ
     * format が OGG で og_slot が一致」ことで判定する） */
    int          og_slot;
    /* ビープ合成 */
    int          is_beep;
    double       phase;
    double       freq;
    int          remain;
    int          total;
    uint64_t     started;   /* 発音開始時刻（古いボイスの奪い取り用） */
} Voice;

static Voice g_voices[VOICE_COUNT];

/* ------------------------------------------------------------------ */
/* IMA-ADPCM ステレオ（格納形式タグの第2形式。2026-11-25）              */
/*                                                                     */
/* 標準 IMA ADPCM（ステップ表 89 段＋インデックス表）をチャンネル     */
/* 独立に適用する。格納レイアウトは sound.h のコメント参照。           */
/* エンコーダの状態更新はデコーダと完全に同じ式を使うため、デコード   */
/* 結果はエンコード時の再構成値と一致する（原音との差は量子化誤差      */
/* のみで、selftest で許容誤差を確認する）。ミックスループ内では       */
/* メモリ確保をせず、ボイス内の状態だけで逐次デコードする             */
/* ------------------------------------------------------------------ */

static const int16_t IMA_STEP_TABLE[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
    19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
    5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};
static const int8_t IMA_INDEX_TABLE[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8
};

static int ima_clamp_pred(int v)
{
    if (v > 32767) return 32767;
    if (v < -32768) return -32768;
    return v;
}
static int ima_clamp_idx(int v)
{
    if (v > 88) return 88;
    if (v < 0) return 0;
    return v;
}

/* ニブル1個分をデコードし、状態を進めて再構成値を返す。
 * エンコーダ側の状態更新もこの関数そのものを使う */
static int16_t ima_decode_nibble(int *pred, int *idx, int nib)
{
    int step = IMA_STEP_TABLE[*idx];
    int diff = step >> 3;
    if (nib & 4) diff += step;
    if (nib & 2) diff += step >> 1;
    if (nib & 1) diff += step >> 2;
    if (nib & 8) *pred -= diff;
    else         *pred += diff;
    *pred = ima_clamp_pred(*pred);
    *idx = ima_clamp_idx(*idx + IMA_INDEX_TABLE[nib & 15]);
    return (int16_t)*pred;
}

/* 1サンプルをエンコードし、ニブルを返す（状態は再構成値へ追随） */
static int ima_encode_sample(int *pred, int *idx, int16_t sample)
{
    int step = IMA_STEP_TABLE[*idx];
    int diff = (int)sample - *pred;
    int nib = 0;
    if (diff < 0) { nib = 8; diff = -diff; }
    int quant = (diff * 4) / step;
    if (quant > 7) quant = 7;
    nib |= quant;
    (void)ima_decode_nibble(pred, idx, nib);
    return nib;
}

size_t sample_stored_bytes(const Sample *s)
{
    if (!s || !s->pcm || s->frames <= 0) return 0;
    if (s->format == SAMPLE_FMT_ADPCM_STEREO) {
        int blocks = (s->frames + SAMPLE_ADPCM_BLOCK_FRAMES - 1)
                     / SAMPLE_ADPCM_BLOCK_FRAMES;
        return (size_t)blocks * SAMPLE_ADPCM_BLOCK_BYTES;
    }
    if (s->format == SAMPLE_FMT_PCM16_STEREO)
        return (size_t)s->frames * 2 * sizeof(int16_t);
    if (s->format == SAMPLE_FMT_OGG_VORBIS)
        return s->data_bytes;
    if (s->format == SAMPLE_FMT_QOA_STEREO)
        return s->data_bytes;
    return (size_t)s->frames * sizeof(int16_t);
}

int sample_adpcm_encode(const int16_t *interleaved, int frames, Sample *out)
{
    if (!interleaved || frames <= 0 || frames > SND_MAX_FRAMES || !out)
        return 0;
    int blocks = (frames + SAMPLE_ADPCM_BLOCK_FRAMES - 1)
                 / SAMPLE_ADPCM_BLOCK_FRAMES;
    uint8_t *buf = (uint8_t *)calloc((size_t)blocks,
                                     SAMPLE_ADPCM_BLOCK_BYTES);
    if (!buf) return 0;
    int pred[2] = { 0, 0 }, idx[2] = { 0, 0 };
    for (int b = 0; b < blocks; b++) {
        uint8_t *blk = buf + (size_t)b * SAMPLE_ADPCM_BLOCK_BYTES;
        /* ヘッダ: このブロックの先頭フレームをデコードする直前の
         * デコーダ状態（ブロック境界で再同期できるようにする） */
        for (int ch = 0; ch < 2; ch++) {
            blk[ch * 4 + 0] = (uint8_t)(pred[ch] & 0xFF);
            blk[ch * 4 + 1] = (uint8_t)((pred[ch] >> 8) & 0xFF);
            blk[ch * 4 + 2] = (uint8_t)idx[ch];
            blk[ch * 4 + 3] = 0;
        }
        int base = b * SAMPLE_ADPCM_BLOCK_FRAMES;
        int n = frames - base;
        if (n > SAMPLE_ADPCM_BLOCK_FRAMES) n = SAMPLE_ADPCM_BLOCK_FRAMES;
        for (int ch = 0; ch < 2; ch++) {
            uint8_t *nibs = blk + 8 + ch * (SAMPLE_ADPCM_BLOCK_FRAMES / 2);
            for (int i = 0; i < n; i++) {
                int nib = ima_encode_sample(
                    &pred[ch], &idx[ch],
                    interleaved[(size_t)(base + i) * 2 + ch]);
                if (i & 1) nibs[i / 2] |= (uint8_t)(nib << 4);
                else       nibs[i / 2]  = (uint8_t)nib;
            }
            /* 末尾ブロックの余りニブルは 0 のまま（再生されない） */
        }
    }
    out->pcm = (int16_t *)buf;
    out->frames = frames;
    out->format = SAMPLE_FMT_ADPCM_STEREO;
    return 1;
}

int sample_adpcm_decode_all(const Sample *s, int16_t *out_interleaved)
{
    if (!s || s->format != SAMPLE_FMT_ADPCM_STEREO || !s->pcm ||
        !out_interleaved || s->frames <= 0 ||
        s->frames > SND_MAX_FRAMES) return 0;
    const uint8_t *base = (const uint8_t *)s->pcm;
    int pred[2] = { 0, 0 }, idx[2] = { 0, 0 };
    for (int f = 0; f < s->frames; f++) {
        int blk = f / SAMPLE_ADPCM_BLOCK_FRAMES;
        int i = f % SAMPLE_ADPCM_BLOCK_FRAMES;
        const uint8_t *b = base + (size_t)blk * SAMPLE_ADPCM_BLOCK_BYTES;
        if (i == 0) {
            for (int ch = 0; ch < 2; ch++) {
                pred[ch] = (int16_t)(b[ch * 4] | (b[ch * 4 + 1] << 8));
                /* ヘッダの step_index は外部入力: 89段の表の
                 * 範囲外を読む前に必ず丸める */
                idx[ch] = ima_clamp_idx(b[ch * 4 + 2]);
            }
        }
        for (int ch = 0; ch < 2; ch++) {
            const uint8_t *nibs = b + 8
                + ch * (SAMPLE_ADPCM_BLOCK_FRAMES / 2);
            int byte = nibs[i / 2];
            int nib = (i & 1) ? (byte >> 4) & 0xF : byte & 0xF;
            out_interleaved[(size_t)f * 2 + ch] =
                ima_decode_nibble(&pred[ch], &idx[ch], nib);
        }
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* QOA ステレオ（格納形式タグの第5形式。§31、検証用）                  */
/*                                                                     */
/* phoboslab の QOA（MIT）。3.2 bit/sample 固定: 20 フレームを       */
/* 64bit スライス（4bit スケールファクタ＋20×3bit 量子化残差）に     */
/* 符号化し、LMS 予測（直近4サンプルの適応予測）で復元する。格納は   */
/* qoa_encode の出力バイト列そのもの（8B ファイルヘッダ＋フレーム    */
/* 列）。フレーム（5120 フレーム）ごとに先頭へ LMS 状態が書かれて    */
/* おり、その単位で再同期できる（ADPCM の 256 フレームブロックと     */
/* 同じ役割）。エンコードと全量デコードは qoa.h の実装を使い、       */
/* ボイスの逐次デコードは同じ TU の qoa_lms_predict /                */
/* qoa_lms_update / qoa_dequant_tab を使うため数値的に一致する。     */
/* ミックスループ内ではメモリ確保をしない                            */
/* ------------------------------------------------------------------ */

/* ステレオ全フレーム（5120 フレーム）のバイト数:
 * 8（フレームヘッダ）+ 2ch × 16（LMS 状態）+ 256 スライス × 2ch × 8。
 * 末尾以外のフレームは全てこの大きさなので、フレーム k の先頭は
 * 8 + k * QOA_FRAME_BYTES_STEREO で求まる */
#define QOA_FRAME_BYTES_STEREO (8 + 2 * 16 + 256 * 2 * 8)

int sample_qoa_encode(const int16_t *interleaved, int frames, Sample *out)
{
    if (!interleaved || frames <= 0 || frames > SND_MAX_FRAMES || !out)
        return 0;
    qoa_desc desc;
    memset(&desc, 0, sizeof(desc));
    desc.channels = 2;
    desc.samplerate = SOUND_RATE;
    desc.samples = (unsigned int)frames;
    unsigned int out_len = 0;
    void *enc = qoa_encode(interleaved, &desc, &out_len);
    if (!enc || out_len == 0) { free(enc); return 0; }
    out->pcm = (int16_t *)enc;
    out->frames = frames;
    out->format = SAMPLE_FMT_QOA_STEREO;
    out->data_bytes = out_len;
    out->src_rate = SOUND_RATE;
    out->src_channels = 2;
    return 1;
}

int sample_qoa_decode_all(const Sample *s, int16_t *out_interleaved)
{
    if (!s || s->format != SAMPLE_FMT_QOA_STEREO || !s->pcm ||
        !out_interleaved || s->frames <= 0 ||
        s->frames > SND_MAX_FRAMES || s->data_bytes == 0 ||
        s->data_bytes > 0x7fffffffu)
        return 0;
    qoa_desc desc;
    memset(&desc, 0, sizeof(desc));
    short *dec = qoa_decode((const unsigned char *)s->pcm,
                            (int)s->data_bytes, &desc);
    if (!dec) return 0;
    int ok = desc.channels == 2 && (int)desc.samples >= s->frames;
    if (ok)
        memcpy(out_interleaved, dec,
               sizeof(int16_t) * (size_t)s->frames * 2);
    free(dec);
    return ok;
}

static uint64_t qoa_rd64(const uint8_t *p)
{
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v = (v << 8) | (uint64_t)p[i];
    return v;
}

/* QOA 製品化（§31）: キー音の QOA 格納は製品既定で有効。
 * 無効化は FUEKEY_SND_QOA=0（A/B 比較用の逃げ道）。ADPCM 検証
 * フック（FUEKEY_SND_ADPCM_TEST）指定時は、そちらの実験を優先
 * して製品変換を行わない（フック側の変換が素通りになる） */
static int snd_qoa_product_enabled(void)
{
    const char *e = FUEKEY_DEV_GETENV("FUEKEY_SND_QOA");
    if (e && strcmp(e, "0") == 0) return 0;
    const char *a = FUEKEY_DEV_GETENV("FUEKEY_SND_ADPCM_TEST");
    if (a && a[0]) return 0;
    return 1;
}

/* PCM16 サンプル（形式0/2）を、その場で QOA ステレオへ変換する
 * 共通処理。モノラル（形式0）は L=R に広げ、ステレオ（形式2）は
 * そのまま符号化する。guard=1 のときはサイズガードを効かせる:
 * QOA は 5120 フレーム単位のフレーム構造（ステレオで 4136B/
 * フレーム＋ヘッダ 8B）のため、ごく短いサンプルでは PCM 格納量
 * 以上になる。その場合は変換せず PCM のまま保持する（境界の
 * 実測根拠は design.md §31 製品化）。変換したら 1、対象外・
 * 失敗・ガード保持なら 0 */
static int sample_make_qoa(Sample *s, int guard)
{
    if (!s || !s->pcm || s->frames <= 0) return 0;
    if (s->format != SAMPLE_FMT_PCM16_MONO &&
        s->format != SAMPLE_FMT_PCM16_STEREO) return 0;
    int16_t *inter = (int16_t *)malloc(sizeof(int16_t) *
                                       (size_t)s->frames * 2);
    if (!inter) return 0;
    if (s->format == SAMPLE_FMT_PCM16_STEREO) {
        memcpy(inter, s->pcm, sizeof(int16_t) * (size_t)s->frames * 2);
    } else {
        for (int i = 0; i < s->frames; i++)
            inter[(size_t)i * 2] = inter[(size_t)i * 2 + 1] = s->pcm[i];
    }
    Sample enc;
    memset(&enc, 0, sizeof(enc));
    int ok = sample_qoa_encode(inter, s->frames, &enc);
    free(inter);
    if (!ok) return 0;
    if (guard && sample_stored_bytes(&enc) >= sample_stored_bytes(s)) {
        free(enc.pcm);
        return 0;
    }
    free(s->pcm);
    *s = enc;
    return 1;
}

/* フレーム frame_idx の先頭にある LMS 状態をボイスへ読み込む
 * （qoa_decode_frame のヘッダ読みと同一手順） */
static void voice_qoa_load_frame(Voice *vc, int frame_idx)
{
    const uint8_t *base = (const uint8_t *)vc->pcm;
    const uint8_t *fp = base + 8 + (size_t)frame_idx
                        * QOA_FRAME_BYTES_STEREO;
    for (int ch = 0; ch < 2; ch++) {
        const uint8_t *lp = fp + 8 + (size_t)ch * 16;
        uint64_t hist = qoa_rd64(lp);
        uint64_t wght = qoa_rd64(lp + 8);
        for (int i = 0; i < QOA_LMS_LEN; i++) {
            vc->qoa_lms[ch].history[i] = (int16_t)(hist >> 48);
            hist <<= 16;
            vc->qoa_lms[ch].weights[i] = (int16_t)(wght >> 48);
            wght <<= 16;
        }
    }
}

/* qoa_expect のフレームを1つデコードして qoa_last へ入れ、
 * qoa_expect を進める。フレーム境界ではフレームヘッダから LMS
 * 状態を読み直す（エンコーダがフレーム先頭の状態を書いている
 * ため、連続デコードと等価） */
static void voice_qoa_decode_next(Voice *vc)
{
    const uint8_t *base = (const uint8_t *)vc->pcm;
    int f = vc->qoa_expect;
    int frame_idx = f / QOA_FRAME_LEN;
    int in_frame = f - frame_idx * QOA_FRAME_LEN;
    if (in_frame == 0) voice_qoa_load_frame(vc, frame_idx);
    int within = in_frame % QOA_SLICE_LEN;
    if (within == 0) {
        int slice_idx = in_frame / QOA_SLICE_LEN;
        const uint8_t *fp = base + 8 + (size_t)frame_idx
                            * QOA_FRAME_BYTES_STEREO;
        const uint8_t *sp = fp + 8 + 2 * 16
            + ((size_t)slice_idx * 2) * 8;
        for (int ch = 0; ch < 2; ch++) {
            uint64_t sl = qoa_rd64(sp + (size_t)ch * 8);
            vc->qoa_sf[ch] = (int)((sl >> 60) & 0xF);
            vc->qoa_slice[ch] = sl << 4;
        }
    }
    for (int ch = 0; ch < 2; ch++) {
        int quantized = (int)((vc->qoa_slice[ch] >> 61) & 0x7);
        int dequant = qoa_dequant_tab[vc->qoa_sf[ch]][quantized];
        int pred = qoa_lms_predict(&vc->qoa_lms[ch]);
        int recon = qoa_clamp_s16(pred + dequant);
        vc->qoa_slice[ch] <<= 3;
        qoa_lms_update(&vc->qoa_lms[ch], recon, dequant);
        vc->qoa_last[ch] = (int16_t)recon;
    }
    vc->qoa_last_idx = f;
    vc->qoa_expect = f + 1;
}

/* ボイスの QOA フレーム取得: ADPCM 版と同型。idx が逐次位置と
 * ずれたら、そのフレームを含む QOA フレームの先頭から（ヘッダで
 * 状態を復元して）読み直す */
static void voice_qoa_frame(Voice *vc, int idx, int16_t lr[2])
{
    if (idx == vc->qoa_last_idx) {
        lr[0] = vc->qoa_last[0];
        lr[1] = vc->qoa_last[1];
        return;
    }
    if (idx != vc->qoa_expect) {
        vc->qoa_expect = idx - (idx % QOA_FRAME_LEN);
        vc->qoa_last_idx = -1;
    }
    while (vc->qoa_expect <= idx) voice_qoa_decode_next(vc);
    lr[0] = vc->qoa_last[0];
    lr[1] = vc->qoa_last[1];
}

/* ボイスの ADPCM フレーム取得: フレーム idx のステレオ値を返す。
 * ミキサの pos は +1.0 ずつ単調に進むため逐次デコードが基本形。
 * 開始・ループ巻き戻し等で idx が逐次位置とずれたら、そのフレーム
 * を含むブロックの先頭から（ヘッダで状態を復元して）読み直す */
static void voice_adpcm_frame(Voice *vc, int idx, int16_t lr[2])
{
    const uint8_t *base = (const uint8_t *)vc->pcm;
    if (idx == vc->ap_last_idx) {
        lr[0] = vc->ap_last[0];
        lr[1] = vc->ap_last[1];
        return;
    }
    if (idx != vc->ap_expect) {
        /* 再同期: ブロック先頭まで戻す（状態はデコード側の
         * ブロック境界処理でヘッダから復元される） */
        vc->ap_expect = idx - (idx % SAMPLE_ADPCM_BLOCK_FRAMES);
        vc->ap_last_idx = -1;
    }
    while (vc->ap_expect <= idx) {
        int f = vc->ap_expect;
        int blk = f / SAMPLE_ADPCM_BLOCK_FRAMES;
        int i = f % SAMPLE_ADPCM_BLOCK_FRAMES;
        const uint8_t *b = base + (size_t)blk * SAMPLE_ADPCM_BLOCK_BYTES;
        if (i == 0) {
            for (int ch = 0; ch < 2; ch++) {
                vc->ap_pred[ch] = (int16_t)(b[ch * 4] |
                                            (b[ch * 4 + 1] << 8));
                vc->ap_idx[ch] = ima_clamp_idx(b[ch * 4 + 2]);
            }
        }
        for (int ch = 0; ch < 2; ch++) {
            const uint8_t *nibs = b + 8
                + ch * (SAMPLE_ADPCM_BLOCK_FRAMES / 2);
            int byte = nibs[i / 2];
            int nib = (i & 1) ? (byte >> 4) & 0xF : byte & 0xF;
            vc->ap_last[ch] = ima_decode_nibble(&vc->ap_pred[ch],
                                                &vc->ap_idx[ch], nib);
        }
        vc->ap_expect = f + 1;
        vc->ap_last_idx = f;
    }
    lr[0] = vc->ap_last[0];
    lr[1] = vc->ap_last[1];
}

/* ------------------------------------------------------------------ */
/* OGG Vorbis 再生時デコード（格納形式タグの第4形式。§29）             */
/*                                                                     */
/* BGM-only の OGG サンプルは圧縮データのまま保持し（形式3）、        */
/* 発音のたびに stb_vorbis デコーダを開いて先頭から逐次デコード       */
/* しながらミックスする。シークはしない（BGM イベントは既存仕様で     */
/* 常に頭から発音される。リワインドはボイス全停止＋再スケジュール     */
/* の既存経路に乗るため、デコーダは発音ごとに開き直されて破綻         */
/* しない）。デコーダは固定プール（OGG_VOICE_MAX 本）で管理し、       */
/* ミックスループ内ではメモリ確保をしない（窓バッファはプール側で     */
/* 使い回す）。上限超過時は最も古い OGG ボイスを止めて枠を空ける       */
/* （設計根拠は design.md §29）                                        */
/* ------------------------------------------------------------------ */

#define OGG_VOICE_MAX     16    /* 同時デコード上限（§29。2026-12-09:
                                   BGM-only 定義が数百に及ぶ譜面（BOF22
                                   Ambivalence: 最大875定義・同時発音の
                                   実測ピーク12）で上限4では再生中ボイス
                                   の奪い合い（steals）が多発し BGM の
                                   一部が途切れたため 16 へ引き上げ） */
#define OGG_VOICE_HARD_MAX 32   /* 検証フック FUEKEY_SND_OGG_SLOTS で
                                   広げられる上限の天井（§30） */
#define OGG_WIN_FRAMES    8192  /* デコード窓（ソースフレーム数） */
#define OGG_DECODE_CHUNK  2048  /* 1回の窓補充でデコードする上限 */

typedef struct {
    stb_vorbis *dec;        /* NULL = 未使用 */
    Voice      *voice;      /* 所有ボイス（所有権の判定は voice 側の
                               active / format / og_slot と突き合わせる） */
    const Sample *sample;   /* dec が開かれているサンプル（プール時の
                               キャッシュキー。非プール時は参照しない） */
    unsigned    last_used;  /* プール時の LRU ティック */
    int16_t    *buf;        /* デコード窓（インターリーブ、使い回し） */
    int         channels;   /* ソースのチャンネル数 (1/2) */
    double      ratio;      /* src_rate / SOUND_RATE */
    int         total_frames; /* ソースの総フレーム数 */
    int         win_start;  /* buf[0] のソースフレーム番号 */
    int         win_len;    /* buf 内の有効フレーム数 */
    int         eof;        /* デコーダが末尾に到達した */
} OggSlot;

/* 同時デコード上限。通常は OGG_VOICE_MAX（§29）。検証フック
 * FUEKEY_SND_OGG_SLOTS（§30）が設定されている場合だけ、その値
 * （1..OGG_VOICE_HARD_MAX に丸める）に広げる。本番経路では env を
 * 設定しない限り従来と完全同一 */
/* env キャッシュ（下の3関数）は発音経路と診断経路の両方から
 * 呼ばれるため、静的状態へのアクセスを直列化する */
static pthread_mutex_t g_ogg_env_mutex = PTHREAD_MUTEX_INITIALIZER;

static int ogg_voice_limit(void)
{
    pthread_mutex_lock(&g_ogg_env_mutex);
    static int limit = OGG_VOICE_MAX;
    static char seen[16] = "\x01";   /* 初回は必ず不一致になる値 */
    const char *env = FUEKEY_DEV_GETENV("FUEKEY_SND_OGG_SLOTS");
    const char *cur = env ? env : "";
    if (strcmp(cur, seen) != 0) {
        snprintf(seen, sizeof(seen), "%s", cur);
        limit = OGG_VOICE_MAX;
        if (cur[0]) {
            long v = strtol(cur, NULL, 10);
            if (v >= 1 && v <= OGG_VOICE_HARD_MAX) limit = (int)v;
        }
    }
    int ret = limit;
    pthread_mutex_unlock(&g_ogg_env_mutex);
    return ret;
}

/* OGG ボイスの集計（検証用。mixer_ogg_stats で読む。§30） */
static long g_ogg_acquires = 0; /* スロット確保に成功した発音数 */
static long g_ogg_steals = 0;   /* 最古ボイスを止めて枠を奪った回数 */
static long g_ogg_drops = 0;    /* 確保失敗で無音になった発音数 */

/* ------------------------------------------------------------------ */
/* OGG デコーダの使い回し（プール化。§30 の検証を経て製品化）        */
/*                                                                     */
/* 従来方式は発音のたびに stb_vorbis_open_memory でデコーダを開き    */
/* 直すため、開設コスト（VM 実測 平均0.50ms・最大3.08ms/回）が       */
/* voice_lock 内で発生し、実機では密集地帯のヒッチとして表面化した   */
/* （§30）。プールでは、使ったデコーダをサンプルに紐付けて開いた     */
/* まま保持し、再発音時は stb_vorbis_seek_start（実測 平均0.009ms）   */
/* で先頭へ戻して再利用する。保持数は上限付き LRU（アイドルなもの    */
/* から追い出す。同時発音中のデコーダは追い出さない）。              */
/* 製品既定で有効。無効化は FUEKEY_SND_OGG_POOL=0（従来の開き直し   */
/* 方式に戻る）。保持上限は FUEKEY_SND_OGG_CACHE（既定 8、1..32）   */
/* で、アイドル保持の目標値として扱う（発音中のデコーダは上限を     */
/* 超えても保持し、上限を理由に発音を落とすことはない）。既定 8 の   */
/* 根拠: QOA 採用後は形式3 の出番は BGM レーンだけで、同時発音      */
/* 上限も 16（2026-12-09 引き上げ）のため、保持は再発音の            */
/* 利く範囲で十分。デコーダ保持の代償は実機で約147kB/個（§30）で、  */
/* 8 個でも約1.2MB に留まる（実機では保持16でヒッチ0・保持32で1回   */
/* を確認済みで、8 は VM 実測でも発音平均が従来の約1/3）             */
/* ------------------------------------------------------------------ */
static long   g_ogg_open_calls = 0;  /* stb_vorbis を実際に開いた回数 */
static double g_ogg_open_ms = 0.0;   /* 開設（open＋長さ取得）の累計 ms */
static long   g_ogg_reuse_calls = 0; /* seek で再利用できた発音数 */
static double g_ogg_seek_ms = 0.0;   /* seek_start の累計 ms */
static long   g_ogg_evict_calls = 0; /* LRU 追い出し回数 */
static unsigned g_ogg_tick = 0;      /* LRU 用の単調カウンタ */

static double ogg_now_ms(void)
{
    return (double)SDL_GetPerformanceCounter() * 1000.0 /
           (double)SDL_GetPerformanceFrequency();
}

/* プール有効判定（製品既定は有効。FUEKEY_SND_OGG_POOL=0 で無効） */
static int ogg_pool_enabled(void)
{
    pthread_mutex_lock(&g_ogg_env_mutex);
    static int enabled = 1;
    static char seen[16] = "\x01";   /* 初回は必ず不一致になる値 */
    const char *env = FUEKEY_DEV_GETENV("FUEKEY_SND_OGG_POOL");
    const char *cur = env ? env : "";
    if (strcmp(cur, seen) != 0) {
        snprintf(seen, sizeof(seen), "%s", cur);
        enabled = strcmp(cur, "0") != 0 ? 1 : 0;
    }
    int ret = enabled;
    pthread_mutex_unlock(&g_ogg_env_mutex);
    return ret;
}

#define OGG_DEC_CACHE_DEFAULT 8   /* デコーダ保持上限の製品既定（§30） */

/* デコーダ保持上限（FUEKEY_SND_OGG_CACHE） */
static int ogg_dec_cache_limit(void)
{
    pthread_mutex_lock(&g_ogg_env_mutex);
    static int limit = OGG_DEC_CACHE_DEFAULT;
    static char seen[16] = "\x01";
    const char *env = FUEKEY_DEV_GETENV("FUEKEY_SND_OGG_CACHE");
    const char *cur = env ? env : "";
    if (strcmp(cur, seen) != 0) {
        snprintf(seen, sizeof(seen), "%s", cur);
        limit = OGG_DEC_CACHE_DEFAULT;
        if (cur[0]) {
            long v = strtol(cur, NULL, 10);
            if (v >= 1 && v <= OGG_VOICE_HARD_MAX) limit = (int)v;
        }
    }
    int ret = limit;
    pthread_mutex_unlock(&g_ogg_env_mutex);
    return ret;
}

/* デコーダの開設・閉鎖を voice_lock の外で行うための受け渡し
 * （第2回レビュー指摘9）: stb_vorbis_open_memory は平均0.5ms・
 * 最大数msかかり、voice_lock（= SDL オーディオコールバックの
 * 停止）の中で行うとそのまま音声ヒッチになる。発音側はロック外で
 * ogg_preopen してからロック内でスロットへ採用（adopt）し、
 * 追い出された旧デコーダは detached として受け取ってロック外で
 * 閉じる。プールヒット（seek 再利用、約0.009ms）だけは従来どおり
 * ロック内で完結する */
typedef struct {
    void   *dec;          /* stb_vorbis*（開設済み・未採用） */
    int16_t *buf;         /* デコード窓の予備（スロットに無ければ採用） */
    int     channels;
    double  ratio;
    int     total_frames;
} OggPreopen;

#ifdef HAVE_STB_VORBIS
static OggSlot g_ogg_slots[OGG_VOICE_HARD_MAX];

/* スロットを空にする。旧デコーダは閉じずに *detached へ渡す
 * （呼び出し側がロック外で ogg_dec_close する）。窓バッファは
 * スロットに残して使い回す */
static void ogg_slot_detach(OggSlot *sl, void **detached)
{
    if (sl->dec && detached && !*detached) *detached = sl->dec;
    else if (sl->dec) stb_vorbis_close(sl->dec);   /* 想定外の二重目 */
    sl->dec = NULL;
    sl->voice = NULL;
    sl->sample = NULL;
    sl->last_used = 0;
    sl->win_start = 0;
    sl->win_len = 0;
    sl->eof = 0;
}

static void ogg_slot_close(OggSlot *sl)
{
    void *detached = NULL;
    ogg_slot_detach(sl, &detached);
    if (detached) stb_vorbis_close((stb_vorbis *)detached);
}

/* ロック外でデコーダを開く。成功で 1。ヘッダの素性（チャンネル・
 * レート・長さ）はここで検証し、細工された OGG で窓バッファや
 * フレーム数計算を溢れさせない */
static int ogg_preopen(const Sample *s, OggPreopen *pre)
{
    memset(pre, 0, sizeof(*pre));
    if (!s || !s->pcm || s->data_bytes == 0 ||
        s->data_bytes > 0x7fffffffu ||
        s->src_channels < 1 || s->src_channels > 2 ||
        !snd_rate_ok(s->src_rate))
        return 0;
    pre->buf = (int16_t *)malloc(sizeof(int16_t) *
                                 (size_t)OGG_WIN_FRAMES * 2);
    if (!pre->buf) return 0;
    int err = 0;
    double t0 = ogg_now_ms();
    stb_vorbis *dec = stb_vorbis_open_memory(
        (const unsigned char *)s->pcm, (int)s->data_bytes, &err, NULL);
    if (!dec) { free(pre->buf); pre->buf = NULL; return 0; }
    stb_vorbis_info info = stb_vorbis_get_info(dec);
    unsigned int len = stb_vorbis_stream_length_in_samples(dec);
    if (info.channels < 1 || info.channels > 2 ||
        !snd_rate_ok(info.sample_rate) || len == 0 ||
        len > 0x7fffffffu ||
        !snd_converted_frames((int64_t)len, info.sample_rate, NULL)) {
        stb_vorbis_close(dec);
        free(pre->buf);
        pre->buf = NULL;
        return 0;
    }
    pre->dec = dec;
    pre->channels = info.channels;
    pre->ratio = (double)info.sample_rate / (double)SOUND_RATE;
    pre->total_frames = (int)len;
    g_ogg_open_calls++;
    g_ogg_open_ms += ogg_now_ms() - t0;
    return 1;
}

/* 未採用のまま残った開設済みデコーダと予備バッファを捨てる
 * （ロック外で呼ぶ） */
static void ogg_preopen_dispose(OggPreopen *pre)
{
    if (pre->dec) stb_vorbis_close((stb_vorbis *)pre->dec);
    free(pre->buf);
    memset(pre, 0, sizeof(*pre));
}

static void ogg_dec_close(void *dec)
{
    if (dec) stb_vorbis_close((stb_vorbis *)dec);
}

/* 開設済みデコーダをスロットへ採用する（voice_lock 保持下）。
 * pre にデコーダが無ければ -2（ロック外で開設して再試行せよ） */
static int ogg_slot_adopt(OggSlot *sl, Voice *vc, const Sample *s,
                          OggPreopen *pre)
{
    if (!pre || !pre->dec) return -2;
    if (!sl->buf) {
        sl->buf = pre->buf;
        pre->buf = NULL;
    }
    sl->dec = (stb_vorbis *)pre->dec;
    pre->dec = NULL;
    sl->voice = vc;
    sl->sample = s;
    sl->channels = pre->channels;
    sl->ratio = pre->ratio;
    sl->total_frames = pre->total_frames;
    sl->win_start = 0;
    sl->win_len = 0;
    sl->eof = 0;
    return 1;
}

/* スロット idx が発音中のボイスに使われているか */
static int ogg_slot_busy_idx(int idx)
{
    const OggSlot *sl = &g_ogg_slots[idx];
    const Voice *o = sl->voice;
    return sl->dec && o && o->active &&
           o->format == SAMPLE_FMT_OGG_VORBIS && o->og_slot == idx;
}

/* プールヒット（開設なしで seek 再利用できるスロット）があるか。
 * 発音側が「ロック外で先に開設する必要があるか」を決めるための
 * 予備判定（voice_lock 保持下で呼ぶ）。判定後にボイスが終わっても
 * ヒットは消えない（アイドル化するだけ）ため、開設の要否は安定する */
static int ogg_pool_hit_available(const Sample *s)
{
    int limit = ogg_voice_limit();
    int busy = 0;
    Voice *oldest = NULL;
    int oi = -1;
    for (int i = 0; i < OGG_VOICE_HARD_MAX; i++) {
        OggSlot *sl = &g_ogg_slots[i];
        if (!sl->dec) continue;
        if (ogg_slot_busy_idx(i)) {
            busy++;
            Voice *o = sl->voice;
            if (!oldest || o->started < oldest->started) {
                oldest = o;
                oi = i;
            }
            continue;
        }
        if (sl->sample == s) return 1;
    }
    /* 満杯で最古を奪う場合、そのスロットが s 用ならヒットになる */
    if (busy >= limit && oi >= 0 && g_ogg_slots[oi].sample == s)
        return 1;
    return 0;
}

/* vc 用のスロットを確保する。空き/失効スロットを優先し、全て
 * 使用中なら最も古い OGG ボイスを止めて奪う。成功でスロット番号、
 * 失敗で -1、開設済みデコーダが要るのに無い場合 -2
 * （voice_lock 保持下で呼ぶ。旧デコーダは *detached へ） */
static int ogg_slot_acquire(Voice *vc, const Sample *s,
                            OggPreopen *pre, void **detached)
{
    /* 開設に失敗しているなら、既存スロット・ボイスを壊す前に
     * 返す（壊れた OGG を叩くたびに無関係な音を失わない） */
    if (!pre->dec) return -2;
    int limit = ogg_voice_limit();
    for (int i = 0; i < limit; i++) {
        OggSlot *sl = &g_ogg_slots[i];
        if (ogg_slot_busy_idx(i) && sl->voice != vc) continue;
        ogg_slot_detach(sl, detached);
        int r = ogg_slot_adopt(sl, vc, s, pre);
        if (r < 0) return r;
        vc->og_slot = i;
        g_ogg_acquires++;
        return i;
    }
    Voice *oldest = NULL;
    int oi = -1;
    for (int i = 0; i < limit; i++) {
        Voice *o = g_ogg_slots[i].voice;
        if (o && o->active && o->format == SAMPLE_FMT_OGG_VORBIS &&
            o->og_slot == i &&
            (!oldest || o->started < oldest->started)) {
            oldest = o;
            oi = i;
        }
    }
    if (!oldest) return -1;
    oldest->active = 0;
    oldest->og_slot = -1;
    ogg_slot_detach(&g_ogg_slots[oi], detached);
    int r = ogg_slot_adopt(&g_ogg_slots[oi], vc, s, pre);
    if (r < 0) return r;
    vc->og_slot = oi;
    g_ogg_acquires++;
    g_ogg_steals++;
    return oi;
}

/* スロットを vc へ割り当てる。dec が s 用に開かれていれば
 * seek_start で先頭へ戻して再利用し（プールの本筋）、そうでなければ
 * 開設済みデコーダを採用する。成功で 1、開設が要れば -2
 * （voice_lock 保持下で呼ぶ。旧デコーダは *detached へ） */
static int ogg_slot_bind(OggSlot *sl, int idx, Voice *vc,
                         const Sample *s, OggPreopen *pre,
                         void **detached)
{
    if (sl->dec && sl->sample == s) {
        double t0 = ogg_now_ms();
        stb_vorbis_seek_start(sl->dec);
        g_ogg_seek_ms += ogg_now_ms() - t0;
        g_ogg_reuse_calls++;
        sl->voice = vc;
    } else {
        ogg_slot_detach(sl, detached);
        int r = ogg_slot_adopt(sl, vc, s, pre);
        if (r < 0) return r;
    }
    sl->win_start = 0;
    sl->win_len = 0;
    sl->eof = 0;
    sl->last_used = ++g_ogg_tick;
    vc->og_slot = idx;
    g_ogg_acquires++;
    return 1;
}

/* プール版のスロット確保（FUEKEY_SND_OGG_POOL 時。voice_lock
 * 保持下で呼ぶ）。同時発音数の上限は従来どおり ogg_voice_limit()
 * で、満杯なら最も古いボイスを止める（そのデコーダはキャッシュに
 * 残る）。デコーダの保持上限は ogg_dec_cache_limit() で、アイドルな
 * デコーダだけを LRU で追い出す。成功でスロット番号、失敗で -1、
 * 開設済みデコーダが要るのに無い場合 -2 */
static int ogg_slot_acquire_pooled(Voice *vc, const Sample *s,
                                   OggPreopen *pre, void **detached)
{
    int limit = ogg_voice_limit();
    int cap = ogg_dec_cache_limit();
    int busy = 0, cached = 0;
    int hit = -1, empty = -1, lru = -1;
    unsigned lru_tick = 0;
    Voice *oldest = NULL;
    int oi = -1;
    for (int i = 0; i < OGG_VOICE_HARD_MAX; i++) {
        OggSlot *sl = &g_ogg_slots[i];
        if (!sl->dec) { if (empty < 0) empty = i; continue; }
        cached++;
        if (ogg_slot_busy_idx(i)) {
            busy++;
            Voice *o = sl->voice;
            if (!oldest || o->started < oldest->started) {
                oldest = o;
                oi = i;
            }
            continue;
        }
        if (sl->sample == s) { if (hit < 0) hit = i; continue; }
        if (lru < 0 || sl->last_used < lru_tick) {
            lru = i;
            lru_tick = sl->last_used;
        }
    }
    /* 開設失敗時は、プールヒット（アイドル、または満杯で奪う
     * 最古が s 用）でない限り、steal/evict の前に返す */
    if (!pre->dec && hit < 0 &&
        !(busy >= limit && oi >= 0 &&
          g_ogg_slots[oi].sample == s))
        return -2;
    int stole = 0;
    if (busy >= limit) {
        if (!oldest) return -1;
        oldest->active = 0;
        oldest->og_slot = -1;
        stole = 1;
        /* 奪ったスロットはアイドルになる。s 用なら hit として、
         * そうでなければ LRU 候補として扱い直す */
        if (g_ogg_slots[oi].sample == s) {
            if (hit < 0) hit = oi;
        } else if (lru < 0 || g_ogg_slots[oi].last_used < lru_tick) {
            lru = oi;
            lru_tick = g_ogg_slots[oi].last_used;
        }
    }
    int idx = -1, evict = 0;
    if (hit >= 0) idx = hit;
    else if (empty >= 0 && cached < cap) idx = empty;
    else if (lru >= 0) { idx = lru; evict = 1; }
    else if (empty >= 0) idx = empty;
    if (idx < 0) return -1;
    int r = ogg_slot_bind(&g_ogg_slots[idx], idx, vc, s, pre, detached);
    if (r < 0) return r;
    if (stole) g_ogg_steals++;
    if (evict) g_ogg_evict_calls++;
    return idx;
}

/* 全スロットを解放する（デコーダは保持データへの参照を持つため、
 * サンプル解放より前に必ず閉じる） */
static void ogg_slots_release_all(void)
{
    for (int i = 0; i < OGG_VOICE_HARD_MAX; i++)
        ogg_slot_close(&g_ogg_slots[i]);
}

/* 全スロットを空にし、デコーダを detached 配列へ渡す
 * （voice_lock 保持下。閉鎖はロック外で ogg_dec_close） */
static int ogg_slots_detach_all(void **detached, int max_detached)
{
    int n = 0;
    for (int i = 0; i < OGG_VOICE_HARD_MAX; i++) {
        void *d = NULL;
        ogg_slot_detach(&g_ogg_slots[i], &d);
        if (d && n < max_detached) detached[n++] = d;
        else if (d) stb_vorbis_close((stb_vorbis *)d);
    }
    return n;
}

/* サンプル s を参照するアイドルなプールデコーダを無効化する
 * （voice_lock 保持下）。常駐サンプルを退避・解放する前に必ず
 * 呼ぶこと: デコーダは圧縮データ（s->pcm）への参照を持ち続け、
 * 解放後に再利用されると UAF になる。また同じアドレスに別の
 * サンプルが再配置された場合の誤ヒットも防ぐ（世代番号の代わり）。
 * 発音中のスロットが s を参照していたら -1（解放してはいけない）。
 * 成功時は detached へ渡したデコーダ数を返す */
static int ogg_slots_invalidate_sample(const Sample *s,
                                       void **detached,
                                       int max_detached)
{
    for (int i = 0; i < OGG_VOICE_HARD_MAX; i++)
        if (g_ogg_slots[i].sample == s && ogg_slot_busy_idx(i))
            return -1;
    int n = 0;
    for (int i = 0; i < OGG_VOICE_HARD_MAX; i++) {
        if (g_ogg_slots[i].sample != s) continue;
        void *d = NULL;
        ogg_slot_detach(&g_ogg_slots[i], &d);
        if (d && n < max_detached) detached[n++] = d;
        else if (d) stb_vorbis_close((stb_vorbis *)d);
    }
    return n;
}

/* フレーム f と f+1 が窓内に入るまでデコードを進める */
static void ogg_slot_ensure(OggSlot *sl, int f)
{
    while (!sl->eof && sl->win_start + sl->win_len <= f + 1) {
        if (sl->win_len >= OGG_WIN_FRAMES) {
            int drop = (f - 1) - sl->win_start;
            if (drop <= 0) break;
            if (drop > sl->win_len) drop = sl->win_len;
            memmove(sl->buf,
                    sl->buf + (size_t)drop * (size_t)sl->channels,
                    (size_t)(sl->win_len - drop) * (size_t)sl->channels
                        * sizeof(int16_t));
            sl->win_len -= drop;
            sl->win_start += drop;
            continue;
        }
        int space = OGG_WIN_FRAMES - sl->win_len;
        int want = space > OGG_DECODE_CHUNK ? OGG_DECODE_CHUNK : space;
        int n = stb_vorbis_get_samples_short_interleaved(
            sl->dec, sl->channels,
            sl->buf + (size_t)sl->win_len * (size_t)sl->channels,
            want * sl->channels);
        if (n <= 0) { sl->eof = 1; break; }
        sl->win_len += n;
    }
}

static void ogg_slot_read(OggSlot *sl, int f, int16_t lr[2])
{
    lr[0] = 0;
    lr[1] = 0;
    if (f < 0 || f >= sl->total_frames) return;
    ogg_slot_ensure(sl, f);
    int i = f - sl->win_start;
    if (i < 0 || i >= sl->win_len) return;
    const int16_t *p = sl->buf + (size_t)i * (size_t)sl->channels;
    lr[0] = p[0];
    lr[1] = sl->channels > 1 ? p[1] : p[0];
}

/* §47 高速路（小数部 0 での第2フェッチ／第2リード省略）の A/B
 * 逃げ道。FUEKEY_SND_NOFASTPATH=1 で §47 以前の動作（常時2回
 * フェッチ＋補間）に戻る。selftest のビット完全性検証からは
 * sound_fastpath_override で切り替える（env より優先）。
 * 2026-12-05 の実機 A/B で §47 バイナリの音・動作のぶつ切りが
 * 確定し、高速路とライター小片化の切り分け用に設けた。高速路
 * 自体は selftest でビット完全を実証済み（check_s47_fastpath） */
/* override はメイン側から書かれ音声コールバックから読まれるため
 * アトミックにし、env 既定は pthread_once で一度だけ確定させる
 * （従来も初回読みで固定されていた） */
static SDL_atomic_t g_fastpath_override = { -1 };   /* -1 = env 既定 */
void sound_fastpath_override(int on)
{
    SDL_AtomicSet(&g_fastpath_override, on < 0 ? -1 : (on ? 1 : 0));
}
static int g_fastpath_env = 1;
static void snd_fastpath_env_init(void)
{
    const char *e = FUEKEY_DEV_GETENV("FUEKEY_SND_NOFASTPATH");
    g_fastpath_env = (e && strcmp(e, "1") == 0) ? 0 : 1;
}
static int snd_fastpath_enabled(void)
{
    int ov = SDL_AtomicGet(&g_fastpath_override);
    if (ov >= 0) return ov;
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, snd_fastpath_env_init);
    return g_fastpath_env;
}

/* ボイスの OGG フレーム取得: 出力フレーム idx（SOUND_RATE 換算）に
 * 対応するソース位置を線形補間で返す。pos は +1.0 ずつ単調に進む
 * ため、デコーダは逐次に追随する */
static void voice_ogg_frame(Voice *vc, int idx, float *out_l, float *out_r)
{
    *out_l = 0.0f;
    *out_r = 0.0f;
    if (vc->og_slot < 0 || vc->og_slot >= OGG_VOICE_HARD_MAX) return;
    OggSlot *sl = &g_ogg_slots[vc->og_slot];
    if (!sl->dec || sl->voice != vc) return;
    double sp = (double)idx * sl->ratio;
    int f0 = (int)sp;
    double fr = sp - f0;
    int16_t v0[2], v1[2];
    ogg_slot_read(sl, f0, v0);
    if (fr == 0.0 && snd_fastpath_enabled()) {
        /* 補間不要（ソースが SOUND_RATE と同レート等）:
         * 第2リードと補間は結果を変えないので省く */
        *out_l = (float)(v0[0] * (1.0 / 32768.0));
        *out_r = (float)(v0[1] * (1.0 / 32768.0));
        return;
    }
    ogg_slot_read(sl, f0 + 1, v1);
    double l = v0[0] + (v1[0] - (double)v0[0]) * fr;
    double r = v0[1] + (v1[1] - (double)v0[1]) * fr;
    *out_l = (float)(l * (1.0 / 32768.0));
    *out_r = (float)(r * (1.0 / 32768.0));
}

/* ループ巻き戻し: デコーダを先頭へ戻し、窓を空にする */
static void voice_ogg_rewind(Voice *vc)
{
    if (vc->og_slot < 0 || vc->og_slot >= OGG_VOICE_HARD_MAX) return;
    OggSlot *sl = &g_ogg_slots[vc->og_slot];
    if (!sl->dec || sl->voice != vc) return;
    stb_vorbis_seek_start(sl->dec);
    sl->win_start = 0;
    sl->win_len = 0;
    sl->eof = 0;
}
#else  /* !HAVE_STB_VORBIS */
static int ogg_preopen(const Sample *s, OggPreopen *pre)
{
    (void)s;
    memset(pre, 0, sizeof(*pre));
    return 0;
}
static void ogg_preopen_dispose(OggPreopen *pre)
{
    free(pre->buf);
    memset(pre, 0, sizeof(*pre));
}
static void ogg_dec_close(void *dec) { (void)dec; }
static int ogg_pool_hit_available(const Sample *s)
{
    (void)s;
    return 0;
}
static int ogg_slot_acquire(Voice *vc, const Sample *s,
                            OggPreopen *pre, void **detached)
{
    (void)vc; (void)s; (void)pre; (void)detached;
    return -1;
}
static int ogg_slot_acquire_pooled(Voice *vc, const Sample *s,
                                   OggPreopen *pre, void **detached)
{
    (void)vc; (void)s; (void)pre; (void)detached;
    return -1;
}
static void ogg_slots_release_all(void) {}
static int ogg_slots_detach_all(void **detached, int max_detached)
{
    (void)detached; (void)max_detached;
    return 0;
}
static int ogg_slots_invalidate_sample(const Sample *s,
                                       void **detached,
                                       int max_detached)
{
    (void)s; (void)detached; (void)max_detached;
    return 0;
}
static void voice_ogg_frame(Voice *vc, int idx, float *out_l, float *out_r)
{
    (void)vc; (void)idx;
    *out_l = 0.0f;
    *out_r = 0.0f;
}
static void voice_ogg_rewind(Voice *vc) { (void)vc; }
#endif /* HAVE_STB_VORBIS */

/* OGG 形式の全量デコード（検証用）: ソースレートでデコードして
 * から SOUND_RATE へ線形リサンプルし、ステレオ int16 インターリーブ
 * 列（モノラルソースは L=R）で返す。成功で 1 */
int sample_ogg_decode_all(const Sample *s, int16_t *out_interleaved)
{
#ifdef HAVE_STB_VORBIS
    if (!s || s->format != SAMPLE_FMT_OGG_VORBIS || !s->pcm ||
        !out_interleaved || s->frames <= 0 ||
        s->frames > SND_MAX_FRAMES || s->data_bytes == 0 ||
        s->data_bytes > 0x7fffffffu ||
        s->src_channels < 1 || s->src_channels > 2 ||
        !snd_rate_ok(s->src_rate))
        return 0;
    int err = 0;
    stb_vorbis *dec = stb_vorbis_open_memory(
        (const unsigned char *)s->pcm, (int)s->data_bytes, &err, NULL);
    if (!dec) return 0;
    stb_vorbis_info info = stb_vorbis_get_info(dec);
    if (info.channels < 1 || info.channels > 2 ||
        !snd_rate_ok(info.sample_rate)) {
        stb_vorbis_close(dec);
        return 0;
    }
    int channels = info.channels;
    unsigned int ulen = stb_vorbis_stream_length_in_samples(dec);
    if (ulen == 0 || ulen > 0x7fffffffu ||
        !snd_converted_frames((int64_t)ulen, info.sample_rate, NULL)) {
        stb_vorbis_close(dec);
        return 0;
    }
    int total = (int)ulen;
    if (total <= 0) { stb_vorbis_close(dec); return 0; }
    int16_t *raw = (int16_t *)malloc(sizeof(int16_t) * (size_t)total *
                                     (size_t)channels);
    if (!raw) { stb_vorbis_close(dec); return 0; }
    int got = 0;
    while (got < total) {
        int n = stb_vorbis_get_samples_short_interleaved(
            dec, channels, raw + (size_t)got * (size_t)channels,
            (total - got) * channels);
        if (n <= 0) break;
        got += n;
    }
    stb_vorbis_close(dec);
    if (got <= 0) { free(raw); return 0; }
    int rate = info.sample_rate;
    for (int i = 0; i < s->frames; i++) {
        double sp = (double)i * rate / SOUND_RATE;
        int idx = (int)sp;
        double fr = sp - idx;
        if (idx >= got) idx = got - 1;
        if (idx < 0) idx = 0;
        for (int ch = 0; ch < 2; ch++) {
            int sc = channels > 1 ? ch : 0;
            double v = raw[(size_t)idx * (size_t)channels + sc];
            if (idx + 1 < got)
                v += (raw[(size_t)(idx + 1) * (size_t)channels + sc]
                      - v) * fr;
            out_interleaved[(size_t)i * 2 + ch] = (int16_t)lrint(v);
        }
    }
    free(raw);
    return 1;
#else
    (void)s; (void)out_interleaved;
    return 0;
#endif
}

/* Sample をボイスへ載せる（形式タグと ADPCM デコード状態の
 * 初期化を含む。PCM/ADPCM 共通の入口） */
static void voice_setup_sample(Voice *vc, const Sample *s)
{
    vc->pcm = s->pcm;
    vc->frames = s->frames;
    vc->end_pos = -1.0;   /* スライス打ち切りは既定で無効 */
    vc->format = s->format;
    vc->ap_expect = -1;
    vc->ap_last_idx = -1;
    vc->qoa_expect = -1;
    vc->qoa_last_idx = -1;
    vc->og_slot = -1;
}
static MixerStats g_stats;

/* 分割読み込みで「登録できたのに発音時点で常駐していなかった」
 * 音の件数（mixer_play から数える。mixer_play の bank は const
 * のため、ミキサー統計と同じくファイル静的に持つ。bank_load で
 * リセットし、bank_free の stats 行と bank_stream_stats で読む。
 * 同時に鳴るバンクは1つだけという前提） */
static long g_snd_stream_miss = 0;

/* ミックス波形タップ（開発/検証用）: 設定されている間、mixer_render が
 * ブロックごとに「マスター段前の素の合成 (raw)」と「マスター段通過後の
 * 最終出力 (out)」をコールバックへ渡す。--mixdump での波形書き出しと、
 * --test での歪み量計測に使う。本番再生では未設定（コストゼロ） */
static MixTapFn g_mix_tap = NULL;
static void *g_mix_tap_ud = NULL;
static float *g_tap_raw = NULL;
static int g_tap_raw_cap = 0;

/* voice_lock の実体は後方（デバイス管理の節）。タップの付け外しは
 * 音声コールバック（mixer_render のタップ読み）と競合するため、
 * 同じロックで直列化する */
static void voice_lock(void);
static void voice_unlock(void);

void sound_mix_tap_set(MixTapFn fn, void *ud)
{
    voice_lock();
    g_mix_tap = fn;
    g_mix_tap_ud = ud;
    voice_unlock();
}

/* マスター段（ラウンドK で再設計。経緯はラウンドJ 分と合わせて読む）。
 *
 * ラウンドJ の静的ソフトクリッパー（|x|<=0.89 素通り + u/(1+u)）は
 * 実機で「まだ割れる」と報告された。原因は方式そのものより動作点で、
 * ステージング無しでは持続音（0dB 張り付きで録られたループ材等）が
 * 常時カーブの圧縮域に居座り、波形が持続的に変形していた（YU-RA-GI
 * 全曲模擬: 最も重なる 10 秒区間でクレストが 5.9dB まで潰れ、最適
 * ゲイン比への差分エネルギー = 歪み代理指標 0.047）。
 *
 * リファレンス（ユーザーが正解として渡した YouTube のプレイ動画音声、
 * 同譜面）を実測すると、再生チェーンは次と同定できた:
 *   - 全区間の RMS がこちらの素ミックス比でほぼ一定に約 -5.8dB
 *     （= ゲイン約 0.52〜0.55 のステージング）
 *   - ピークは全 5 秒窓で 0dBFS に張り付き、最密区間のクレストは
 *     10.5dB（線形に 0.55 倍しただけだと 14.7dB → ピークだけを
 *     抑えるリミッター型の処理が入っている）
 * Windows (WASAPI 共有モード) ではオーディオエンジンが float で
 * ミックスし最終段でピークリミッターを通すため、アプリ側が素通し
 * でも最終出力はハードクリップしにくい。LR2 の DirectSound 経路も
 * 現行 Windows では同じエンジンを通る。本実装はその動作点を自前に
 * 再現する:
 *   1. ステージングゲイン 0.55 × ユーザーボリューム（cfg の
 *      master_volume、既定 100%）で素ミックスを一段下げる。
 *      これだけで ±1.0 超過は全サンプルの 0.13% まで減る。
 *   2. エンベロープ追従ピークリミッター（天井 0.99）: ピーク検出は
 *      即時、ゲインの引き下げは即時、回復は τ=100ms で滑らかに。
 *      波形の形を保ったままピークだけを抑えるため、静的カーブより
 *      歪みが小さい（同区間の代理指標 0.019、ラウンドJ の 4 割）。
 *      env >= |x| が常に成り立つので出力は数学的に天井を超えない。
 * 音源側の事情: YU-RA-GI の WAV は中央値ピーク 0.945、46 件中 21 件が
 * 0.99 超で録られており、同時発音すれば合計が 3 を超えるのは必然。
 * LR2 / beatoraja にも同時発音数の自動正規化は無い（#VOLWAV ×
 * マスター音量のみ）ため、対策はマスター段の側が正道になる。
 * パラメータ（0.55 / 100ms / 0.99）はリファレンス実測への当てはめ:
 * 出力 RMS 0.234（リファレンス 0.236）、最密区間クレスト 10.9dB
 * （同 10.5dB）。選定の詳細は charttest.c の check_roundk_audio。 */
#define MASTER_STAGE_GAIN 0.55
#define MASTER_CEILING    0.99
/* リリース/回復の時定数 100ms に対する1サンプルの係数 (44100Hz) */
#define MASTER_ENV_DECAY  0.9997733   /* exp(-1/(44100*0.100)) */
#define MASTER_GAIN_RISE  0.0002267   /* 1 - exp(-1/(44100*0.100)) */

static double g_mst_env = 0.0;      /* ピークエンベロープ */
static double g_mst_gain = 1.0;     /* リミッターの現在ゲイン */
static double g_mst_volume = 1.0;   /* ユーザーボリューム (1.0=100%) */

void sound_set_master_volume(double volume)
{
    if (volume < 0.0) volume = 0.0;
    if (volume > 2.0) volume = 2.0;
    g_mst_volume = volume;
}

static void master_reset(void)
{
    g_mst_env = 0.0;
    g_mst_gain = 1.0;
}

/* ステレオリンクド版（§29）: エンベロープは max(|L|,|R|) で取り、
 * 両チャンネルへ共通のゲインを掛ける。チャンネル独立にリミッターを
 * 掛けると定位とラウドネスが崩れるためリンクさせる。モノラル入力
 * （L=R）では従来の master_process と数値的に同一になる */
static void master_process_stereo(double *pl, double *pr)
{
    double gain0 = MASTER_STAGE_GAIN * g_mst_volume;
    double l = *pl * gain0;
    double r = *pr * gain0;
    double al = l < 0.0 ? -l : l;
    double ar = r < 0.0 ? -r : r;
    double ax = al > ar ? al : ar;
    if (ax > g_mst_env) g_mst_env = ax;
    else g_mst_env *= MASTER_ENV_DECAY;
    double gt = g_mst_env > MASTER_CEILING ? MASTER_CEILING / g_mst_env
                                            : 1.0;
    if (gt < g_mst_gain) {
        g_mst_gain = gt;                       /* 引き下げは即時 */
        g_stats.limited_samples++;
    } else {
        g_mst_gain += (gt - g_mst_gain) * MASTER_GAIN_RISE;
    }
    *pl = l * g_mst_gain;
    *pr = r * g_mst_gain;
}
static SDL_AudioDeviceID g_dev = 0;
static int g_manual = 0;
static volatile uint64_t g_clock_frames = 0;
static uint64_t g_voice_seq = 0;
/* 開けたデバイスの実際の spec（SDL_OpenAudioDevice の obtained）。
 * ALLOW_ANY_CHANGE 付きで開く場合、コールバックはこの形式で呼ばれる
 * （SDL が希望形式へ変換してくれるわけではない）ため、コールバック側で
 * ミキサー出力（44100Hz/F32/ステレオ）からこの形式へ変換する。
 * マスタークロックは常に SOUND_RATE 換算のフレーム数で数える。 */
static SDL_AudioSpec g_dev_have;
static float *g_cb_scratch = NULL;   /* コールバック用ミキサー出力バッファ */
static int g_cb_scratch_cap = 0;
/* 非44.1kHzデバイス向けリサンプルの位相・持ち越し状態
 * （第2回レビュー指摘2）。従来はコールバックごとに
 * mix_frames = floor(dev_frames * 44100 / freq) と端数を切り捨て
 * ていたため、48kHz・1024samples では毎回0.8フレーム分マスター
 * クロックが遅れ、約0.085%（2分で約102ms）累積ドリフトした
 * （128samples では約0.51%、2分で約600ms）。現在は小数位相
 * g_cb_phase と、描画済みだが未消費の末尾フレーム（最大2）を
 * 次のコールバックへ持ち越すことで、平均レートを厳密に一致させ
 * ドリフトを有界（数フレーム以内）に保つ。デバイスを開く/閉じる
 * たびにリセットする */
static double g_cb_phase = 0.0;      /* 次デバイスフレームのソース位置
                                        （持ち越し先頭からの相対） */
static float  g_cb_carry[4 * 2];     /* 描画済み未消費フレーム（ステレオ） */
static int    g_cb_carry_len = 0;    /* そのフレーム数 (0..2) */

static void cb_resample_reset(void)
{
    g_cb_phase = 0.0;
    g_cb_carry_len = 0;
}
/* 実機切り分け用: SDL コールバックが実際に呼ばれた回数と、その
 * フレーム数（デバイス形式換算）。bank_free の stats 行で
 * peak_in/peak_out と合わせて出す。「ミキサーは非無音を描いているのに
 * デバイスへ届いていない」のか「ミキサー自体が無音」のかを数値で
 * 分けるための計測（2026-12-06、Mac 実機でキー音が鳴らない件）。 */
static volatile uint64_t g_cb_calls = 0;
static volatile uint64_t g_cb_frames = 0;

/* ラウンドY: ヒッチ計測用に、ミックス処理（mixer_render の全呼び出し
 * 経路 = sound_pump / SDL コールバック / ALSA・OSS writer スレッド）
 * にかかった PerformanceCounter ティックを累積する。フレーム境界で
 * main.c が sound_mix_ticks_take で読み取って 0 に戻す。writer
 * スレッドからの加算と main からの読み取りは競合しうるが、診断用の
 * 近似値で足りるため単純な加算にしている */
static Uint64 g_hitch_mix_ticks = 0;

uint64_t sound_mix_ticks_take(void)
{
    Uint64 v = g_hitch_mix_ticks;
    g_hitch_mix_ticks = 0;
    return v;
}

/* ミックスバスはインターリーブステレオ（§29）: out は frames
 * フレーム = 2*frames 個の float（偶数=L / 奇数=R）。
 * マスタークロックは従来どおりフレーム数で進める（チャンネル数
 * では割らない・掛けない。判定/タイミング不変の根拠） */
static void mixer_render(float *out, int frames)
{
    Uint64 hitch_t0 = SDL_GetPerformanceCounter();
    const int fastpath = snd_fastpath_enabled();
    {   /* 同時発音数の観測（診断用、チャンク頭で数える） */
        int act = 0;
        for (int v = 0; v < VOICE_COUNT; v++)
            if (g_voices[v].active) act++;
        if ((uint64_t)act > g_stats.peak_voices)
            g_stats.peak_voices = (uint64_t)act;
    }
    float *raw = NULL;
    if (g_mix_tap) {
        if (g_tap_raw_cap < frames * 2) {
            float *nb = realloc(g_tap_raw,
                                sizeof(float) * (size_t)frames * 2);
            if (nb) { g_tap_raw = nb; g_tap_raw_cap = frames * 2; }
        }
        raw = g_tap_raw_cap >= frames * 2 ? g_tap_raw : NULL;
    }
    for (int i = 0; i < frames; i++) {
        double mixl = 0.0, mixr = 0.0;
        for (int v = 0; v < VOICE_COUNT; v++) {
            Voice *vc = &g_voices[v];
            if (!vc->active) continue;
            /* bmson スライスの打ち切り: スライス終了位置に達した
             * ボイスは形式によらず止める（ミスしたノートの区間を
             * 前のスライスが鳴らし続けないための境界） */
            if (!vc->is_beep && vc->end_pos >= 0.0 && vc->pos >= vc->end_pos) {
                vc->active = 0;
                continue;
            }
            if (vc->is_beep) {
                double env = vc->total > 0 ? (double)vc->remain / (double)vc->total : 0.0;
                double b = sin(vc->phase) * 0.6 * env;
                mixl += b;
                mixr += b;
                vc->phase += 2.0 * 3.14159265358979323846 * vc->freq / SOUND_RATE;
                if (vc->phase > 2.0 * 3.14159265358979323846)
                    vc->phase -= 2.0 * 3.14159265358979323846;
                if (--vc->remain <= 0) vc->active = 0;
            } else if (vc->format == SAMPLE_FMT_PCM16_MONO) {
                int idx = (int)vc->pos;
                if (idx >= vc->frames) {
                    if (vc->loop && vc->frames > 0) {
                        vc->pos -= vc->frames;
                        idx = (int)vc->pos;
                    } else { vc->active = 0; continue; }
                }
                double fr = vc->pos - idx;
                /* ラウンドAC: バンクは int16 保持。読み出し時に
                 * 1/32768 を掛けて従来の float 値域に戻す。
                 * pos は +1.0 刻みで常に整数位置にあるため fr は
                 * 通常 0 で、その場合は第2フェッチと補間が結果を
                 * 変えない（(x)*0 の加算は恒等）ので丸ごと省く */
                double s = vc->pcm[idx] * (1.0 / 32768.0);
                if ((fr != 0.0 || !fastpath) && idx + 1 < vc->frames)
                    s += (vc->pcm[idx + 1] * (1.0 / 32768.0) - s) * fr;
                mixl += s * vc->gain;
                mixr += s * vc->gain;
                vc->pos += 1.0;
                if ((int)vc->pos >= vc->frames) {
                    if (vc->loop) vc->pos -= vc->frames;
                    else vc->active = 0;
                }
            } else if (vc->format == SAMPLE_FMT_PCM16_STEREO) {
                int idx = (int)vc->pos;
                if (idx >= vc->frames) {
                    if (vc->loop && vc->frames > 0) {
                        vc->pos -= vc->frames;
                        idx = (int)vc->pos;
                    } else { vc->active = 0; continue; }
                }
                double fr = vc->pos - idx;
                double sl = vc->pcm[(size_t)idx * 2] * (1.0 / 32768.0);
                double sr = vc->pcm[(size_t)idx * 2 + 1] * (1.0 / 32768.0);
                if ((fr != 0.0 || !fastpath) && idx + 1 < vc->frames) {
                    sl += (vc->pcm[(size_t)(idx + 1) * 2]
                           * (1.0 / 32768.0) - sl) * fr;
                    sr += (vc->pcm[(size_t)(idx + 1) * 2 + 1]
                           * (1.0 / 32768.0) - sr) * fr;
                }
                mixl += sl * vc->gain;
                mixr += sr * vc->gain;
                vc->pos += 1.0;
                if ((int)vc->pos >= vc->frames) {
                    if (vc->loop) vc->pos -= vc->frames;
                    else vc->active = 0;
                }
            } else if (vc->format == SAMPLE_FMT_ADPCM_STEREO) {
                /* デコードしながら再生し、L/R を分離して渡す（§29。
                 * §27 の (L+R)/2 合流は廃止） */
                int idx = (int)vc->pos;
                if (idx >= vc->frames) {
                    if (vc->loop && vc->frames > 0) {
                        vc->pos -= vc->frames;
                        idx = (int)vc->pos;
                    } else { vc->active = 0; continue; }
                }
                double fr = vc->pos - idx;
                int16_t lr[2];
                voice_adpcm_frame(vc, idx, lr);
                double sl = lr[0] * (1.0 / 32768.0);
                double sr = lr[1] * (1.0 / 32768.0);
                if ((fr != 0.0 || !fastpath) && idx + 1 < vc->frames) {
                    int16_t lr2[2];
                    voice_adpcm_frame(vc, idx + 1, lr2);
                    sl += (lr2[0] * (1.0 / 32768.0) - sl) * fr;
                    sr += (lr2[1] * (1.0 / 32768.0) - sr) * fr;
                }
                mixl += sl * vc->gain;
                mixr += sr * vc->gain;
                vc->pos += 1.0;
                if ((int)vc->pos >= vc->frames) {
                    if (vc->loop) vc->pos -= vc->frames;
                    else vc->active = 0;
                }
            } else if (vc->format == SAMPLE_FMT_QOA_STEREO) {
                /* QOA: デコードしながら再生し、L/R を分離して
                 * 渡す（ADPCM 分岐と同型。§31） */
                int idx = (int)vc->pos;
                if (idx >= vc->frames) {
                    if (vc->loop && vc->frames > 0) {
                        vc->pos -= vc->frames;
                        idx = (int)vc->pos;
                    } else { vc->active = 0; continue; }
                }
                double fr = vc->pos - idx;
                int16_t lr[2];
                voice_qoa_frame(vc, idx, lr);
                double sl = lr[0] * (1.0 / 32768.0);
                double sr = lr[1] * (1.0 / 32768.0);
                if ((fr != 0.0 || !fastpath) && idx + 1 < vc->frames) {
                    int16_t lr2[2];
                    voice_qoa_frame(vc, idx + 1, lr2);
                    sl += (lr2[0] * (1.0 / 32768.0) - sl) * fr;
                    sr += (lr2[1] * (1.0 / 32768.0) - sr) * fr;
                }
                mixl += sl * vc->gain;
                mixr += sr * vc->gain;
                vc->pos += 1.0;
                if ((int)vc->pos >= vc->frames) {
                    if (vc->loop) vc->pos -= vc->frames;
                    else vc->active = 0;
                }
            } else {   /* SAMPLE_FMT_OGG_VORBIS: デコードしながら再生 */
                int idx = (int)vc->pos;
                if (idx >= vc->frames) {
                    if (vc->loop && vc->frames > 0) {
                        vc->pos -= vc->frames;
                        idx = (int)vc->pos;
                        voice_ogg_rewind(vc);
                    } else { vc->active = 0; continue; }
                }
                float fl, frr;
                voice_ogg_frame(vc, idx, &fl, &frr);
                mixl += fl * vc->gain;
                mixr += frr * vc->gain;
                vc->pos += 1.0;
                if ((int)vc->pos >= vc->frames) {
                    if (vc->loop) {
                        vc->pos -= vc->frames;
                        voice_ogg_rewind(vc);
                    } else vc->active = 0;
                }
            }
        }
        /* マスター段: リンクド・リミッターを通す。診断統計は段の
         * 前後でピークとクリップ量を数える（ラウンドJ。ステレオ化
         * 後もフレーム単位で数え、ピークは両チャンネルの最大） */
        {
            double al = mixl < 0.0 ? -mixl : mixl;
            double ar = mixr < 0.0 ? -mixr : mixr;
            double araw = al > ar ? al : ar;
            if (araw > g_stats.peak_in) g_stats.peak_in = araw;
            if (araw > 1.0) g_stats.over_samples++;
            g_stats.total_samples++;
            if (raw) {
                raw[(size_t)i * 2] = (float)mixl;
                raw[(size_t)i * 2 + 1] = (float)mixr;
            }
            master_process_stereo(&mixl, &mixr);
            al = mixl < 0.0 ? -mixl : mixl;
            ar = mixr < 0.0 ? -mixr : mixr;
            double aout = al > ar ? al : ar;
            if (aout > g_stats.peak_out) g_stats.peak_out = aout;
            if (aout >= 1.0) g_stats.ceiling_samples++;
        }
        out[(size_t)i * 2] = (float)mixl;
        out[(size_t)i * 2 + 1] = (float)mixr;
    }
    g_clock_frames += (uint64_t)frames;
    if (g_mix_tap && raw) g_mix_tap(g_mix_tap_ud, raw, out, frames);
    g_hitch_mix_ticks += SDL_GetPerformanceCounter() - hitch_t0;
}

/* デバイス形式の1サンプルを書き込む（ミキサー出力は float -1..1） */
static void cb_put_sample(Uint8 *p, SDL_AudioFormat fmt, float v)
{
    if (v > 1.0f) v = 1.0f;
    if (v < -1.0f) v = -1.0f;
    switch (fmt) {
    case AUDIO_F32SYS: { float f = v; memcpy(p, &f, 4); } break;
    case AUDIO_S16SYS: { Sint16 s = (Sint16)(v * 32767.0f); memcpy(p, &s, 2); } break;
    case AUDIO_S32SYS: { Sint32 s = (Sint32)(v * 2147483647.0f); memcpy(p, &s, 4); } break;
    case AUDIO_U8:     *p = (Uint8)(128 + (int)(v * 127.0f)); break;
    case AUDIO_S8:     *(Sint8 *)p = (Sint8)(v * 127.0f); break;
    case AUDIO_U16SYS: { Uint16 s = (Uint16)(32768 + (int)(v * 32767.0f)); memcpy(p, &s, 2); } break;
    default:           { Sint16 s = (Sint16)(v * 32767.0f); memcpy(p, &s, 2); } break;
    }
}

/* ミキサー出力 mix[0..mix_frames)（SOUND_RATE/F32/インターリーブ
 * ステレオ、§29）を、デバイス形式 (freq/format/channels) の
 * dev_frames フレームへ変換して out に書く。線形補間リサンプル＋
 * 形式変換。デバイスが 2ch なら L/R をそのまま、1ch なら
 * (L+R)/2 にダウンミックス、3ch 以上は L/R＋残りへ平均を出す */
static void convert_mix_to_dev(const float *mix, int mix_frames,
                               Uint8 *out, int dev_frames,
                               int freq, SDL_AudioFormat format,
                               int channels, double phase)
{
    int bytes_per_sample = SDL_AUDIO_BITSIZE(format) / 8;
    int frame_size = bytes_per_sample * channels;
    for (int i = 0; i < dev_frames; i++) {
        double src = phase + (double)i * SOUND_RATE / freq;
        int idx = (int)src;
        double fr = src - idx;
        int i0 = idx < mix_frames ? idx : mix_frames - 1;
        double l = mix[(size_t)i0 * 2];
        double r = mix[(size_t)i0 * 2 + 1];
        if (idx + 1 < mix_frames) {
            l += (mix[(size_t)(idx + 1) * 2] - l) * fr;
            r += (mix[(size_t)(idx + 1) * 2 + 1] - r) * fr;
        }
        Uint8 *p = out + (size_t)i * frame_size;
        for (int ch = 0; ch < channels; ch++) {
            double v = channels == 1 ? (l + r) * 0.5
                       : ch == 0 ? l
                       : ch == 1 ? r
                       : (l + r) * 0.5;
            cb_put_sample(p + (size_t)ch * bytes_per_sample,
                          format, (float)v);
        }
    }
}

static void audio_callback(void *userdata, Uint8 *stream, int len)
{
    (void)userdata;
    int bytes_per_sample = (SDL_AUDIO_BITSIZE(g_dev_have.format) / 8);
    if (bytes_per_sample <= 0 || g_dev_have.channels <= 0 ||
        g_dev_have.freq <= 0) {
        memset(stream, 0, (size_t)len);
        return;
    }
    int frame_size = bytes_per_sample * g_dev_have.channels;
    int dev_frames = len / frame_size;
    if (dev_frames <= 0) return;
    g_cb_calls++;
    g_cb_frames += (uint64_t)dev_frames;

    /* 標準 spec（44100/F32/ステレオ）そのものなら変換なしで直接描く */
    if (g_dev_have.freq == SOUND_RATE && g_dev_have.format == AUDIO_F32SYS &&
        g_dev_have.channels == 2) {
        mixer_render((float *)stream, dev_frames);
        return;
    }

    /* デバイスのフレーム数に対応するミキサーフレーム数（SOUND_RATE
     * 換算）。位相アキュムレータ方式（g_cb_phase のコメント参照）:
     * 今回必要なソースフレームは、最後のデバイスフレームの補間に
     * 要る分まで描画し、未消費の末尾は次回へ持ち越す。マスター
     * クロックは mixer_render が描画分だけ進めるため、持ち越し分
     * だけ最大2フレーム先行するが累積はしない。
     * スクラッチはインターリーブステレオ（フレームあたり 2 float） */
    const double ratio = (double)SOUND_RATE / (double)g_dev_have.freq;
    int mix_frames;
    double phase = 0.0;
    if (g_dev_have.freq == SOUND_RATE) {
        /* 同レート（形式/チャンネルだけ違う）: 従来どおり1対1 */
        mix_frames = dev_frames;
        cb_resample_reset();
    } else {
        phase = g_cb_phase;
        mix_frames = (int)(phase + (double)(dev_frames - 1) * ratio) + 2;
    }
    if (mix_frames * 2 > g_cb_scratch_cap) {
        float *nb = realloc(g_cb_scratch,
                            sizeof(float) * (size_t)mix_frames * 2);
        if (!nb) { memset(stream, 0, (size_t)len); return; }
        g_cb_scratch = nb;
        g_cb_scratch_cap = mix_frames * 2;
    }
    int carry = g_dev_have.freq == SOUND_RATE ? 0 : g_cb_carry_len;
    if (carry > mix_frames) carry = mix_frames;
    if (carry > 0)
        memcpy(g_cb_scratch, g_cb_carry,
               sizeof(float) * (size_t)carry * 2);
    if (mix_frames > carry)
        mixer_render(g_cb_scratch + (size_t)carry * 2,
                     mix_frames - carry);
    convert_mix_to_dev(g_cb_scratch, mix_frames, stream, dev_frames,
                       g_dev_have.freq, g_dev_have.format,
                       g_dev_have.channels, phase);
    if (g_dev_have.freq != SOUND_RATE) {
        /* 消費位置の整数部までを捨て、残りを次回へ持ち越す。
         * ratio > 1（低レートデバイス）では描画分を全て消費して
         * 位相だけが1以上に残る場合がある（次回その分だけ先の
         * フレームから描画する） */
        double end = phase + (double)dev_frames * ratio;
        int consumed = (int)end;
        if (consumed > mix_frames) consumed = mix_frames;
        int leftover = mix_frames - consumed;
        if (leftover > 4) leftover = 4;   /* 理論上は最大2 */
        if (leftover > 0)
            memcpy(g_cb_carry,
                   g_cb_scratch + (size_t)(mix_frames - leftover) * 2,
                   sizeof(float) * (size_t)leftover * 2);
        g_cb_carry_len = leftover;
        g_cb_phase = end - (double)consumed;
    }
}

/* オーディオを開く試行を1回分行う。成功したら g_dev を設定して 1。
 * 試行内容と失敗理由はすべてログに残す（実機切り分け用）。
 * devname が NULL でなければ、そのデバイス名で明示的に開く
 * （デバイス列挙を経由しない経路）。
 * freq/format/channels/samples はデバイスへ要求する spec。
 * SDL_AUDIO_ALLOW_ANY_CHANGE を付けるため、デバイスが受け付けた
 * 実際の spec が have として返り、コールバックはその形式で呼ばれる
 * （変換は audio_callback 側で行う）。 */
static int sound_try_open_spec(const char *tag, const char *devname,
                               int freq, SDL_AudioFormat format,
                               int channels, int samples)
{
    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = freq;
    want.format = format;
    want.channels = (Uint8)channels;
    want.samples = (Uint16)samples;
    want.callback = audio_callback;
    /* ハードウェアが受け付ける spec へ交渉させる（ALLOW_ANY_CHANGE）。
     * この場合コールバックは obtained の形式で呼ばれるので、実際の
     * spec を g_dev_have に控え、コールバック側でミキサー出力から
     * 変換する（audio_callback 参照） */
    g_dev = SDL_OpenAudioDevice(devname, 0, &want, &have,
                                SDL_AUDIO_ALLOW_ANY_CHANGE);
    if (g_dev == 0) {
        SDL_Log("sound: open failed [%s] driver=%s device=%s "
                "want=%dHz/0x%x/%dch/%dsmp: %s",
                tag, SDL_GetCurrentAudioDriver(),
                devname ? devname : "(default)",
                freq, (unsigned)format, channels, samples, SDL_GetError());
        return 0;
    }
    g_dev_have = have;
    cb_resample_reset();   /* 新しいデバイスでは位相を持ち越さない */
    /* コールバック用スクラッチを確保しておく（コールバック内での
     * 確保を避ける。mix_frames は dev frames の SOUND_RATE 換算で、
     * スクラッチはインターリーブステレオ分＝2倍の float 数） */
    {
        int need = have.freq > 0
                 ? (int)((int64_t)have.samples * SOUND_RATE / have.freq
                         + 256) * 2
                 : 0;
        if (need > g_cb_scratch_cap) {
            float *nb = realloc(g_cb_scratch, sizeof(float) * (size_t)need);
            if (nb) { g_cb_scratch = nb; g_cb_scratch_cap = need; }
        }
    }
    SDL_Log("sound: opened [%s] driver=%s device=%s freq=%d format=0x%x "
            "channels=%d samples=%d",
            tag, SDL_GetCurrentAudioDriver(),
            devname ? devname : "(default)", have.freq,
            (unsigned)have.format, (int)have.channels, (int)have.samples);
    return 1;
}

/* アプリの標準 spec（44100Hz / F32 / ステレオ / 1024 samples、
 * 設計メモ §9＋§29。ALLOW_ANY_CHANGE のため、モノラルしか受け付け
 * ないデバイスではモノラルで開かれ、convert_mix_to_dev が
 * ダウンミックスして出す） */
static int sound_try_open_named(const char *tag, const char *devname)
{
    return sound_try_open_spec(tag, devname, SOUND_RATE, AUDIO_F32SYS,
                               2, 1024);
}

static int sound_try_open(const char *tag)
{
    return sound_try_open_named(tag, NULL);
}

/* オープン成功時の共通後処理（再生開始） */
static int sound_open_ok(void)
{
    g_manual = 0;
    SDL_PauseAudioDevice(g_dev, 0);
    return 1;
}

/* ALSA の PCM 名を指定して開く試行。SDL の ALSA バックエンドは
 * AllowsArbitraryDeviceNames が無効で、デバイス名の明示オープンが
 * SDL コア側で "No such device." になってしまう（実機で dmix が
 * 一度も届いていなかったのはこのため）。代わりにバックエンドは
 * 既定オープン時に環境変数 AUDIODEV を PCM 名として読む
 * （SDL_alsa_audio.c の get_audio_device）ため、そちら経由で
 * plughw / hw / dmix 等の PCM を試す。AUDIODEV は呼び出し側で
 * 元の値へ戻すこと。 */

/* ------------------------------------------------------------------ */
/* FUEKEY169: 直接 OSS / 直接 ALSA / audioserver 管理 / dsp 生診断は   */
/* ここにあった約1,390行を実削除した（Miyoo/MinUI 固有。由来と       */
/* 行番号は src/core/SOUND_PORT_PLAN.md と NOTES.md 参照）             */
/* ------------------------------------------------------------------ */

int sound_init(void)
{
    master_reset();
    /* FUEKEY169: 出力は SDL のみに削減（SOUND_PORT_PLAN.md）。
     * Miyoo版の試行順序 (1)OSS直接 (2)ALSA直接 (3)SDL (4)audioserver
     * 停止再試行 (5)手動 は、(3) の標準 spec 試行（短い間隔で2回まで）と
     * 手動フォールバックだけに縮めた。macOS では SDL が CoreAudio
     * バックエンドで開く */
    if (!SDL_GetCurrentAudioDriver()) {
        if (SDL_AudioInit(NULL) != 0)
            SDL_Log("sound: SDL_AudioInit failed: %s", SDL_GetError());
    }
    if (SDL_GetCurrentAudioDriver()) {
        for (int attempt = 0; attempt < 2; attempt++) {
            if (attempt > 0) SDL_Delay(150);
            if (sound_try_open("default")) return sound_open_ok();
        }
    }
    SDL_Log("sound: SDL open failed - manual clock fallback");
    g_manual = 1;
    return 0;
}

void sound_init_manual(void)
{
    cb_resample_reset();
    ogg_slots_release_all();
    memset(g_voices, 0, sizeof(g_voices));
    g_clock_frames = 0;
    g_manual = 1;
    g_dev = 0;
    master_reset();
}

int sound_is_manual(void) { return g_manual; }

void sound_pump(int frames)
{
    static float scratch[4096];   /* インターリーブステレオ 2048 フレーム分 */
    while (frames > 0) {
        int n = frames > 2048 ? 2048 : frames;
        mixer_render(scratch, n);
        frames -= n;
    }
}

uint64_t sound_clock_frames(void)
{
    /* FUEKEY169: SDL/手動とも mixer_render の描画済みフレーム数が
     * マスタークロック（Miyoo版の OSS 消費基準分岐は削除） */
    return g_clock_frames;
}

void sound_set_paused(int paused)
{
    if (g_dev) SDL_PauseAudioDevice(g_dev, paused ? 1 : 0);
    /* 手動モード: pump を止めれば時計も音も止まるので追加処理は不要 */
}

void sound_shutdown(void)
{
    if (g_dev) {
        SDL_CloseAudioDevice(g_dev);
        g_dev = 0;
    }
    cb_resample_reset();
    ogg_slots_release_all();
    memset(g_voices, 0, sizeof(g_voices));
    g_clock_frames = 0;
}

void sound_force_manual(void)
{
    if (g_dev) {
        SDL_CloseAudioDevice(g_dev);
        g_dev = 0;
    }
    cb_resample_reset();
    g_manual = 1;
    SDL_Log("sound: audio device disabled - manual clock mode");
}

/* ------------------------------------------------------------------ */
/* マスタークロック暴走ガード（sound.h の仕様コメント参照）           */
/* ------------------------------------------------------------------ */

#define GUARD_MIN_WALL_MS 1000u     /* この実時間までは判定しない */
#define GUARD_AHEAD_MS    1000.0    /* これ以上先行したら異常候補 */
#define GUARD_RATIO       1.5       /* かつ実時間のこの倍率以上 */

void sound_clock_guard_arm(SoundClockGuard *g, uint64_t clock_frames,
                           uint32_t wall_ms)
{
    g->base_frames = clock_frames;
    g->base_ms = wall_ms;
    g->armed = 1;
    g->tripped = 0;
}

static double guard_audio_ms(const SoundClockGuard *g, uint64_t clock_frames)
{
    if (clock_frames <= g->base_frames) return 0.0;
    return (double)(clock_frames - g->base_frames) * 1000.0 / SOUND_RATE;
}

double sound_clock_guard_ratio(const SoundClockGuard *g,
                               uint64_t clock_frames, uint32_t wall_ms)
{
    if (!g->armed) return 1.0;
    uint32_t wall = wall_ms - g->base_ms;   /* Uint32 の差分（ラップ安全） */
    if (wall == 0) return 1.0;
    return guard_audio_ms(g, clock_frames) / (double)wall;
}

int sound_clock_guard_check(SoundClockGuard *g, uint64_t clock_frames,
                            uint32_t wall_ms, double *ratio_out)
{
    double ratio = sound_clock_guard_ratio(g, clock_frames, wall_ms);
    if (ratio_out) *ratio_out = ratio;
    if (!g->armed || g->tripped) return 0;
    uint32_t wall = wall_ms - g->base_ms;
    if (wall < GUARD_MIN_WALL_MS) return 0;
    double audio_ms = guard_audio_ms(g, clock_frames);
    if (audio_ms - (double)wall >= GUARD_AHEAD_MS &&
        audio_ms >= (double)wall * GUARD_RATIO) {
        g->tripped = 1;
        return 1;
    }
    return 0;
}

/* 空きボイス確保（無ければ最も古いものを奪う）。呼び出し側でロック済み前提も可 */
static Voice *voice_alloc(void)
{
    Voice *oldest = &g_voices[0];
    for (int v = 0; v < VOICE_COUNT; v++) {
        if (!g_voices[v].active) return &g_voices[v];
        if (g_voices[v].started < oldest->started) oldest = &g_voices[v];
    }
    g_stats.voice_steals++;   /* 全ボイス再生中＝最古を打ち切って奪う */
    return oldest;
}

static void voice_lock(void)
{
    /* FUEKEY169: 描画は SDL コールバックのみ。デバイスのロックで
     * ボイス配列を保護する（Miyoo版の OSS/ALSA writer 共有分岐は削除）。
     * 手動モードではデバイスが無いので無ロック（同一スレッド前提） */
    if (g_dev) SDL_LockAudioDevice(g_dev);
}
static void voice_unlock(void)
{
    if (g_dev) SDL_UnlockAudioDevice(g_dev);
}

/* fail_reason はストリーミング時にワーカースレッドが書くため、
 * 読み出しは rt ミューテックス経由にする（実体は分割読み込みの節） */
static int snd_fail_reason_get(const SoundBank *bank, int id);

static void mixer_play_impl(const SoundBank *bank, int wav_id, float gain,
                            double offset_ms, int cont, double end_ms)
{
    if (wav_id < 0 || wav_id >= BMS_MAX_DEFS) return;
    if (!bank->loaded[wav_id]) return;
    const Sample *s = &bank->samples[wav_id];
    if (!s->pcm || s->frames <= 0) {
        /* 分割読み込み: 登録はできているのにデコードが間に合わず
         * 常駐していない音は、無音でやり過ごして件数だけ数える
         * （BGA の layer_miss 相当）。恒久的に不在の定義
         * （fail_reason が立っている）は数えない */
        if (bank->streaming &&
            snd_fail_reason_get(bank, wav_id) == BANK_FAIL_NONE)
            g_snd_stream_miss++;
        return;
    }
    /* OGG 形式は、プールヒットでない限りデコーダ開設が要る。
     * 開設は voice_lock の外で済ませる（ロック内開設は音声
     * コールバックを数ms止めるヒッチになる。指摘9）。開設中も
     * 旧ボイスは鳴り続け、リトリガー停止はロック取得後に行う */
    OggPreopen pre;
    memset(&pre, 0, sizeof(pre));
    int pre_tried = 0;
    if (s->format == SAMPLE_FMT_OGG_VORBIS) {
        int need_open = 1;
        if (ogg_pool_enabled()) {
            voice_lock();
            need_open = !ogg_pool_hit_available(s);
            voice_unlock();
        }
        if (need_open) {
            pre_tried = 1;
            ogg_preopen(s, &pre);   /* 失敗時は pre.dec == NULL */
        }
    }
    void *detached = NULL;
    voice_lock();
    /* ロック取得までの間に退避等でサンプルが外れていたら鳴らさない */
    if (!s->pcm || s->frames <= 0) {
        voice_unlock();
        ogg_preopen_dispose(&pre);
        if (bank->streaming &&
            snd_fail_reason_get(bank, wav_id) == BANK_FAIL_NONE)
            g_snd_stream_miss++;
        return;
    }
    /* bmson の継続ノート（c=true）: スライス境界（end_ms）が無い
     * 場合のみ、同じ音が再生中なら再スタートしない（2026-12-06 の
     * 暫定仕様）。境界がある場合はスライス単位で鳴らし分けるのが
     * 正しい姿で、前のスライスは境界で自動的に打ち切られるため、
     * ここを通さず通常経路（リトリガー停止＋開始位置からの再生）
     * へ進む（2026-12-07、他の BMS プレイヤーの仕様に合わせて
     * 「叩いたノートの区間だけ鳴る」へ改修） */
    if (cont) {
        /* 再スタートしないのは「同じスライスが既に鳴っている」
         * 場合だけ: 再生中ボイスの位置がこのスライスの開始位置を
         * 過ぎているとき。前のスライスが境界直前でまだ残っている
         * 場合は、ここで止めず通常経路で開始位置から鳴らし直す
         * （境界跨ぎのタイミングで発音が消える競合の回避） */
        double off_frames = offset_ms > 0.0
            ? offset_ms * (double)SOUND_RATE / 1000.0 : 0.0;
        for (int v = 0; v < VOICE_COUNT; v++) {
            const Voice *old = &g_voices[v];
            if (old->active && !old->is_beep && old->wav_id == wav_id &&
                old->pos > off_frames + 1.0 &&
                (old->end_pos < 0.0 || old->end_pos > off_frames + 1.0)) {
                voice_unlock();
                ogg_preopen_dispose(&pre);
                return;
            }
        }
    }
    /* 同一 #WAV ID のリトリガー仕様（ラウンドJ）: BMS プレイヤーの
     * 標準（LR2 / beatoraja 等）では、同じ定義の音を再度鳴らすときは
     * 再生中の同一 ID を止めて頭から鳴らし直す（頭出し）。長い BGM
     * ループ材をその尺より短い間隔で打ち直す譜面はこの仕様が前提で、
     * 流しっぱなしに重ねるとループが二重に聞こえる。キー音・BGM の
     * 別は付けず、mixer_play を通る全ての音に一律適用する（両者は
     * 同じ発音経路であり、プレイヤー実装でも区別されない）。
     * LN の音は頭のワンショットのみで継続音は無いため、この停止で
     * LN の音が途中で切れることはない。 */
    for (int v = 0; v < VOICE_COUNT; v++) {
        Voice *old = &g_voices[v];
        if (old->active && !old->is_beep && old->wav_id == wav_id) {
            old->active = 0;
            g_stats.retrigger_stops++;
        }
    }
    Voice *vc = voice_alloc();
    memset(vc, 0, sizeof(*vc));
    vc->active = 1;
    voice_setup_sample(vc, s);
    /* bmson スライス再生: 開始位置はファイル内のオフセット。
     * BMS（offset_ms=0）では従来どおり先頭から */
    vc->pos = offset_ms > 0.0 ? offset_ms * (double)SOUND_RATE / 1000.0
                              : 0.0;
    if (vc->pos >= (double)vc->frames) {
        /* 開始位置が末尾以遠: ボイスを active のまま残すと
         * ゾンビボイスとして枠と集計を汚すため必ず止める */
        vc->active = 0;
        voice_unlock();
        ogg_preopen_dispose(&pre);
        return;
    }
    /* スライス終了位置（ファイル内 ms → フレーム）。開始位置より
     * 後ろでなければ無効として末尾まで鳴らす */
    if (end_ms > offset_ms) {
        double ep = end_ms * (double)SOUND_RATE / 1000.0;
        if (ep > vc->pos) vc->end_pos = ep;
    }
    vc->gain = gain;
    vc->wav_id = wav_id;
    vc->started = ++g_voice_seq;
    /* OGG 形式はデコーダスロットを確保できなければ鳴らさない
     * （§29: 上限超過時は acquire 側で最も古い OGG ボイスを
     * 止めて枠を空ける） */
    if (vc->format == SAMPLE_FMT_OGG_VORBIS) {
        int r = ogg_pool_enabled()
              ? ogg_slot_acquire_pooled(vc, s, &pre, &detached)
              : ogg_slot_acquire(vc, s, &pre, &detached);
        if (r == -2 && !pre_tried) {
            /* 予備判定後に状況が変わって開設が要るようになった
             * 場合の保険: ボイスを止めたままロックを外し、開設
             * してから確保し直す（開設をロック内で行わない） */
            vc->active = 0;
            voice_unlock();
            ogg_dec_close(detached);
            detached = NULL;
            pre_tried = 1;
            ogg_preopen(s, &pre);
            voice_lock();
            r = ogg_pool_enabled()
              ? ogg_slot_acquire_pooled(vc, s, &pre, &detached)
              : ogg_slot_acquire(vc, s, &pre, &detached);
            if (r >= 0) vc->active = 1;
        }
        if (r < 0) {
            vc->active = 0;
            vc->og_slot = -1;
            g_ogg_drops++;
        }
    }
    voice_unlock();
    /* 追い出された旧デコーダの閉鎖と、未採用の開設分はロック外で */
    ogg_dec_close(detached);
    ogg_preopen_dispose(&pre);
}

void mixer_play(const SoundBank *bank, int wav_id, float gain)
{
    mixer_play_impl(bank, wav_id, gain, 0.0, 0, 0.0);
}

/* bmson スライス再生用: offset_ms はファイル内のスライス開始位置、
 * end_ms は終了位置（0 = ファイル末尾まで）。再生は end_ms で
 * 打ち切られるため、叩いたノートの区間だけが鳴り、ミスした
 * ノートの区間は無音になる。cont=1（継続ノート）は、境界が無い
 * 場合に限り「再生中なら再スタートしない」旧来の扱いになる */
void mixer_play_slice(const SoundBank *bank, int wav_id, float gain,
                      double offset_ms, int cont, double end_ms)
{
    mixer_play_impl(bank, wav_id, gain, offset_ms, cont, end_ms);
}

void mixer_beep(float freq, int ms)
{
    voice_lock();
    Voice *vc = voice_alloc();
    memset(vc, 0, sizeof(*vc));
    vc->active = 1;
    vc->is_beep = 1;
    vc->wav_id = -1;
    vc->freq = freq;
    vc->total = vc->remain = (SOUND_RATE * ms) / 1000;
    vc->started = ++g_voice_seq;
    voice_unlock();
}

/* ------------------------------------------------------------------ */
/* メニュー BGM（2026-11-23: 選曲画面の試行。本人が作ったループ材を */
/* 画面入場時に PCM へデコードしてループ再生する。キー音バンクとは   */
/* 独立に持ち、停止時に解放する。wav_id は専用の -2 を使い、キー音の  */
/* リトリガー（同一 ID 停止）やビープ（-1）と衝突しない）              */
/* ------------------------------------------------------------------ */
/* メニュー表示中のメインスレッドの CPU 寄せ（2026-11-23 ラウンド3）。
 * 呼び出しスレッド（＝メインスレッド）のアフィニティを切り替える。
 * メニュー中は CPU0 に寄せ、書き込みスレッド（CPU1 固定）と
 * audioserver に CPU1 を空ける。演奏へ移る時に全 CPU へ戻す
 * （動画スケジューラが演奏中の寄せを別途管理する） */
/* ラウンドCT（isover ヒッチの A/B 実験）: メインスレッドの CPU 親和性を
 * env FUEKEY_EXP_MAIN_AFF=0|1 で固定する実験フック。main() の序盤
 * （優先度設定の直後）から呼ばれる。検証モードは選曲画面を経由せず
 * sound_menu_sched が呼ばれないため、起動時点で適用する。未指定・
 * 不正値なら何もしない（製品動作どおり）。ワーカー側の実験フックは
 * snd_worker_main 側にあり、こちらで狭まった継承マスクはそちらで
 * 条件に応じて全 CPU に戻される */
void sound_exp_main_sched(void)
{
    /* FUEKEY169: CPU アフィニティは macOS に無いため no-op
     * （Miyoo版の pthread_setaffinity_np 実装は削除。API のみ残す） */
}

void sound_menu_sched(int menu)
{
    (void)menu;   /* FUEKEY169: no-op（上記参照） */
}

#define MENUBGM_WAV_ID (-2)
static int load_one(const char *fullpath, Sample *out, int *reason);
static int load_one_ex(const char *fullpath, Sample *out, int *reason,
                       int keep_stereo);
static Sample g_menubgm_sample;
static int    g_menubgm_loaded = 0;

int menubgm_start(const char *path)
{
    sound_menu_sched(1);
    if (g_menubgm_loaded) return 1;   /* 再生中なら何もしない */
    int reason = 0;
    Sample s;
    memset(&s, 0, sizeof(s));
    /* §29: メニュー BGM はステレオソースをステレオのまま読み込む
     * （ファイル自体は従来どおり。モノラルソースは形式0 のまま） */
    if (!load_one_ex(path, &s, &reason, 1)) {
        SDL_Log("menubgm: cannot load %s (reason %d)", path, reason);
        return 0;
    }
    voice_lock();
    Voice *vc = voice_alloc();
    memset(vc, 0, sizeof(*vc));
    vc->active = 1;
    voice_setup_sample(vc, &s);
    vc->pos = 0.0;
    vc->gain = 1.0f;
    vc->wav_id = MENUBGM_WAV_ID;
    vc->loop = 1;
    vc->started = ++g_voice_seq;
    voice_unlock();
    g_menubgm_sample = s;
    g_menubgm_loaded = 1;
    SDL_Log("menubgm: start %s (%d frames, %.2f s loop)", path, s.frames,
            s.frames / (double)SOUND_RATE);
    /* FUEKEY169: Miyoo版の OSS 出力タップ記録（診断用）は削除 */
    return 1;
}

void menubgm_stop(void)
{
    sound_menu_sched(0);
    if (!g_menubgm_loaded) return;
    voice_lock();
    for (int v = 0; v < VOICE_COUNT; v++) {
        Voice *vc = &g_voices[v];
        if (vc->active && !vc->is_beep && vc->wav_id == MENUBGM_WAV_ID)
            vc->active = 0;
    }
    voice_unlock();
    /* 描画側が当該ボイスを掴んでいる可能性に備え、少し待ってから解放 */
    SDL_Delay(60);
    /* FUEKEY169: Miyoo版の OSS 出力タップ保存は削除 */
    free(g_menubgm_sample.pcm);
    g_menubgm_sample.pcm = NULL;
    g_menubgm_sample.frames = 0;
    g_menubgm_loaded = 0;
    SDL_Log("menubgm: stop");
}

/* ------------------------------------------------------------------ */
/* ファイル単体の全量デコード（選曲プレビューの解析用。2026-12-07）  */
/* 指定ファイルを読み、SOUND_RATE ステレオ int16 インターリーブ列  */
/* へデコードして返す（呼び出し側が free する）。失敗で 0           */
/* ------------------------------------------------------------------ */
int sound_decode_file(const char *path, int16_t **out, int *out_frames)
{
    if (!path || !out || !out_frames) return 0;
    *out = NULL;
    *out_frames = 0;
    Sample s;
    memset(&s, 0, sizeof s);
    int reason = 0;
    if (!load_one_ex(path, &s, &reason, 1)) return 0;
    int16_t *buf = malloc(sizeof(int16_t) * (size_t)(s.frames > 0 ? s.frames : 1) * 2);
    if (!buf) { free(s.pcm); return 0; }
    int ok = 0;
    switch (s.format) {
    case SAMPLE_FMT_PCM16_MONO:
        for (int i = 0; i < s.frames; i++)
            buf[i * 2] = buf[i * 2 + 1] = s.pcm[i];
        ok = 1;
        break;
    case SAMPLE_FMT_PCM16_STEREO:
        memcpy(buf, s.pcm, sizeof(int16_t) * (size_t)s.frames * 2);
        ok = 1;
        break;
    case SAMPLE_FMT_ADPCM_STEREO:
        ok = sample_adpcm_decode_all(&s, buf);
        break;
    case SAMPLE_FMT_QOA_STEREO:
        ok = sample_qoa_decode_all(&s, buf);
        break;
    case SAMPLE_FMT_OGG_VORBIS:
        ok = sample_ogg_decode_all(&s, buf);
        break;
    default:
        break;
    }
    free(s.pcm);
    if (!ok) { free(buf); return 0; }
    *out = buf;
    *out_frames = s.frames;
    return 1;
}

int menubgm_playing(void)
{
    return g_menubgm_loaded;
}

void mixer_stop_all(void)
{
    void *detached[OGG_VOICE_HARD_MAX];
    voice_lock();
    /* OGG デコーダはサンプルの保持データへの参照を持つため、
     * ボイスを消すのと一緒に必ず外す（bank_free がサンプルを
     * 解放する前に mixer_stop_all を呼ぶ既存順序と合わせる）。
     * 閉鎖自体はロック外で行い、コールバックを止めない */
    int n = ogg_slots_detach_all(detached, OGG_VOICE_HARD_MAX);
    memset(g_voices, 0, sizeof(g_voices));
    voice_unlock();
    for (int i = 0; i < n; i++) ogg_dec_close(detached[i]);
}

int mixer_active_voices(void)
{
    int n = 0;
    voice_lock();
    for (int v = 0; v < VOICE_COUNT; v++) if (g_voices[v].active) n++;
    voice_unlock();
    return n;
}

int mixer_ogg_voices(void)
{
    int n = 0;
    voice_lock();
    for (int v = 0; v < VOICE_COUNT; v++)
        if (g_voices[v].active &&
            g_voices[v].format == SAMPLE_FMT_OGG_VORBIS)
            n++;
    voice_unlock();
    return n;
}

/* OGG ボイスの集計（検証用。§30） */
void mixer_ogg_stats(long *acquires, long *steals, long *drops)
{
    if (acquires) *acquires = g_ogg_acquires;
    if (steals) *steals = g_ogg_steals;
    if (drops) *drops = g_ogg_drops;
}

void mixer_ogg_stats_reset(void)
{
    g_ogg_acquires = 0;
    g_ogg_steals = 0;
    g_ogg_drops = 0;
    g_ogg_open_calls = 0;
    g_ogg_open_ms = 0.0;
    g_ogg_reuse_calls = 0;
    g_ogg_seek_ms = 0.0;
    g_ogg_evict_calls = 0;
}

/* OGG プールの集計（検証用）: 実際にデコーダを開いた回数と
 * 累計時間、seek 再利用できた回数と累計時間、LRU 追い出し回数 */
void mixer_ogg_pool_stats(long *opens, long *reuses, long *evicts,
                          double *open_ms, double *seek_ms)
{
    if (opens) *opens = g_ogg_open_calls;
    if (reuses) *reuses = g_ogg_reuse_calls;
    if (evicts) *evicts = g_ogg_evict_calls;
    if (open_ms) *open_ms = g_ogg_open_ms;
    if (seek_ms) *seek_ms = g_ogg_seek_ms;
}

/* OGG プールの製品状態（selftest 用）: 有効か（製品既定は有効、
 * FUEKEY_SND_OGG_POOL=0 で無効）とデコーダ保持上限（既定 8、
 * FUEKEY_SND_OGG_CACHE で変更可） */
int mixer_ogg_pool_enabled(void) { return ogg_pool_enabled(); }
int mixer_ogg_cache_limit(void) { return ogg_dec_cache_limit(); }

void mixer_stats_reset(void)
{
    memset(&g_stats, 0, sizeof(g_stats));
}

void mixer_stats_get(MixerStats *out)
{
    if (out) *out = g_stats;
}

int mixer_overlap_voices(void)
{
    int extra = 0;
    voice_lock();
    for (int v = 0; v < VOICE_COUNT; v++) {
        const Voice *a = &g_voices[v];
        if (!a->active || a->is_beep || a->wav_id < 0) continue;
        /* 自分より若い番号に同じ ID のボイスがあれば「余分」側として数える */
        for (int u = 0; u < v; u++) {
            const Voice *b = &g_voices[u];
            if (b->active && !b->is_beep && b->wav_id == a->wav_id) {
                extra++;
                break;
            }
        }
    }
    voice_unlock();
    return extra;
}

/* ------------------------------------------------------------------ */
/* デコード共通: 任意レート/チャンネルの float PCM を 44100/mono へ     */
/* ------------------------------------------------------------------ */

/* float サンプル（-1..1 想定）を int16 へ。NaN/Inf/巨大値を含む
 * 壊れた float WAV で lrint が未定義動作にならないよう先に丸める */
static int16_t snd_f2i16(double v)
{
    if (v != v) return 0;   /* NaN */
    if (!(v >= -1.0)) v = v < 0.0 ? -1.0 : 1.0;
    if (v > 32767.0 / 32768.0) v = 32767.0 / 32768.0;
    return (int16_t)lrint(v * 32768.0);
}

static int decode_resample(const float *in, int frames, int channels, int rate,
                           Sample *out, int keep_stereo)
{
    /* 壊れたヘッダ防御: レート・チャンネル・変換後フレーム数を
     * ここで一括検証する（呼び出し側の検証漏れでも溢れない） */
    int converted = 0;
    if (!in || !out || frames < 0 || channels < 1 || channels > 2 ||
        !snd_converted_frames(frames, rate, &converted))
        return 0;
    /* ステレオ保持（§29）: keep_stereo かつソースが 2ch のときは
     * ダウンミックスせず、チャンネルごとにリサンプルして
     * int16 インターリーブで格納する（形式2） */
    if (keep_stereo && channels == 2 && frames > 0) {
        const float *fbuf = in;
        int fframes = frames;
        float *opcm = NULL;
        if (rate != SOUND_RATE) {
            int oframes = converted;
            opcm = malloc(sizeof(float) *
                          (size_t)(oframes > 0 ? oframes : 1) * 2);
            if (!opcm) return 0;
            for (int i = 0; i < oframes; i++) {
                double src = (double)i * rate / SOUND_RATE;
                int idx = (int)src;
                double fr = src - idx;
                for (int ch = 0; ch < 2; ch++) {
                    double s = in[(size_t)(idx < frames ? idx : frames - 1)
                                  * 2 + ch];
                    if (idx + 1 < frames)
                        s += (in[(size_t)(idx + 1) * 2 + ch] - s) * fr;
                    opcm[(size_t)i * 2 + ch] = (float)s;
                }
            }
            fbuf = opcm;
            fframes = oframes;
        }
        int16_t *ibuf = malloc(sizeof(int16_t) *
                               (size_t)(fframes > 0 ? fframes : 1) * 2);
        if (!ibuf) { free(opcm); return 0; }
        for (size_t i = 0; i < (size_t)fframes * 2; i++)
            ibuf[i] = snd_f2i16(fbuf[i]);
        free(opcm);
        out->pcm = ibuf;
        out->frames = fframes;
        out->format = SAMPLE_FMT_PCM16_STEREO;
        return 1;
    }
    /* モノラル化 */
    float *mono = malloc(sizeof(float) * (size_t)(frames > 0 ? frames : 1));
    if (!mono) return 0;
    for (int i = 0; i < frames; i++) {
        double acc = 0.0;
        for (int ch = 0; ch < channels; ch++)
            acc += in[(size_t)i * channels + ch];
        mono[i] = (float)(acc / channels);
    }
    const float *fbuf = mono;
    int fframes = frames;
    float *opcm = NULL;
    if (rate != SOUND_RATE && frames != 0) {
        int oframes = converted;
        opcm = malloc(sizeof(float) * (size_t)(oframes > 0 ? oframes : 1));
        if (!opcm) { free(mono); return 0; }
        for (int i = 0; i < oframes; i++) {
            double src = (double)i * rate / SOUND_RATE;
            int idx = (int)src;
            double fr = src - idx;
            double s = mono[idx < frames ? idx : frames - 1];
            if (idx + 1 < frames) s += (mono[idx + 1] - s) * fr;
            opcm[i] = (float)s;
        }
        fbuf = opcm;
        fframes = oframes;
    }
    /* ラウンドAC: 格納形式を int16 にする（保持メモリ半分）。
     * 変換は丸め＋クランプ。float 値は 16bit 音源で ±1.0 未満に
     * 収まるよう /32768 規格化されているため、×32768 で元の
     * int16 に正確に戻る */
    int16_t *ibuf = malloc(sizeof(int16_t) *
                           (size_t)(fframes > 0 ? fframes : 1));
    if (!ibuf) { free(opcm); free(mono); return 0; }
    for (int i = 0; i < fframes; i++)
        ibuf[i] = snd_f2i16(fbuf[i]);
    free(opcm);
    free(mono);
    out->pcm = ibuf;
    out->frames = fframes;
    out->format = SAMPLE_FMT_PCM16_MONO;
    return 1;
}

/* ------------------------------------------------------------------ */
/* WAV ローダー（自前）                                                */
/* ------------------------------------------------------------------ */

static uint16_t rd16(const unsigned char *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* WAV 読み込み。失敗時は *reason に BANK_FAIL_* を入れる（診断用）。
 * 対応形式: PCM (tag 1) 8/16/24/32bit、IEEE float (tag 3) 32bit、
 * WAVE_FORMAT_EXTENSIBLE (tag 0xFFFE) の SubFormat が上記いずれかの
 * もの（最近の DAW の書き出しでよくある形。SubFormat GUID の先頭
 * 2 バイトが実形式タグ）。チャンネルは mono/stereo のみ */
static int load_wav_file(const char *path, Sample *out, int *reason,
                         int keep_stereo)
{
    int rsn = BANK_FAIL_FORMAT;
    FILE *fp = fopen(path, "rb");
    if (!fp) { if (reason) *reason = BANK_FAIL_OPEN; return 0; }
    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (fsize < 12) { fclose(fp); if (reason) *reason = rsn; return 0; }
    unsigned char *buf = malloc((size_t)fsize);
    if (!buf) { fclose(fp); if (reason) *reason = BANK_FAIL_DECODE; return 0; }
    if (fread(buf, 1, (size_t)fsize, fp) != (size_t)fsize) {
        fclose(fp); free(buf);
        if (reason) *reason = rsn;
        return 0;
    }
    fclose(fp);

    int ok = 0;
    if (memcmp(buf, "RIFF", 4) == 0 && memcmp(buf + 8, "WAVE", 4) == 0) {
        int format = 0, channels = 0, rate = 0, bits = 0, fmt_seen = 0;
        const unsigned char *data = NULL;
        uint32_t data_len = 0;
        size_t pos = 12;
        while (pos + 8 <= (size_t)fsize) {
            uint32_t csize = rd32(buf + pos + 4);
            if (pos + 8 + csize > (size_t)fsize) csize = (uint32_t)((size_t)fsize - pos - 8);
            if (memcmp(buf + pos, "fmt ", 4) == 0 && csize >= 16) {
                fmt_seen = 1;
                format = rd16(buf + pos + 8);
                channels = rd16(buf + pos + 10);
                rate = (int)rd32(buf + pos + 12);
                bits = rd16(buf + pos + 22);
                /* WAVE_FORMAT_EXTENSIBLE: fmt 本体の 24 バイト目から
                 * SubFormat GUID が始まり、その先頭 2 バイトが実形式 */
                if (format == 0xFFFE && csize >= 40) {
                    int sub = rd16(buf + pos + 8 + 24);
                    if (sub == 1 || sub == 3) format = sub;
                }
            } else if (memcmp(buf + pos, "data", 4) == 0) {
                data = buf + pos + 8;
                data_len = csize;
            }
            pos += 8 + csize + (csize & 1);
        }
        if (!data || !fmt_seen || data_len == 0) {
            rsn = BANK_FAIL_FORMAT;
        } else if ((format != 1 && format != 3) ||
                   channels < 1 || channels > 2 || !snd_rate_ok(rate) ||
                   (format == 1 && bits != 8 && bits != 16 &&
                    bits != 24 && bits != 32) ||
                   (format == 3 && bits != 32)) {
            rsn = BANK_FAIL_UNSUPPORTED;
        } else {
            int bytes_per_sample = bits / 8;
            int64_t frames64 = (int64_t)(data_len /
                (uint32_t)(bytes_per_sample * channels));
            /* 変換後上限を超えるものは確保前に弾く（rate が小さい
             * 細工 WAV で巨大確保・溢れを起こさない） */
            int frames = frames64 <= 0x7fffffffLL &&
                         snd_converted_frames(frames64, rate, NULL)
                       ? (int)frames64 : 0;
            float *pcm = (frames > 0)
                ? malloc(sizeof(float) * (size_t)frames * (size_t)channels)
                : NULL;
            if (pcm) {
                for (size_t i = 0; i < (size_t)frames * (size_t)channels;
                     i++) {
                    const unsigned char *s = data + (size_t)i * bytes_per_sample;
                    double v = 0.0;
                    if (format == 3) {          /* bits == 32 のみ到達 */
                        float f; memcpy(&f, s, 4); v = f;
                    } else if (bits == 8) {
                        v = ((int)s[0] - 128) / 128.0;
                    } else if (bits == 16) {
                        v = (int16_t)rd16(s) / 32768.0;
                    } else if (bits == 24) {
                        int32_t x = (int32_t)(s[0] | (s[1] << 8) | (s[2] << 16));
                        if (x & 0x800000) x -= 0x1000000;
                        v = x / 8388608.0;
                    } else {                    /* bits == 32 (PCM int) */
                        v = (int32_t)rd32(s) / 2147483648.0;
                    }
                    pcm[i] = (float)v;
                }
                ok = decode_resample(pcm, frames, channels, rate, out,
                                     keep_stereo);
                if (!ok) rsn = BANK_FAIL_DECODE;
                free(pcm);
            } else {
                rsn = (frames > 0) ? BANK_FAIL_DECODE : BANK_FAIL_FORMAT;
            }
        }
    }
    free(buf);
    if (reason) *reason = ok ? BANK_FAIL_NONE : rsn;
    return ok;
}

/* ------------------------------------------------------------------ */
/* OGG ローダー（stb_vorbis）                                          */
/* ------------------------------------------------------------------ */

static int load_ogg_file(const char *path, Sample *out, int *reason,
                         int keep_stereo)
{
#ifdef HAVE_STB_VORBIS
    FILE *probe = fopen(path, "rb");
    if (!probe) { if (reason) *reason = BANK_FAIL_OPEN; return 0; }
    fclose(probe);
    /* デコード前にヘッダを検証する: 細工された長さ/レートで
     * stb_vorbis 側に巨大確保をさせたり、変換で溢れさせたりしない */
    {
        stb_vorbis *v = stb_vorbis_open_filename(path, NULL, NULL);
        if (!v) { if (reason) *reason = BANK_FAIL_DECODE; return 0; }
        stb_vorbis_info info = stb_vorbis_get_info(v);
        unsigned int len = stb_vorbis_stream_length_in_samples(v);
        stb_vorbis_close(v);
        if (info.channels < 1 || info.channels > 2 ||
            !snd_rate_ok(info.sample_rate) || len == 0 ||
            len > 0x7fffffffu ||
            !snd_converted_frames((int64_t)len, info.sample_rate,
                                  NULL)) {
            if (reason) *reason = BANK_FAIL_DECODE;
            return 0;
        }
    }
    int channels = 0, rate = 0;
    short *pcm16 = NULL;
    int frames = stb_vorbis_decode_filename(path, &channels, &rate, &pcm16);
    if (frames <= 0 || !pcm16 || channels < 1 || channels > 2 ||
        !snd_rate_ok(rate) ||
        !snd_converted_frames(frames, rate, NULL)) {
        free(pcm16);
        if (reason) *reason = BANK_FAIL_DECODE;
        return 0;
    }
    float *pcm = malloc(sizeof(float) * (size_t)frames * (size_t)channels);
    if (!pcm) { free(pcm16); if (reason) *reason = BANK_FAIL_DECODE; return 0; }
    for (size_t i = 0; i < (size_t)frames * (size_t)channels; i++)
        pcm[i] = pcm16[i] / 32768.0f;
    free(pcm16);
    int ok = decode_resample(pcm, frames, channels, rate, out, keep_stereo);
    free(pcm);
    if (reason) *reason = ok ? BANK_FAIL_NONE : BANK_FAIL_DECODE;
    return ok;
#else
    (void)path; (void)out; (void)keep_stereo;
    if (reason) *reason = BANK_FAIL_UNSUPPORTED;
    return 0;
#endif
}

/* ------------------------------------------------------------------ */
static int has_ext(const char *name, const char *ext);

/* ------------------------------------------------------------------ */
/* ストリーミング専用の高速デコード                                    */
/*                                                                     */
/* 従来経路（load_one）は int16 → float → リサンプル float → int16   */
/* と往復するため、一過性メモリが最終サイズの約7倍に膨らむ。分割読み   */
/* 込みではデコードが再生と並行して走り、この一過性ピークがそのまま  */
/* ピーク RSS を押し上げる。とくに 48kHz 等の長尺ステム（ectoplasm   */
/* の 28〜50 秒 OGG）は従来経路に落ち、1件で約38MB の一過性となり    */
/* コールド初回プレイのピーク 61.5MB の主因だった（2026-11-29 実測）。 */
/* そこで OGG と 16bit PCM WAV はサンプルレートを問わず、int16 の    */
/* ままブロック単位でデコードし、線形補間リサンプル（decode_resample  */
/* と同じ補間）で最終形バッファへ直接書く高速経路を用意する。一過性   */
/* は出力バッファ＋ブロック分だけになる。対象外の形式は従来ローダー  */
/* へフォールバックする（従来経路のサンプル生成は一切変えない）。     */
/* ステレオの平均と補間は整数・int16 演算のため、float 経由とは       */
/* ±1 LSB 異なりうるが、分割読み込み対象の譜面に従来経路での再生     */
/* 実績は無い（上限超過でロード失敗していた）ため、回帰にはならない   */
/* ------------------------------------------------------------------ */

/* int16 ストリーミング変換器: ソースをブロック単位で受け、チャンネル
 * 変換（ステレオ保持 or モノラル平均）と SOUND_RATE への線形リサン
 * プルを行い、最終形の Sample バッファへ直接書き込む */
#define I16CV_BLOCK 8192

typedef struct {
    int out_ch;          /* 出力チャンネル数 (1 or 2) */
    double step;         /* src_rate / SOUND_RATE */
    double pos;          /* 次に出力するソース位置（絶対・小数） */
    long base;           /* 現在のブロックの先頭の絶対位置 */
    int16_t prev[2];     /* base-1 のフレーム（ブロック跨ぎ補間用） */
    int have_prev;
    int16_t *out;        /* 出力バッファ */
    long out_cap;        /* 出力容量（フレーム数） */
    long out_len;        /* 出力済みフレーム数 */
} I16Cv;

static int i16cv_init(I16Cv *c, int src_ch, int src_rate, int keep_stereo,
                      long total_src_frames)
{
    memset(c, 0, sizeof(*c));
    if (src_ch < 1 || src_ch > 2 || !snd_rate_ok(src_rate) ||
        total_src_frames <= 0)
        return 0;
    c->out_ch = (keep_stereo && src_ch == 2) ? 2 : 1;
    c->step = (double)src_rate / (double)SOUND_RATE;
    /* 変換後フレーム数の上限（ヘッダ申告の長さが巨大な細工
     * ファイルで確保量が暴走しないように） */
    int64_t oframes64 = (int64_t)((double)total_src_frames *
                                  (double)SOUND_RATE /
                                  (double)src_rate + 0.5);
    if (oframes64 > SND_MAX_FRAMES) return 0;
    long oframes = (long)oframes64;
    if (oframes < 1) oframes = 1;
    c->out = (int16_t *)malloc(sizeof(int16_t) * (size_t)oframes *
                               (size_t)c->out_ch);
    if (!c->out) return 0;
    c->out_cap = oframes;
    return 1;
}

/* 出力チャンネル数に揃えたソースフレーム列を供給する。
 * blk は nframes フレーム（絶対位置 base から）。flush=1 のときは
 * 残りの出力を末尾フレームでクランプしながら埋め切る */
static void i16cv_feed(I16Cv *c, const int16_t *blk, long nframes,
                       int flush)
{
    long avail_end = c->base + nframes;   /* このブロックで届く末尾 */
    while (c->out_len < c->out_cap) {
        /* flush 時、実際に届いたソース範囲（base）を超えた出力は
         * 作らない。途中切断された OGG ではヘッダ申告の総長まで
         * 末尾サンプルを敷き詰めることになり、定数値＝DCオフセット
         * の長い無音もどきが生成されてしまうため、実デコード分で
         * 打ち切る */
        if (flush && c->pos >= (double)c->base) break;
        double p = c->pos;
        long i0 = (long)p;
        double fr = p - (double)i0;
        if (!flush && i0 + 1 >= avail_end) break;  /* 次フレーム未着 */
        for (int ch = 0; ch < c->out_ch; ch++) {
            int16_t va, vb;
            if (i0 < c->base)
                va = c->have_prev ? c->prev[ch] : 0;
            else if (i0 >= avail_end)
                va = nframes > 0
                     ? blk[(size_t)(nframes - 1) * (size_t)c->out_ch + ch]
                     : (c->have_prev ? c->prev[ch] : 0);
            else
                va = blk[(size_t)(i0 - c->base) * (size_t)c->out_ch + ch];
            long ib = i0 + 1;
            if (ib < c->base)
                vb = c->have_prev ? c->prev[ch] : va;
            else if (ib >= avail_end)
                vb = nframes > 0
                     ? blk[(size_t)(nframes - 1) * (size_t)c->out_ch + ch]
                     : va;
            else
                vb = blk[(size_t)(ib - c->base) * (size_t)c->out_ch + ch];
            double s = (double)va + ((double)vb - (double)va) * fr;
            c->out[(size_t)c->out_len * (size_t)c->out_ch + ch] =
                (int16_t)lrint(s);
        }
        c->out_len++;
        c->pos += c->step;
    }
    if (nframes > 0) {
        for (int ch = 0; ch < c->out_ch; ch++)
            c->prev[ch] = blk[(size_t)(nframes - 1) *
                              (size_t)c->out_ch + ch];
        c->have_prev = 1;
        c->base += nframes;
    }
}

/* ソースブロック（src_ch インターリーブ）を出力チャンネル数へ変換
 * して変換器へ供給する。convbuf は I16CV_BLOCK フレーム分の作業領域 */
static void i16cv_push(I16Cv *c, const int16_t *src, long nframes,
                       int src_ch, int16_t *convbuf)
{
    if (c->out_ch == src_ch) {
        i16cv_feed(c, src, nframes, 0);
        return;
    }
    /* 2ch -> 1ch 平均（従来の高速経路と同じ整数平均・切り捨て） */
    for (long i = 0; i < nframes; i++) {
        int s = (int)src[(size_t)i * 2] + src[(size_t)i * 2 + 1];
        convbuf[i] = (int16_t)(s / 2);
    }
    i16cv_feed(c, convbuf, nframes, 0);
}

static int i16cv_finish(I16Cv *c, Sample *out)
{
    if (c->out_len <= 0) {
        free(c->out);
        return 0;
    }
    out->pcm = c->out;
    out->frames = (int)c->out_len;
    out->format = c->out_ch == 2 ? SAMPLE_FMT_PCM16_STEREO
                                 : SAMPLE_FMT_PCM16_MONO;
    return 1;
}

/* 戻り値: 1=成功, -1=高速経路の対象外（従来へフォールバック） */
static int load_ogg_fast(const char *path, Sample *out, int keep_stereo)
{
#ifdef HAVE_STB_VORBIS
    stb_vorbis *v = stb_vorbis_open_filename(path, NULL, NULL);
    if (!v) return -1;
    stb_vorbis_info info = stb_vorbis_get_info(v);
    if (info.channels < 1 || info.channels > 2 ||
        !snd_rate_ok(info.sample_rate)) {
        stb_vorbis_close(v);
        return -1;
    }
    unsigned total = stb_vorbis_stream_length_in_samples(v);
    if (total == 0) { stb_vorbis_close(v); return -1; }
    I16Cv cv;
    if (!i16cv_init(&cv, info.channels, info.sample_rate, keep_stereo,
                    (long)total)) {
        stb_vorbis_close(v);
        return -1;
    }
    int16_t *raw = (int16_t *)malloc(sizeof(int16_t) * I16CV_BLOCK * 2);
    int16_t *conv = (int16_t *)malloc(sizeof(int16_t) * I16CV_BLOCK);
    if (!raw || !conv) {
        free(raw); free(conv); free(cv.out);
        stb_vorbis_close(v);
        return -1;
    }
    int failed = 0;
    for (;;) {
        int n = stb_vorbis_get_samples_short_interleaved(
            v, info.channels, raw, I16CV_BLOCK * info.channels);
        if (n < 0) { failed = 1; break; }
        if (n == 0) break;
        i16cv_push(&cv, raw, n, info.channels, conv);
    }
    stb_vorbis_close(v);
    free(raw); free(conv);
    if (failed) { free(cv.out); return -1; }
    i16cv_feed(&cv, NULL, 0, 1);   /* 末尾を flush */
    if (!i16cv_finish(&cv, out)) return -1;
    return 1;
#else
    (void)path; (void)out; (void)keep_stereo;
    return -1;
#endif
}

/* 戻り値: 1=成功, -1=高速経路の対象外（従来へフォールバック） */
static int load_wav_fast(const char *path, Sample *out, int keep_stereo)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return -1;
    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    unsigned char hdr[12];
    if (fread(hdr, 1, 12, fp) != 12 ||
        memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0) {
        fclose(fp);
        return -1;
    }
    int format = 0, channels = 0, rate = 0, bits = 0, fmt_seen = 0;
    long data_off = -1;
    uint32_t data_len = 0;
    for (;;) {
        unsigned char chdr[8];
        if (fread(chdr, 1, 8, fp) != 8) break;
        uint32_t csize = rd32(chdr + 4);
        long body = ftell(fp);
        if (memcmp(chdr, "fmt ", 4) == 0 && csize >= 16) {
            unsigned char fmtb[40];
            uint32_t want = csize < 40 ? csize : 40;
            if (fread(fmtb, 1, want, fp) != want) break;
            fmt_seen = 1;
            format = rd16(fmtb);
            channels = rd16(fmtb + 2);
            rate = (int)rd32(fmtb + 4);
            bits = rd16(fmtb + 14);
            if (format == 0xFFFE && csize >= 40) {
                int sub = rd16(fmtb + 24);
                if (sub == 1 || sub == 3) format = sub;
            }
            if (fseek(fp, body + (long)csize, SEEK_SET) != 0) break;
        } else if (memcmp(chdr, "data", 4) == 0) {
            data_off = body;
            data_len = csize;
            /* data チャンクの申告長が実ファイルを超えていたら
             * 実サイズへ丸める（途中切断 WAV を高速経路で読める
             * ようにし、申告長基準の巨大確保も防ぐ） */
            if (fsize > body && (int64_t)data_len > (int64_t)(fsize - body))
                data_len = (uint32_t)(fsize - body);
            else if (fsize <= body)
                data_len = 0;
            break;
        } else {
            if (fseek(fp, (long)csize + (long)(csize & 1), SEEK_CUR) != 0)
                break;
        }
    }
    if (!fmt_seen || data_off < 0 || format != 1 || bits != 16 ||
        channels < 1 || channels > 2 || !snd_rate_ok(rate)) {
        fclose(fp);
        return -1;
    }
    long frames = (long)(data_len / (uint32_t)(2 * channels));
    if (frames <= 0) { fclose(fp); return -1; }
    I16Cv cv;
    if (!i16cv_init(&cv, channels, rate, keep_stereo, frames)) {
        fclose(fp);
        return -1;
    }
    int16_t *raw = (int16_t *)malloc(sizeof(int16_t) * I16CV_BLOCK * 2);
    int16_t *conv = (int16_t *)malloc(sizeof(int16_t) * I16CV_BLOCK);
    if (!raw || !conv) {
        free(raw); free(conv); free(cv.out);
        fclose(fp);
        return -1;
    }
    int failed = 0;
    if (fseek(fp, data_off, SEEK_SET) != 0) failed = 1;
    long remain = frames;
    while (!failed && remain > 0) {
        long want = remain > I16CV_BLOCK ? I16CV_BLOCK : remain;
        if (fread(raw, (size_t)(2 * channels), (size_t)want, fp) !=
                (size_t)want) {
            failed = 1;
            break;
        }
        i16cv_push(&cv, raw, want, channels, conv);
        remain -= want;
    }
    fclose(fp);
    free(raw); free(conv);
    if (failed) { free(cv.out); return -1; }
    i16cv_feed(&cv, NULL, 0, 1);   /* 末尾を flush */
    if (!i16cv_finish(&cv, out)) return -1;
    return 1;
}

/* ------------------------------------------------------------------ */
/* QOA ディスクキャッシュ（§42）                                       */
/*                                                                     */
/* 分割読み込みで QOA 化した結果を qoacache/ に保存し、次回からは     */
/* デコード＋エンコードを丸ごと省く（動画の変換キャッシュと同じ発想）。*/
/* スライス型譜面（ectoplasm 等）はデコード＋エンコードの CPU 需要が  */
/* 実機の供給を超え、初回は miss が出ても、2回目以降は読み込みだけに  */
/* なる。キーは実ファイルのパスの FNV-1a ハッシュで、ヘッダに元の     */
/* サイズと mtime を持たせて検証する。FUEKEY_SND_QOACACHE=0 で無効。  */
/* ------------------------------------------------------------------ */

#define QOACACHE_MAGIC   0x414F5146u   /* "FQOA" */
#define QOACACHE_VERSION 1u

typedef struct {
    uint32_t magic;
    uint32_t version;
    int64_t  src_size;
    int64_t  src_mtime;
    uint32_t frames;
    uint32_t data_bytes;
} QoaCacheHdr;

static int snd_qoacache_enabled(void)
{
    const char *e = FUEKEY_DEV_GETENV("FUEKEY_SND_QOACACHE");
    return !(e && e[0] == '0');
}

/* キャッシュ基底パスとディレクトリ作成は、メイン側の同期読みと
 * ワーカーの並行読み/書きの両方から呼ばれる。従来は完了前に
 * フラグを立てていたため、競合した側が未初期化（空）のパスを
 * 使う恐れがあった。pthread_once で初期化完了まで待たせる */
static char qc_base[1200];
static void snd_qoacache_base_init(void)
{
    char *base = SDL_GetBasePath();
    if (base) {
        snprintf(qc_base, sizeof(qc_base), "%sqoacache", base);
        SDL_free(base);
    } else {
        snprintf(qc_base, sizeof(qc_base), "qoacache");
    }
}

static const char *snd_qoacache_base(void)
{
    const char *env = FUEKEY_DEV_GETENV("FUEKEY_QOACACHE_DIR");
    if (env && env[0]) return env;
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, snd_qoacache_base_init);
    return qc_base;
}

static void snd_qoacache_ensure_dir_init(void)
{
    mkdir(snd_qoacache_base(), 0777);
}

static void snd_qoacache_ensure_dir(void)
{
    /* env 指定時は基底が変わり得るため once にせず毎回 mkdir する
     * （既存ディレクトリへの mkdir は EEXIST で無害） */
    const char *env = FUEKEY_DEV_GETENV("FUEKEY_QOACACHE_DIR");
    if (env && env[0]) {
        mkdir(env, 0777);
        return;
    }
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, snd_qoacache_ensure_dir_init);
}

/* 定義パスから実ファイルのパスを引く（CI 解決＋拡張子差し替え。
 * load_one_stream の試行順のうち存在確認できる範囲）。実ファイルが
 * 特定できなければ 0（キャッシュ対象外として扱う） */
static int snd_resolve_actual(const char *fullpath, char *out,
                              size_t out_size)
{
    char resolved[1200];
    const char *named = fullpath;
    if (path_resolve_ci(fullpath, resolved, sizeof(resolved)) == 2)
        named = resolved;
    struct stat st;
    if (stat(named, &st) == 0 && S_ISREG(st.st_mode)) {
        snprintf(out, out_size, "%s", named);
        return 1;
    }
    /* .wav 定義で実体が .ogg（およびその逆）を試す */
    char alt[1200];
    size_t n = strlen(named);
    if (n + 5 < sizeof(alt)) {
        strcpy(alt, named);
        char *dot = strrchr(alt, '.');
        if (dot) {
            if (strcasecmp(dot, ".wav") == 0) strcpy(dot, ".ogg");
            else if (strcasecmp(dot, ".ogg") == 0) strcpy(dot, ".wav");
            else dot = NULL;
        }
        if (dot && stat(alt, &st) == 0 && S_ISREG(st.st_mode)) {
            snprintf(out, out_size, "%s", alt);
            return 1;
        }
    }
    return 0;
}

static void snd_qoacache_path(const char *actual, char *out,
                              size_t out_size)
{
    /* §43: キーは正規化したパスで作る。選曲画面経由のパスは
     * 起動オプション --dir の表記を引き継ぎ「./songs/...」に
     * なり、検証モード等の「songs/...」と文字列が食い違う。
     * そのままだと同一ファイルでもキーが分かれ、手プレイで
     * キャッシュが全滅してデコードし直しになる（2026-11-29 の
     * ectoplasm 手プレイ OOM の主因）。先頭の「./」の繰り返しと
     * 連続する '/' を畳んでからハッシュする */
    char norm[1200];
    size_t w = 0;
    const unsigned char *p = (const unsigned char *)actual;
    while (p[0] == '.' && p[1] == '/') p += 2;
    int prev_slash = 0;
    for (; *p && w + 1 < sizeof(norm); p++) {
        if (*p == '/') {
            if (prev_slash) continue;
            prev_slash = 1;
        } else {
            prev_slash = 0;
        }
        norm[w++] = (char)*p;
    }
    norm[w] = '\0';
    uint64_t h = 1469598103934665603ULL;
    for (const unsigned char *q = (const unsigned char *)norm; *q; q++) {
        h ^= (uint64_t)*q;
        h *= 1099511628211ULL;
    }
    snprintf(out, out_size, "%s/%016llx.fqoa", snd_qoacache_base(),
             (unsigned long long)h);
}

/* QOA データ列の構造検証: ファイルヘッダ（magic＋総サンプル数）と
 * 各フレームヘッダ（チャンネル数・レート・フレーム長・フレーム
 * バイト数）が、申告 frames から決まる配置と一致するかを見る。
 * ボイス側デコーダは固定オフセットで読むため、ここを通れば
 * 読み出しは必ずバッファ内に収まる */
static int snd_qoa_data_valid(const uint8_t *buf, uint32_t frames)
{
    if (qoa_rd64(buf) != (((uint64_t)QOA_MAGIC << 32) | frames))
        return 0;
    uint32_t remain = frames;
    const uint8_t *fp = buf + 8;
    while (remain > 0) {
        uint32_t flen = remain > QOA_FRAME_LEN ? QOA_FRAME_LEN : remain;
        uint32_t slices = (flen + QOA_SLICE_LEN - 1) / QOA_SLICE_LEN;
        uint32_t fbytes = 8 + 2 * 16 + slices * 2 * 8;
        uint64_t want = ((uint64_t)2 << 56)
                      | ((uint64_t)SOUND_RATE << 32)
                      | ((uint64_t)flen << 16)
                      | (uint64_t)fbytes;
        if (qoa_rd64(fp) != want) return 0;
        fp += fbytes;
        remain -= flen;
    }
    return 1;
}

/* キャッシュがあれば Sample（形式4）として読み込む。検証に失敗
 * したら 0（通常デコードへ）。actual は snd_resolve_actual 済み */
static int snd_qoacache_read(const char *actual, Sample *out)
{
    struct stat st;
    if (stat(actual, &st) != 0) return 0;
    char cpath[1200];
    snd_qoacache_path(actual, cpath, sizeof(cpath));
    FILE *fp = fopen(cpath, "rb");
    if (!fp) return 0;
    QoaCacheHdr hdr;
    int ok = 0;
    /* frames/data_bytes は改変され得る外部入力: 上限と、QOA の
     * 構造から決まる正確なバイト数との一致を検証する。frames が
     * 実データより大きいと、再生時にバッファ外を読む */
    int64_t expect_bytes = 0;
    if (fread(&hdr, sizeof(hdr), 1, fp) == 1 &&
        hdr.magic == QOACACHE_MAGIC &&
        hdr.version == QOACACHE_VERSION &&
        hdr.src_size == (int64_t)st.st_size &&
        hdr.src_mtime == (int64_t)st.st_mtime &&
        hdr.frames > 0 && hdr.frames <= (uint32_t)SND_MAX_FRAMES &&
        hdr.data_bytes > 0 &&
        (expect_bytes = 8
            + (int64_t)((hdr.frames + QOA_FRAME_LEN - 1) / QOA_FRAME_LEN)
                  * (8 + 2 * 16)
            + (int64_t)((hdr.frames + QOA_SLICE_LEN - 1) / QOA_SLICE_LEN)
                  * 2 * 8,
         (int64_t)hdr.data_bytes == expect_bytes)) {
        fseek(fp, 0, SEEK_END);
        long fsz = ftell(fp);
        if (fsz == (long)(sizeof(hdr) + (size_t)hdr.data_bytes)) {
            fseek(fp, (long)sizeof(hdr), SEEK_SET);
            int16_t *buf = (int16_t *)malloc(hdr.data_bytes);
            if (buf && fread(buf, 1, hdr.data_bytes, fp) ==
                           (size_t)hdr.data_bytes &&
                snd_qoa_data_valid((const uint8_t *)buf, hdr.frames)) {
                memset(out, 0, sizeof(*out));
                out->pcm = buf;
                out->frames = (int)hdr.frames;
                out->format = SAMPLE_FMT_QOA_STEREO;
                out->data_bytes = hdr.data_bytes;
                out->src_rate = SOUND_RATE;
                out->src_channels = 2;
                ok = 1;
            } else {
                free(buf);
            }
        }
    }
    fclose(fp);
    return ok;
}

/* QOA 化済みサンプルをキャッシュへ書く（ベストエフォート。書き込み
 * は一時名＋ rename で行い、読み手が壊れたファイルを見ないように
 * する）。actual は snd_resolve_actual 済み */
static void snd_qoacache_write(const char *actual, const Sample *s)
{
    if (!s || s->format != SAMPLE_FMT_QOA_STEREO || !s->pcm ||
        s->data_bytes == 0)
        return;
    struct stat st;
    if (stat(actual, &st) != 0) return;
    snd_qoacache_ensure_dir();
    char cpath[1200], tpath[1232];
    snd_qoacache_path(actual, cpath, sizeof(cpath));
    snprintf(tpath, sizeof(tpath), "%s.t%lx", cpath,
             (unsigned long)(uintptr_t)pthread_self());
    FILE *fp = fopen(tpath, "wb");
    if (!fp) return;
    QoaCacheHdr hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = QOACACHE_MAGIC;
    hdr.version = QOACACHE_VERSION;
    hdr.src_size = (int64_t)st.st_size;
    hdr.src_mtime = (int64_t)st.st_mtime;
    hdr.frames = (uint32_t)s->frames;
    hdr.data_bytes = (uint32_t)s->data_bytes;
    int ok = fwrite(&hdr, sizeof(hdr), 1, fp) == 1 &&
             fwrite(s->pcm, 1, s->data_bytes, fp) == s->data_bytes;
    fclose(fp);
    if (ok) rename(tpath, cpath);
    else remove(tpath);
}

/* load_one のストリーミング版: 高速経路を先に試し、対象外なら
 * 従来ローダーに委ねる。試行順と失敗理由の規則は load_one と同じ。
 * §38: こちらもステレオ保持（keep_stereo=1）で読む */
static int load_one_stream(const char *fullpath, Sample *out, int *reason)
{
    char resolved[1200];
    const char *named = fullpath;
    if (path_resolve_ci(fullpath, resolved, sizeof(resolved)) == 2)
        named = resolved;

    int r_named = BANK_FAIL_NONE, r_alt = BANK_FAIL_NONE;
    if (has_ext(named, ".ogg")) {
        if (load_ogg_fast(named, out, 1) == 1) return 1;
        if (load_ogg_file(named, out, &r_named, 1)) return 1;
        if (load_wav_fast(named, out, 1) == 1) return 1;
        if (load_wav_file(named, out, &r_alt, 1)) return 1;
        if (reason) *reason = r_named;
        return 0;
    }
    if (load_wav_fast(named, out, 1) == 1) return 1;
    if (load_wav_file(named, out, &r_named, 1)) return 1;
    char alt[1200];
    size_t n = strlen(named);
    if (n + 5 < sizeof(alt)) {
        strcpy(alt, named);
        char *dot = strrchr(alt, '.');
        if (dot) strcpy(dot, ".ogg");
        else strcat(alt, ".ogg");
        if (load_ogg_fast(alt, out, 1) == 1) return 1;
        if (load_ogg_file(alt, out, &r_alt, 1)) return 1;
    }
    if (reason) *reason = r_named;
    return 0;
}

/* バンク読み込み                                                      */
/* ------------------------------------------------------------------ */

static int has_ext(const char *name, const char *ext)
{
    size_t n = strlen(name), e = strlen(ext);
    if (n < e) return 0;
    const char *tail = name + n - e;
    for (size_t i = 0; i < e; i++)
        if (tolower((unsigned char)tail[i]) != tolower((unsigned char)ext[i])) return 0;
    return 1;
}

/* 1ファイル読み込み。拡張子が合わなければ差し替えて再試行する。
 * 失敗時の *reason は「定義された名前のファイル」に対する試行の
 * 理由を返す（差し替え側の失敗理由で上書きしない。診断ログで
 * ユーザーが見るのは定義名に対する結果のため）。
 * keep_stereo=1 のとき、ステレオソースはステレオのまま読み込む
 * （§29: 当初はメニュー BGM 用。§38: キー音バンクも 1 に変更。
 * モノラルソースはどちらでも形式0 のまま） */
static int load_one_ex(const char *fullpath, Sample *out, int *reason,
                       int keep_stereo)
{
    /* ラウンドAP: 定義名と実ファイル名の大文字小文字違いを吸収する
     * （完全一致があれば従来どおりで、何も変わらない） */
    char resolved[1200];
    const char *named = fullpath;
    if (path_resolve_ci(fullpath, resolved, sizeof(resolved)) == 2)
        named = resolved;

    int r_named = BANK_FAIL_NONE, r_alt = BANK_FAIL_NONE;
    if (has_ext(named, ".ogg")) {
        if (load_ogg_file(named, out, &r_named, keep_stereo)) return 1;
        if (load_wav_file(named, out, &r_alt, keep_stereo)) return 1;
        if (reason) *reason = r_named;
        return 0;
    }
    if (load_wav_file(named, out, &r_named, keep_stereo)) return 1;
    /* .wav 定義で実体が .ogg（2000年代 BMS でよくある）の救済 */
    char alt[1200];
    size_t n = strlen(named);
    if (n + 5 < sizeof(alt)) {
        strcpy(alt, named);
        char *dot = strrchr(alt, '.');
        if (dot) strcpy(dot, ".ogg");
        else strcat(alt, ".ogg");
        if (load_ogg_file(alt, out, &r_alt, keep_stereo)) return 1;
    }
    if (reason) *reason = r_named;
    return 0;
}

static int load_one(const char *fullpath, Sample *out, int *reason)
{
    /* §38: キー音もステレオ保持（モノラルソースは形式0 のまま） */
    return load_one_ex(fullpath, out, reason, 1);
}

/* OGG ファイルを圧縮データのまま保持する（§29: 形式3）。
 * ファイル全体を読み、stb_vorbis で開けることだけ確認して
 * （デコードは再生時にボイス側で行う）Sample に格納する */
static int load_ogg_retain(const char *path, Sample *out, int *reason)
{
#ifdef HAVE_STB_VORBIS
    FILE *fp = fopen(path, "rb");
    if (!fp) { if (reason) *reason = BANK_FAIL_OPEN; return 0; }
    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (fsize <= 0 || fsize > 0x7fffffffL) {
        fclose(fp);
        if (reason) *reason = BANK_FAIL_DECODE;
        return 0;
    }
    unsigned char *buf = (unsigned char *)malloc((size_t)fsize);
    if (!buf) {
        fclose(fp);
        if (reason) *reason = BANK_FAIL_DECODE;
        return 0;
    }
    if (fread(buf, 1, (size_t)fsize, fp) != (size_t)fsize) {
        fclose(fp);
        free(buf);
        if (reason) *reason = BANK_FAIL_DECODE;
        return 0;
    }
    fclose(fp);
    int err = 0;
    stb_vorbis *v = stb_vorbis_open_memory(buf, (int)fsize, &err, NULL);
    if (!v) {
        free(buf);
        if (reason) *reason = BANK_FAIL_DECODE;
        return 0;
    }
    stb_vorbis_info info = stb_vorbis_get_info(v);
    unsigned int len = stb_vorbis_stream_length_in_samples(v);
    stb_vorbis_close(v);
    int converted = 0;
    if (!snd_rate_ok(info.sample_rate) || len == 0 ||
        len > 0x7fffffffu ||
        info.channels < 1 || info.channels > 2 ||
        !snd_converted_frames((int64_t)len, info.sample_rate,
                              &converted) || converted <= 0) {
        free(buf);
        if (reason) *reason = BANK_FAIL_DECODE;
        return 0;
    }
    memset(out, 0, sizeof(*out));
    out->pcm = (int16_t *)buf;
    out->frames = converted;
    out->format = SAMPLE_FMT_OGG_VORBIS;
    out->data_bytes = (size_t)fsize;
    out->src_rate = info.sample_rate;
    out->src_channels = (uint8_t)info.channels;
    if (reason) *reason = BANK_FAIL_NONE;
    return 1;
#else
    (void)path; (void)out;
    if (reason) *reason = BANK_FAIL_UNSUPPORTED;
    return 0;
#endif
}

/* BGM-only サンプルの読み込み（§29）。ソースの決定順は load_one と
 * 同一だが、勝ったソースが OGG ならデコードせず圧縮保持（形式3）、
 * WAV ならステレオ PCM（形式2。モノラルなら形式0）にする。
 * ロード時エンコードはしない（§29 の設計判断） */
static int load_bgm_sample(const char *fullpath, Sample *out, int *reason)
{
    char resolved[1200];
    const char *named = fullpath;
    if (path_resolve_ci(fullpath, resolved, sizeof(resolved)) == 2)
        named = resolved;

    int r_named = BANK_FAIL_NONE, r_alt = BANK_FAIL_NONE;
    if (has_ext(named, ".ogg")) {
        if (load_ogg_retain(named, out, &r_named)) return 1;
        if (load_wav_file(named, out, &r_alt, 1)) return 1;
        if (reason) *reason = r_named;
        return 0;
    }
    if (load_wav_file(named, out, &r_named, 1)) return 1;
    char alt[1200];
    size_t n = strlen(named);
    if (n + 5 < sizeof(alt)) {
        strcpy(alt, named);
        char *dot = strrchr(alt, '.');
        if (dot) strcpy(dot, ".ogg");
        else strcat(alt, ".ogg");
        if (load_ogg_retain(alt, out, &r_alt)) return 1;
    }
    if (reason) *reason = r_named;
    return 0;
}

static const char *bank_fail_str(int reason)
{
    switch (reason) {
    case BANK_FAIL_OPEN:        return "file not found / cannot open";
    case BANK_FAIL_FORMAT:      return "not a valid RIFF/WAVE file";
    case BANK_FAIL_UNSUPPORTED: return "unsupported format (tag/channels/bits)";
    case BANK_FAIL_DECODE:      return "decode failed";
    default:                    return "unknown error";
    }
}

/* #WAV の ID を定義表記2文字にする（譜面の解釈モードに従う。
 * ラウンドBE: base62 譜面では 0-9A-Za-z の62進表記に戻す） */
static void wav_id_str(int id, int base62, char out[3])
{
    static const char digits36[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    static const char digits62[] =
        "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    if (base62) {
        out[0] = digits62[(id / 62) % 62];
        out[1] = digits62[id % 62];
    } else {
        out[0] = digits36[(id / 36) % 36];
        out[1] = digits36[id % 36];
    }
    out[2] = '\0';
}

/* 定義 ID の素材フルパス（定義名のバックスラッシュは / に直す。
 * bank_load の従来ループと同じ規則）。
 * 譜面フォルダで見つからない素材は、親フォルダフォールバック
 * （path_resolve_parent: sabun 形式の差分譜面対応）で親・祖父
 * フォルダから探す。見つからなければ従来どおり譜面フォルダの
 * パスを返し、失敗は呼び出し側が従来どおり処理する */
static void snd_full_path(const BmsChart *chart, int id,
                          char *out, size_t out_size)
{
    snprintf(out, out_size, "%s/%s", chart->dir, chart->wav_name[id]);
    for (char *q = out; *q; q++) if (*q == '\\') *q = '/';
    char resolved[1200];
    if (path_resolve_ci(out, resolved, sizeof(resolved)) == 0) {
        char parent[1200];
        if (path_resolve_parent(out, chart->dir, parent, sizeof(parent)))
            snprintf(out, out_size, "%s", parent);
    }
}

/* ------------------------------------------------------------------ */
/* プローブ（分割読み込みの振り分け用）                                */
/*                                                                     */
/* デコードせずに「デコード後の PCM バイト数」を見積もる。判定は      */
/* ローダー（load_wav_file / load_ogg_file）と一致させる: WAV は      */
/* ヘッダ走査で fmt/data を読み、OGG は stb_vorbis の情報取得だけを   */
/* 行う。見積りは decode_resample の換算（frames × 44100 / rate、     */
/* 整数演算）と一致する。プローブで失敗する定義は、従来経路でも       */
/* 同じ理由で失敗する（理由コードもローダーと揃える）                 */
/* ------------------------------------------------------------------ */

static int probe_wav_file(const char *path, size_t *out_bytes, int *reason,
                          int *out_channels)
{
    int rsn = BANK_FAIL_FORMAT;
    FILE *fp = fopen(path, "rb");
    if (!fp) { if (reason) *reason = BANK_FAIL_OPEN; return 0; }
    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    unsigned char hdr[12];
    if (fsize < 12 || fread(hdr, 1, 12, fp) != 12 ||
        memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0) {
        fclose(fp);
        if (reason) *reason = rsn;
        return 0;
    }
    int format = 0, channels = 0, rate = 0, bits = 0, fmt_seen = 0;
    uint32_t data_len = 0;
    int data_seen = 0;
    long pos = 12;
    while (pos + 8 <= fsize) {
        unsigned char chdr[8];
        fseek(fp, pos, SEEK_SET);
        if (fread(chdr, 1, 8, fp) != 8) break;
        uint32_t csize = rd32(chdr + 4);
        if (pos + 8 + (long)csize > fsize)
            csize = (uint32_t)(fsize - pos - 8);
        if (memcmp(chdr, "fmt ", 4) == 0 && csize >= 16) {
            unsigned char fbuf[40];
            size_t want = csize < sizeof(fbuf) ? csize : sizeof(fbuf);
            if (fread(fbuf, 1, want, fp) == want) {
                fmt_seen = 1;
                format = rd16(fbuf);
                channels = rd16(fbuf + 2);
                rate = (int)rd32(fbuf + 4);
                bits = rd16(fbuf + 14);
                if (format == 0xFFFE && csize >= 40 && want >= 40) {
                    int sub = rd16(fbuf + 24);
                    if (sub == 1 || sub == 3) format = sub;
                }
            }
        } else if (memcmp(chdr, "data", 4) == 0) {
            data_seen = 1;
            data_len = csize;
        }
        if (fmt_seen && data_seen) break;
        pos += 8 + (long)csize + (csize & 1);
    }
    fclose(fp);
    if (!fmt_seen || !data_seen || data_len == 0) {
        rsn = BANK_FAIL_FORMAT;
    } else if ((format != 1 && format != 3) ||
               channels < 1 || channels > 2 || !snd_rate_ok(rate) ||
               (format == 1 && bits != 8 && bits != 16 &&
                bits != 24 && bits != 32) ||
               (format == 3 && bits != 32)) {
        rsn = BANK_FAIL_UNSUPPORTED;
    } else {
        int bytes_per_sample = bits / 8;
        int64_t frames = (int64_t)(data_len /
                           (uint32_t)(bytes_per_sample * channels));
        int oframes = 0;
        if (frames <= 0 ||
            !snd_converted_frames(frames, rate, &oframes)) {
            rsn = BANK_FAIL_FORMAT;
        } else {
            *out_bytes = (size_t)oframes * sizeof(int16_t);
            if (out_channels) *out_channels = channels;
            if (reason) *reason = BANK_FAIL_NONE;
            return 1;
        }
    }
    if (reason) *reason = rsn;
    return 0;
}

static int probe_ogg_file(const char *path, size_t *out_bytes, int *reason,
                          int *out_channels, size_t *out_file_bytes)
{
#ifdef HAVE_STB_VORBIS
    FILE *probe = fopen(path, "rb");
    if (!probe) { if (reason) *reason = BANK_FAIL_OPEN; return 0; }
    fseek(probe, 0, SEEK_END);
    long fsize = ftell(probe);
    fclose(probe);
    int err = 0;
    stb_vorbis *v = stb_vorbis_open_filename(path, &err, NULL);
    if (!v) { if (reason) *reason = BANK_FAIL_DECODE; return 0; }
    stb_vorbis_info info = stb_vorbis_get_info(v);
    unsigned int len = stb_vorbis_stream_length_in_samples(v);
    stb_vorbis_close(v);
    int oframes = 0;
    if (!snd_rate_ok(info.sample_rate) || len == 0 ||
        len > 0x7fffffffu ||
        info.channels < 1 || info.channels > 2 ||
        !snd_converted_frames((int64_t)len, info.sample_rate,
                              &oframes)) {
        if (reason) *reason = BANK_FAIL_DECODE;
        return 0;
    }
    *out_bytes = (size_t)oframes * sizeof(int16_t);
    if (out_channels) *out_channels = info.channels;
    if (out_file_bytes) *out_file_bytes = fsize > 0 ? (size_t)fsize : 0;
    if (reason) *reason = BANK_FAIL_NONE;
    return 1;
#else
    (void)path; (void)out_bytes; (void)out_channels; (void)out_file_bytes;
    if (reason) *reason = BANK_FAIL_UNSUPPORTED;
    return 0;
#endif
}

/* プローブの詳細結果（§29: 全量ロード時の格納モデル見積りに使う）。
 * bytes_mono は従来の見積り（デコード後モノラル PCM バイト数）で、
 * streaming 側の常駐推定はこれを使う。is_ogg / channels /
 * file_bytes は BGM-only の新モデル見積り（OGG=圧縮ファイルサイズ、
 * WAV ステレオ=モノラル見積りの2倍）用 */
typedef struct {
    size_t bytes_mono;
    int    channels;
    int    is_ogg;
    size_t file_bytes;
} ProbeInfo;

/* load_one と同じ試行順でプローブする（CI 解決→定義名→拡張子
 * 差し替え）。失敗理由の返し方も load_one に合わせる */
static int probe_one_ex(const char *fullpath, ProbeInfo *info, int *reason)
{
    char resolved[1200];
    const char *named = fullpath;
    if (path_resolve_ci(fullpath, resolved, sizeof(resolved)) == 2)
        named = resolved;

    int r_named = BANK_FAIL_NONE, r_alt = BANK_FAIL_NONE;
    size_t bytes = 0;
    int channels = 0;
    size_t fbytes = 0;
    if (has_ext(named, ".ogg")) {
        if (probe_ogg_file(named, &bytes, &r_named, &channels, &fbytes)) {
            info->bytes_mono = bytes;
            info->channels = channels;
            info->is_ogg = 1;
            info->file_bytes = fbytes;
            return 1;
        }
        if (probe_wav_file(named, &bytes, &r_alt, &channels)) {
            info->bytes_mono = bytes;
            info->channels = channels;
            info->is_ogg = 0;
            info->file_bytes = 0;
            return 1;
        }
        if (reason) *reason = r_named;
        return 0;
    }
    if (probe_wav_file(named, &bytes, &r_named, &channels)) {
        info->bytes_mono = bytes;
        info->channels = channels;
        info->is_ogg = 0;
        info->file_bytes = 0;
        return 1;
    }
    char alt[1200];
    size_t n = strlen(named);
    if (n + 5 < sizeof(alt)) {
        strcpy(alt, named);
        char *dot = strrchr(alt, '.');
        if (dot) strcpy(dot, ".ogg");
        else strcat(alt, ".ogg");
        if (probe_ogg_file(alt, &bytes, &r_alt, &channels, &fbytes)) {
            info->bytes_mono = bytes;
            info->channels = channels;
            info->is_ogg = 1;
            info->file_bytes = fbytes;
            return 1;
        }
    }
    if (reason) *reason = r_named;
    return 0;
}

/* 全量ロード時の格納モデルでの見積り（§29）: BGM-only の OGG は
 * 圧縮ファイルサイズ、それ以外のステレオはステレオ PCM 分
 * （モノラル見積りの2倍）。キー音も §38 でステレオ保持になった
 * ため、BGM-only でなくてもステレオ換算が要る（従来はキー音を
 * モノラル量で見積もっており、全量ロード判定が過小だった。
 * QOA 化後の実格納はこれ以下だが、変換前の PCM 量と BANK_LIMIT
 * 判定はステレオ量で効く） */
static size_t probe_full_model_bytes(const ProbeInfo *info, int bgm_only)
{
    if (bgm_only && info->is_ogg) return info->file_bytes;
    if (info->channels == 2) return info->bytes_mono * 2;
    return info->bytes_mono;
}

/* streaming 側の常駐見積り（§38）: ロード後の実格納量の期待値。
 * キー音は QOA 化されるため QOA フレーム量で数える（フレーム
 * 単位なのでモノラル/ステレオ同量。サイズガードで PCM 保持に
 * なる極小サンプルはこれ以下に収まる）。QOA 無効時と BGM-only
 * （PCM のまま保持）は、ソースのチャンネル数分の PCM 量 */
static size_t probe_stream_est_bytes(const ProbeInfo *info, int bgm_only)
{
    if (!bgm_only && snd_qoa_product_enabled()) {
        size_t frames = info->bytes_mono / 2;
        size_t nfr = (frames + QOA_FRAME_LEN - 1) / QOA_FRAME_LEN;
        return nfr * (size_t)QOA_FRAME_BYTES_STEREO + 8;
    }
    if (info->channels == 2) return info->bytes_mono * 2;
    return info->bytes_mono;
}

/* 譜面の BGM-only 判定（§29）: BGM イベント（ch01）に現れ、演奏
 * ノートと不可視キー音（ch31-36、叩くと鳴るためキー音扱い）の
 * どちらにも現れない #WAV ID の集合を out に立てる */
static void snd_bgm_only_map(const BmsChart *chart,
                             unsigned char out[BMS_MAX_DEFS])
{
    unsigned char key_used[BMS_MAX_DEFS];
    memset(key_used, 0, sizeof(key_used));
    memset(out, 0, BMS_MAX_DEFS);
    for (int i = 0; i < chart->note_count; i++)
        if (chart->notes[i].wav >= 0 && chart->notes[i].wav < BMS_MAX_DEFS)
            key_used[chart->notes[i].wav] = 1;
    for (int i = 0; i < chart->ghost_count; i++)
        if (chart->ghosts[i].wav >= 0 &&
            chart->ghosts[i].wav < BMS_MAX_DEFS)
            key_used[chart->ghosts[i].wav] = 1;
    for (int i = 0; i < chart->bgm_count; i++) {
        int w = chart->bgm[i].wav;
        if (w >= 0 && w < BMS_MAX_DEFS && !key_used[w]) out[w] = 1;
    }
}

/* ------------------------------------------------------------------ */
/* 分割読み込み（音源ストリーミング）                                  */
/*                                                                     */
/* BGA のラウンドAI と同じ設計: 使用時刻テーブル＋先読みウィンドウ    */
/* ＋常駐予算＋ワーカースレッドでデコードし、次回使用が最も遠い音     */
/* から退避する。音源固有の事情は2点:                                 */
/* - 再生中の音源メモリは解放しない。退避は voice_lock の下で       */
/*   「その ID を鳴らしているボイスが無い」ことを確認してから行う   */
/*   （ボイスは PCM ポインタを保持し、音声スレッドが読むため）。     */
/*   鳴っている間はピン留めされ、予算を超えても残る                  */
/* - 単一音源が予算を超える場合（長尺 BGM 等）は、必要になったら     */
/*   予算に関わらず読み込む（予算は退避可能な分の上限として扱う）   */
/* デコードが間に合わなかった音は mixer_play 側で無音＋miss 集計     */
/* （上の g_snd_stream_miss）。音声経路は一切ブロックしない           */
/* ------------------------------------------------------------------ */

#define SND_QUEUE_MAX       512   /* ワーカーの依頼リング */
#define SND_PENDING_MAX     16    /* デコード済み・未昇格の件数上限 */
/* 未昇格バイトの上限は予算の 3/8（ワーカ側で st_budget * 3 / 8 と
 * 計算する）。ワーカーの先行しすぎで常駐＋未昇格＋デコード中間
 * バッファが膨らむのを抑える */
/* 1回の update で昇格させるバイト数の上限（常駐の overshoot を
 * 抑える。最低1件は必ず進める） */
#define SND_PROMOTE_BYTE_CAP (1u * 1024u * 1024u)
/* ワーカー不在（スレッド生成失敗）時に1回の全体更新で同期
 * デコードする件数の上限 */
#define SND_SYNC_PER_UPDATE 2

struct SndStreamRt {
    SDL_Thread *thread;
    SDL_mutex  *mutex;
    SDL_sem    *sem;
    SDL_cond   *cond;
    int         ids[SND_QUEUE_MAX];
    int         head, count;
    unsigned    gen;        /* 世代（シークで旧結果を捨てる） */
    int         quit;
    int         pending;    /* SND_ST_READY の数 */
    size_t      pending_bytes;
    double      pos_ms;     /* メイン側の現在位置（古い依頼の間引き用） */
};

/* ストリーミング状態（st_state / fail_reason / st_gen）はメインと
 * ワーカーの両方が触るため、rt ミューテックスで保護する
 * （第2回レビュー指摘9）。以下のヘルパーはロック未保持で呼ぶこと。
 * ループで全IDを見る箇所はスナップショットを1回取ってから回す */
static void snd_rt_lock(SoundBank *bank)
{
    if (bank->st_rt && bank->st_rt->mutex)
        SDL_LockMutex(bank->st_rt->mutex);
}
static void snd_rt_unlock(SoundBank *bank)
{
    if (bank->st_rt && bank->st_rt->mutex)
        SDL_UnlockMutex(bank->st_rt->mutex);
}
static int snd_state_get(SoundBank *bank, int id)
{
    snd_rt_lock(bank);
    int v = bank->st_state[id];
    snd_rt_unlock(bank);
    return v;
}
static int snd_fail_reason_get(const SoundBank *bank, int id)
{
    /* const を外すのはミューテックス操作のためだけ */
    SoundBank *b = (SoundBank *)bank;
    snd_rt_lock(b);
    int v = b->fail_reason[id];
    snd_rt_unlock(b);
    return v;
}
static void snd_snapshot_state_fail(SoundBank *bank,
                                    unsigned char *states,
                                    unsigned char *fails)
{
    snd_rt_lock(bank);
    if (states) memcpy(states, bank->st_state, BMS_MAX_DEFS);
    if (fails) memcpy(fails, bank->fail_reason, BMS_MAX_DEFS);
    snd_rt_unlock(bank);
}

/* pos 以降で最初に使われる時刻。二度と使われなければ大きな値 */
static double snd_next_use(const SoundBank *bank, int id, double pos)
{
    int off = bank->st_use_off[id];
    int cnt = bank->st_use_cnt[id];
    int lo = 0, hi = cnt;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (bank->st_use_times[off + mid] >= pos) hi = mid;
        else lo = mid + 1;
    }
    if (lo >= cnt) return 1e18;
    return bank->st_use_times[off + lo];
}

/* 使用時刻テーブルの構築（notes / bgm / ghosts はいずれも時刻
 * 昇順なので、マージしながら ID ごとのスライスへ積むとスライス内も
 * 昇順になる）。不可視キー音（ghosts、叩くと鳴る）も使用時刻に
 * 含める: 含めないと ghost だけに現れる音が先読み対象から漏れ、
 * 叩いた時点で常駐していない（第2回レビュー指摘10） */
static int snd_build_use_table(SoundBank *bank, const BmsChart *chart)
{
    int total = chart->note_count + chart->bgm_count +
                chart->ghost_count;
    bank->st_use_times = (double *)malloc(sizeof(double) *
                                          (size_t)(total > 0 ? total : 1));
    if (!bank->st_use_times) return 0;
    bank->st_use_total = total;
    int cnt[BMS_MAX_DEFS];
    memset(cnt, 0, sizeof(cnt));
    for (int i = 0; i < chart->note_count; i++) {
        int w = chart->notes[i].wav;
        if (w > 0 && w < BMS_MAX_DEFS) cnt[w]++;
    }
    for (int i = 0; i < chart->bgm_count; i++) {
        int w = chart->bgm[i].wav;
        if (w > 0 && w < BMS_MAX_DEFS) cnt[w]++;
    }
    for (int i = 0; i < chart->ghost_count; i++) {
        int w = chart->ghosts[i].wav;
        if (w > 0 && w < BMS_MAX_DEFS) cnt[w]++;
    }
    int off = 0;
    int fill[BMS_MAX_DEFS];
    for (int id = 0; id < BMS_MAX_DEFS; id++) {
        bank->st_use_off[id] = off;
        bank->st_use_cnt[id] = 0;
        fill[id] = off;
        off += cnt[id];
    }
    int ni = 0, bi = 0, gi = 0;
    while (ni < chart->note_count || bi < chart->bgm_count ||
           gi < chart->ghost_count) {
        /* 3列の先頭のうち最も早い時刻のものを取る（同着は
         * notes → bgm → ghosts の順。スライス内の昇順は保たれる） */
        int src = -1;
        double best = 0.0;
        if (ni < chart->note_count) {
            src = 0; best = chart->notes[ni].time_ms;
        }
        if (bi < chart->bgm_count &&
            (src < 0 || chart->bgm[bi].time_ms < best)) {
            src = 1; best = chart->bgm[bi].time_ms;
        }
        if (gi < chart->ghost_count &&
            (src < 0 || chart->ghosts[gi].time_ms < best)) {
            src = 2; best = chart->ghosts[gi].time_ms;
        }
        int w;
        double t = best;
        if (src == 0)      { w = chart->notes[ni].wav;  ni++; }
        else if (src == 1) { w = chart->bgm[bi].wav;    bi++; }
        else               { w = chart->ghosts[gi].wav; gi++; }
        if (w > 0 && w < BMS_MAX_DEFS) {
            bank->st_use_times[fill[w]++] = t;
            bank->st_use_cnt[w]++;
        }
    }
    return 1;
}

/* 常駐させる（samples[] へ PCM を移し、会計を更新する） */
static void snd_install_resident(SoundBank *bank, int id, Sample *s)
{
    bank->samples[id] = *s;
    s->pcm = NULL;
    s->frames = 0;
    size_t bytes = sample_stored_bytes(&bank->samples[id]);
    bank->st_est[id] = bytes;   /* 見積りは実バイトで置き換える */
    snd_rt_lock(bank);
    bank->st_state[id] = SND_ST_RESIDENT;
    snd_rt_unlock(bank);
    bank->st_resident_bytes += bytes;
    bank->total_bytes += bytes;
    if (bank->st_resident_bytes > bank->st_peak_bytes)
        bank->st_peak_bytes = bank->st_resident_bytes;
    bank->st_promoted++;
}

/* READY（デコード済み・未昇格）を昇格させる。1回で
 * SND_PROMOTE_BYTE_CAP まで（最低1件は進める） */
static void snd_promote_ready(SoundBank *bank)
{
    struct SndStreamRt *rt = bank->st_rt;
    unsigned char states[BMS_MAX_DEFS];
    snd_snapshot_state_fail(bank, states, NULL);
    size_t moved = 0;
    for (int id = 0; id < BMS_MAX_DEFS; id++) {
        if (states[id] != SND_ST_READY) continue;
        Sample s;
        size_t bytes;
        snd_rt_lock(bank);
        if (bank->st_state[id] != SND_ST_READY) {
            snd_rt_unlock(bank);
            continue;   /* スナップショット後に状態が変わった */
        }
        s = bank->st_staged[id];
        bank->st_staged[id].pcm = NULL;
        bank->st_staged[id].frames = 0;
        bank->st_state[id] = SND_ST_NONE;   /* install で RESIDENT に */
        bytes = sample_stored_bytes(&s);
        if (rt) {
            if (rt->pending > 0) rt->pending--;
            if (rt->pending_bytes >= bytes) rt->pending_bytes -= bytes;
            else rt->pending_bytes = 0;
            SDL_CondSignal(rt->cond);
        }
        snd_rt_unlock(bank);
        if (!s.pcm) continue;
        snd_install_resident(bank, id, &s);   /* PCM の所有権は移る */
        moved += bytes;
        if (moved >= SND_PROMOTE_BYTE_CAP) break;
    }
}

/* その ID を鳴らしているボイスがあるか（voice_lock 保持前提） */
static int snd_voice_pinned_locked(int id)
{
    for (int v = 0; v < VOICE_COUNT; v++) {
        const Voice *vc = &g_voices[v];
        if (vc->active && !vc->is_beep && vc->wav_id == id) return 1;
    }
    return 0;
}

/* 常駐をやめる。再生中（ボイス参照中）の音源は解放しない。
 * PCM の free とプールデコーダの閉鎖は voice_lock の外で行う
 * （ロック内 free はコールバック停止時間に直結する。指摘9）。
 * ロック内ではポインタの切り離しだけを行い、以降コールバックが
 * そのメモリに触れないことを保証してから外で解放する */
static void snd_evict_one(SoundBank *bank, int id)
{
    if (snd_state_get(bank, id) != SND_ST_RESIDENT) return;
    void *detached[OGG_VOICE_HARD_MAX];
    int ndet = 0;
    int16_t *pcm = NULL;
    size_t bytes = 0;
    voice_lock();
    if (snd_voice_pinned_locked(id)) {
        voice_unlock();
        return;   /* ピン留め中 */
    }
    /* アイドルなプールデコーダがこのサンプルの圧縮データを参照
     * している場合は先に無効化する（解放後 UAF・誤ヒット防止） */
    ndet = ogg_slots_invalidate_sample(&bank->samples[id], detached,
                                       OGG_VOICE_HARD_MAX);
    if (ndet < 0) {
        voice_unlock();
        return;   /* 発音中スロットが参照している */
    }
    bytes = sample_stored_bytes(&bank->samples[id]);
    pcm = bank->samples[id].pcm;
    bank->samples[id].pcm = NULL;
    bank->samples[id].frames = 0;
    voice_unlock();
    for (int i = 0; i < ndet; i++) ogg_dec_close(detached[i]);
    free(pcm);
    bank->st_resident_bytes -= bytes;
    bank->total_bytes -= bytes;
    snd_rt_lock(bank);
    bank->st_state[id] = SND_ST_NONE;
    snd_rt_unlock(bank);
    bank->st_evicted++;
}

/* 退避パス: ウィンドウ外の常駐は予算に関わらず落とし、残りは
 * 次回使用が最も遠いものから予算まで落とす（ピン留め中と、
 * 単体で予算を超える音源は除く） */
static void snd_evict_pass(SoundBank *bank, double pos)
{
    const double lo = pos - SOUND_STREAM_GRACE_MS;
    const double hi = pos + SOUND_STREAM_LOOKAHEAD_MS;
    unsigned char states[BMS_MAX_DEFS];
    snd_snapshot_state_fail(bank, states, NULL);
    for (int id = 0; id < BMS_MAX_DEFS; id++) {
        if (states[id] != SND_ST_RESIDENT) continue;
        if (snd_next_use(bank, id, lo) > hi)
            snd_evict_one(bank, id);
    }
    if (bank->st_resident_bytes <= bank->st_budget) return;
    /* 候補を次回使用の遠い順に並べて落とす。ただし単体で予算を
     * 超える音源（長尺 BGM 等）は予算内に収める手段が無いので
     * トリム対象から外し、必要な間は常駐を許す（ソフトキャップ。
     * ウィンドウ外退避とピン留めの規則には従来どおり従う）。
     * その分はトリムの目標にも足す: 落とせない常駐があるのに
     * 予算ちょうどを目指すと、到達不能な目標に向けて他の音源を
     * 落とし続ける空転になるため */
    int cand[BMS_MAX_DEFS];
    int n = 0;
    size_t floor_bytes = 0;
    snd_snapshot_state_fail(bank, states, NULL);
    for (int id = 0; id < BMS_MAX_DEFS; id++) {
        if (states[id] != SND_ST_RESIDENT) continue;
        /* 計画側が「予算内」と判定した集合（st_keep）は落とさない。
         * ゲートとトリムで判定が食い違うと、入れた音を落として
         * また入れる空転になるため、両者を一致させる */
        if (bank->st_keep[id]) continue;
        size_t bytes = sample_stored_bytes(&bank->samples[id]);
        if (bytes > bank->st_budget) { floor_bytes += bytes; continue; }
        cand[n++] = id;
    }
    const size_t target = bank->st_budget + floor_bytes;
    if (bank->st_resident_bytes <= target) return;
    for (int a = 1; a < n; a++) {
        int v = cand[a];
        double nv = snd_next_use(bank, v, pos);
        int b = a - 1;
        while (b >= 0 && snd_next_use(bank, cand[b], pos) < nv) {
            cand[b + 1] = cand[b];
            b--;
        }
        cand[b + 1] = v;
    }
    for (int i = 0; i < n && bank->st_resident_bytes > target; i++)
        snd_evict_one(bank, cand[i]);
}

/* 1件を同期デコードして常駐させる（初期ウィンドウ・シーク・
 * ワーカー不在時のフォールバック用）。ワーカーと競合したら
 * 世代を進めてワーカー側の結果を無効化する */
static int snd_load_sync(SoundBank *bank, int id)
{
    if (snd_state_get(bank, id) == SND_ST_RESIDENT) return 1;
    if (!bank->loaded[id] ||
        snd_fail_reason_get(bank, id) != BANK_FAIL_NONE) return 0;
    {
        /* READY ならこの1件だけ先に昇格させる（状態確認と受け渡しは
         * 同じロック区間で行う） */
        struct SndStreamRt *rt = bank->st_rt;
        Sample s;
        int ready = 0;
        snd_rt_lock(bank);
        if (bank->st_state[id] == SND_ST_READY) {
            ready = 1;
            s = bank->st_staged[id];
            bank->st_staged[id].pcm = NULL;
            bank->st_staged[id].frames = 0;
            bank->st_state[id] = SND_ST_NONE;
            if (rt) {
                size_t bytes = sample_stored_bytes(&s);
                if (rt->pending > 0) rt->pending--;
                if (rt->pending_bytes >= bytes)
                    rt->pending_bytes -= bytes;
                else rt->pending_bytes = 0;
                SDL_CondSignal(rt->cond);
            }
        }
        snd_rt_unlock(bank);
        if (ready) {
            if (!s.pcm) return 0;
            snd_install_resident(bank, id, &s);
            return 1;
        }
    }
    {
        /* ワーカーの仕掛かりがあれば無効化してから自分で読む。
         * ワーカーは世代不一致で結果を破棄する（PCM の所有権は
         * 衝突しない）。失敗記録も世代が現行の場合だけ行うため、
         * ここで無効化された旧依頼の失敗が恒久抑止にはならない */
        snd_rt_lock(bank);
        if (bank->st_state[id] == SND_ST_QUEUED ||
            bank->st_state[id] == SND_ST_DECODING) {
            bank->st_gen[id]++;
            bank->st_state[id] = SND_ST_NONE;
        }
        snd_rt_unlock(bank);
    }
    char full[1200];
    snd_full_path(bank->st_chart, id, full, sizeof(full));
    Sample s; memset(&s, 0, sizeof(s)); /* FUEKEY169: memset 化（警告消し。元は { NULL, 0 }） */
    int reason = BANK_FAIL_NONE;
    /* §42: QOA ディスクキャッシュがあればデコードごと省く */
    char actual[1200];
    int have_actual = 0, cache_hit = 0;
    if (snd_qoa_product_enabled() && snd_qoacache_enabled()) {
        have_actual = snd_resolve_actual(full, actual, sizeof(actual));
        if (have_actual) cache_hit = snd_qoacache_read(actual, &s);
    }
    if (!cache_hit && !load_one_stream(full, &s, &reason)) {
        snd_rt_lock(bank);
        bank->fail_reason[id] = (unsigned char)reason;
        bank->st_decode_failed++;
        snd_rt_unlock(bank);
        char idstr[3];
        wav_id_str(id, bank->st_chart->base62, idstr);
        SDL_Log("sound: stream: #WAV%s '%s' decode failed: %s",
                idstr, bank->st_chart->wav_name[id],
                bank_fail_str(reason));
        return 0;
    }
    /* QOA 製品化（§31）: デコード直後に QOA 化する（サイズ
     * ガード付き）。§42: BGM-only も対象に含める。PCM のまま
     * だと、多数の BGM スライスが同時発音でピン留めされる譜面
     * （ectoplasm 型）で常駐の下限が予算を超えて膨らみ、実機が
     * OOM で落ちるため。全量読み込み側の BGM-only（形式3/PCM
     * 保持、§29）は従来どおり */
    if (!cache_hit) {
        if (snd_qoa_product_enabled())
            sample_make_qoa(&s, 1);
        if (have_actual) snd_qoacache_write(actual, &s);
    }
    snd_install_resident(bank, id, &s);
    return 1;
}

/* [pos-GRACE, pos+LOOKAHEAD] のウィンドウで必要な音源を、次回
 * 使用が近い順に集める。戻り値は件数（nexts に次回使用時刻） */
static int snd_window_ids(SoundBank *bank, double pos,
                          int *ids, double *nexts, int max_ids)
{
    const double lo = pos - SOUND_STREAM_GRACE_MS;
    const double hi = pos + SOUND_STREAM_LOOKAHEAD_MS;
    int n = 0;
    for (int id = 0; id < BMS_MAX_DEFS && n < max_ids; id++) {
        if (!bank->loaded[id]) continue;
        if (bank->st_use_cnt[id] == 0) continue;
        if (snd_next_use(bank, id, lo) > hi) continue;
        /* 収録判定は grace 込み（再生直後の保持のため）だが、
         * 順位と「差し迫り」の判定には pos 以降の使用を使う。
         * 過去の使用を次回使用として扱うと、再生直後の音源が
         * 「最も差し迫った音」に化け、退避されるたびに即座に
         * 再依頼されて空転する */
        ids[n] = id;
        nexts[n] = snd_next_use(bank, id, pos);
        n++;
    }
    for (int a = 1; a < n; a++) {
        int v = ids[a];
        double nv = nexts[a];
        int b = a - 1;
        while (b >= 0 && nexts[b] > nv) {
            ids[b + 1] = ids[b];
            nexts[b + 1] = nexts[b];
            b--;
        }
        ids[b + 1] = v;
        nexts[b + 1] = nv;
    }
    return n;
}

/* ウィンドウを同期的に用意する（初期・シーク用）。予算を超える
 * 分は差し迫った使用（pos+SOUND_STREAM_SYNC_EXEMPT_MS 以内、
 * 曲頭 5 秒相当）だけを優先し、残りは update の追随に任せる。
 * 免除範囲の根拠は sound.h の SOUND_STREAM_SYNC_EXEMPT_MS の
 * コメント参照（bmson の WAV ステムが曲頭に一斉開始する譜面で、
 * ワーカーのデコード待ちによる序盤の音抜けが実測された） */
static void snd_sync_window(SoundBank *bank, double pos)
{
    snd_promote_ready(bank);
    memset(bank->st_keep, 0, sizeof(bank->st_keep));
    int ids[BMS_MAX_DEFS];
    double nexts[BMS_MAX_DEFS];
    int n = snd_window_ids(bank, pos, ids, nexts, BMS_MAX_DEFS);
    unsigned char states[BMS_MAX_DEFS], fails[BMS_MAX_DEFS];
    snd_snapshot_state_fail(bank, states, fails);
    for (int i = 0; i < n; i++) {
        int id = ids[i];
        if (states[id] == SND_ST_RESIDENT) {
            bank->st_keep[id] = 1;   /* 既に居るものは追い出さない */
            continue;
        }
        if (fails[id] != BANK_FAIL_NONE) continue;
        if (bank->st_resident_bytes > bank->st_budget &&
            nexts[i] > pos + SOUND_STREAM_SYNC_EXEMPT_MS)
            continue;
        if (snd_load_sync(bank, id)) bank->st_keep[id] = 1;
        load_progress(i + 1, n);
    }
    snd_evict_pass(bank, pos);
}

/* ------------------------------------------------------------------ */
/* ワーカー（デコード専用）                                            */
/* ------------------------------------------------------------------ */

static int SDLCALL snd_worker_main(void *data)
{
    SoundBank *bank = (SoundBank *)data;
    struct SndStreamRt *rt = bank->st_rt;
    const BmsChart *chart = bank->st_chart;
    /* BGA ワーカーと同じく NORMAL（メインはプロセス優先度を
     * 上げてあり競合しない）。キューが空の間はセマフォで眠る */
    SDL_SetThreadPriority(SDL_THREAD_PRIORITY_NORMAL);
    /* ラウンドCT（isover ヒッチの A/B 実験）: ワーカーの CPU 親和性と
     * スケジューリングを env で切り替える実験フック。
     *   FUEKEY_EXP_SND_AFF=0|1   その CPU に固定（未指定は全 CPU）
     *   FUEKEY_EXP_SND_FIFO=<n>  SCHED_FIFO 優先度 n（書込スレッドの
     *                            20 より下に置くこと）
     * メイン固定実験（FUEKEY_EXP_MAIN_AFF）と併用した場合は、生成時に
     * 継承した狭いマスクをここで条件どおりに付け直し、条件同士が
     * 混ざらないようにする。実験 env が一切無ければ製品動作どおり
     * 何も触らない */
    /* FUEKEY169: ワーカーの CPU 親和性/SCHED_FIFO 実験フック
     * （FUEKEY_EXP_SND_*、Linux 固有）は削除 */
    for (;;) {
        /* ラウンドEB: ワーカーの停滞切り分け用に、待ち区間が
         * 500ms を超えたら1行出す（通常の空キュー睡眠は、目覚めた
         * 時点でキューが空なので対象外）。2026-12-05 の ectoplasm
         * __5N で、pos 38808→48024 の約9秒間デコード完了が止まり
         * キューが 117 まで膨らむ事象があり、ブロック箇所（セマフォ
         * 待ち／未昇格上限待ち／解決・キャッシュ読み）の特定に使う */
        const Uint64 sw_t0 = SDL_GetPerformanceCounter();
        SDL_SemWait(rt->sem);
        SDL_LockMutex(rt->mutex);
        {
            const double sw_ms =
                (double)(SDL_GetPerformanceCounter() - sw_t0) *
                1000.0 / (double)SDL_GetPerformanceFrequency();
            if (sw_ms >= 500.0 && rt->count > 0)
                SDL_Log("sound: worker: sem/mutex wait %.0f ms "
                        "(count %d pending %d bytes %.2f MB)",
                        sw_ms, rt->count, rt->pending,
                        rt->pending_bytes / 1048576.0);
        }
        if (rt->quit) {
            SDL_UnlockMutex(rt->mutex);
            break;
        }
        /* 未昇格が上限に達していたら、メイン側の昇格で空くまで
         * 待つ（デコード済みの山でメモリが膨らまないように） */
        {
            const Uint64 pw_t0 = SDL_GetPerformanceCounter();
            while (!rt->quit && rt->count > 0 &&
                   (rt->pending >= SND_PENDING_MAX ||
                    rt->pending_bytes >= bank->st_budget * 3 / 8))
                SDL_CondWaitTimeout(rt->cond, rt->mutex, 50);
            const double pw_ms =
                (double)(SDL_GetPerformanceCounter() - pw_t0) *
                1000.0 / (double)SDL_GetPerformanceFrequency();
            if (pw_ms >= 500.0)
                SDL_Log("sound: worker: pending wait %.0f ms "
                        "(pending %d bytes %.2f MB count %d)",
                        pw_ms, rt->pending,
                        rt->pending_bytes / 1048576.0, rt->count);
        }
        if (rt->quit) {
            SDL_UnlockMutex(rt->mutex);
            break;
        }
        if (rt->count == 0) {
            SDL_UnlockMutex(rt->mutex);
            continue;
        }
        int id = rt->ids[rt->head];
        rt->head = (rt->head + 1) % SND_QUEUE_MAX;
        rt->count--;
        unsigned gen = rt->gen;
        if (bank->st_state[id] != SND_ST_QUEUED ||
            bank->st_gen[id] != gen) {
            SDL_UnlockMutex(rt->mutex);
            continue;   /* シーク等で無効化された依頼 */
        }
        /* 待ち行列に長くいた依頼は、対象の使用がウィンドウの
         * 外に出ていることがある。その場合はデコードせずに
         * 落とす（必要になれば update が再依頼する）。ワーカーの
         * 仕事の大半が「退避→再依頼」の空転になるのを防ぐ */
        if (snd_next_use(bank, id, rt->pos_ms - SOUND_STREAM_GRACE_MS) >
            rt->pos_ms + SOUND_STREAM_LOOKAHEAD_MS) {
            bank->st_state[id] = SND_ST_NONE;
            SDL_UnlockMutex(rt->mutex);
            continue;
        }
        bank->st_state[id] = SND_ST_DECODING;
        /* ラウンドCS: デコード計測用に、取り出し時点の再生位置と
         * 行列の残数を控える */
        const double dec_pos = rt->pos_ms;
        const int dec_q = rt->count;
        SDL_UnlockMutex(rt->mutex);

        char full[1200];
        snd_full_path(chart, id, full, sizeof(full));
        Sample s; memset(&s, 0, sizeof(s)); /* FUEKEY169: memset 化（警告消し。元は { NULL, 0 }） */
        int reason = BANK_FAIL_NONE;
        /* §42: QOA ディスクキャッシュがあればデコードごと省く */
        char actual[1200];
        int have_actual = 0, cache_hit = 0;
        /* ラウンドEB: 解決＋キャッシュ読みは dec の計測対象外。
         * ここが秒単位で止まる事象の切り分け用に、500ms 超過時
         * だけ1行出す */
        const Uint64 rc_t0 = SDL_GetPerformanceCounter();
        if (snd_qoa_product_enabled() && snd_qoacache_enabled()) {
            have_actual = snd_resolve_actual(full, actual,
                                             sizeof(actual));
            if (have_actual) cache_hit = snd_qoacache_read(actual, &s);
        }
        {
            const double rc_ms =
                (double)(SDL_GetPerformanceCounter() - rc_t0) *
                1000.0 / (double)SDL_GetPerformanceFrequency();
            if (rc_ms >= 500.0)
                SDL_Log("sound: worker: resolve/cache %.0f ms "
                        "id %d hit %d", rc_ms, id, cache_hit);
        }
        const Uint64 dt0 = SDL_GetPerformanceCounter();
        int ok = cache_hit ? 1 : load_one_stream(full, &s, &reason);
        const Uint64 dt1 = SDL_GetPerformanceCounter();
        /* QOA 製品化（§31）: 同期経路と同じく、デコード直後に
         * QOA 化する（サイズガード付き。エンコードは qoa_encode
         * の純粋関数のためワーカーから呼んでよい）。§42: BGM-only
         * も対象（同期経路のコメント参照） */
        if (ok && snd_qoa_product_enabled() && !cache_hit)
            sample_make_qoa(&s, 1);
        /* ラウンドCS: ワーカーの作業量と演奏中ヒッチの相関を見る
         * ための恒常ログ（1デコード1行、バッチ書き込み経由）。
         * dec = ファイル読み＋デコード、enc = QOA 変換 */
        if (ok) {
            const Uint64 dt2 = SDL_GetPerformanceCounter();
            const double pfreq =
                (double)SDL_GetPerformanceFrequency();
            SDL_Log("snddec: pos %.0f id %d stored %.2f MB "
                    "dec %.1f ms enc %.1f ms q %d",
                    dec_pos, id,
                    sample_stored_bytes(&s) / 1048576.0,
                    (double)(dt1 - dt0) * 1000.0 / pfreq,
                    (double)(dt2 - dt1) * 1000.0 / pfreq, dec_q);
        }
        /* §42: 変換結果をキャッシュへ（次回から読み込みだけ） */
        if (ok && have_actual && !cache_hit) {
            /* ラウンドEB: 書き込みが秒単位で止まる場合の切り分け */
            const Uint64 qw_t0 = SDL_GetPerformanceCounter();
            snd_qoacache_write(actual, &s);
            const double qw_ms =
                (double)(SDL_GetPerformanceCounter() - qw_t0) *
                1000.0 / (double)SDL_GetPerformanceFrequency();
            if (qw_ms >= 500.0)
                SDL_Log("sound: worker: cache write %.0f ms id %d",
                        qw_ms, id);
        }

        SDL_LockMutex(rt->mutex);
        /* この依頼がまだ現行か（シーク/同期読みで無効化されて
         * いないか）。旧世代の結果は成功・失敗とも捨てる。とくに
         * 失敗を記録すると fail_reason が恒久的に立ち、同期読みで
         * 既に常駐している音まで再ロード不能になるため、失敗記録は
         * 現行世代の場合だけ行う（第2回レビュー指摘9） */
        int current = !rt->quit &&
                      bank->st_state[id] == SND_ST_DECODING &&
                      bank->st_gen[id] == gen && rt->gen == gen;
        if (ok && current) {
            bank->st_staged[id] = s;
            s.pcm = NULL;
            s.frames = 0;
            bank->st_state[id] = SND_ST_READY;
            rt->pending++;
            rt->pending_bytes +=
                sample_stored_bytes(&bank->st_staged[id]);
        } else {
            if (current)
                bank->st_state[id] = SND_ST_NONE;
            if (!ok && current) {
                bank->fail_reason[id] = (unsigned char)reason;
                bank->st_decode_failed++;
                char idstr[3];
                wav_id_str(id, chart->base62, idstr);
                SDL_Log("sound: stream: #WAV%s '%s' decode failed: %s",
                        idstr, chart->wav_name[id],
                        bank_fail_str(reason));
            }
            free(s.pcm);
        }
        SDL_UnlockMutex(rt->mutex);
    }
    return 0;
}

static void snd_worker_start(SoundBank *bank)
{
    struct SndStreamRt *rt =
        (struct SndStreamRt *)calloc(1, sizeof(struct SndStreamRt));
    if (!rt) {
        SDL_Log("sound: stream: worker state unavailable, sync fallback");
        return;
    }
    rt->mutex = SDL_CreateMutex();
    rt->sem = SDL_CreateSemaphore(0);
    rt->cond = SDL_CreateCond();
    if (!rt->mutex || !rt->sem || !rt->cond) {
        if (rt->mutex) SDL_DestroyMutex(rt->mutex);
        if (rt->sem) SDL_DestroySemaphore(rt->sem);
        if (rt->cond) SDL_DestroyCond(rt->cond);
        free(rt);
        SDL_Log("sound: stream: worker sync primitives unavailable");
        return;
    }
    bank->st_rt = rt;
    rt->thread = SDL_CreateThread(snd_worker_main, "bms-snd", bank);
    if (!rt->thread) {
        /* スレッドが作れない環境では update 側の同期読み込みに
         * フォールバックする（bank_stream_update が rt->thread の
         * 有無で切り替える）。同期オブジェクトは昇格の受け渡しに
         * 使うため残す */
        SDL_Log("sound: stream: worker thread unavailable, sync fallback");
    }
}

static void snd_worker_stop(SoundBank *bank)
{
    struct SndStreamRt *rt = bank->st_rt;
    if (!rt) return;
    if (rt->thread) {
        SDL_LockMutex(rt->mutex);
        rt->quit = 1;
        SDL_CondSignal(rt->cond);
        SDL_UnlockMutex(rt->mutex);
        SDL_SemPost(rt->sem);
        SDL_WaitThread(rt->thread, NULL);   /* 必ず join してから戻る */
        rt->thread = NULL;
    }
    if (rt->mutex) SDL_DestroyMutex(rt->mutex);
    if (rt->sem) SDL_DestroySemaphore(rt->sem);
    if (rt->cond) SDL_DestroyCond(rt->cond);
    free(rt);
    bank->st_rt = NULL;
}

/* ワーカーへデコードを依頼する（重複依頼は st_state で弾く）。
 * prio の依頼は行列の先頭に入れる: 使用が差し迫った音が、遠い
 * 未来の先行依頼の後ろで待たされると間に合わなくなるため */
static void snd_enqueue(SoundBank *bank, int id, int prio)
{
    struct SndStreamRt *rt = bank->st_rt;
    if (!rt || !rt->thread) return;
    if (!bank->loaded[id]) return;
    SDL_LockMutex(rt->mutex);
    if (bank->fail_reason[id] == BANK_FAIL_NONE &&
        bank->st_state[id] == SND_ST_NONE &&
        rt->count < SND_QUEUE_MAX) {
        if (prio) {
            rt->head = (rt->head + SND_QUEUE_MAX - 1) % SND_QUEUE_MAX;
            rt->ids[rt->head] = id;
        } else {
            int tail = (rt->head + rt->count) % SND_QUEUE_MAX;
            rt->ids[tail] = id;
        }
        rt->count++;
        bank->st_state[id] = SND_ST_QUEUED;
        bank->st_gen[id] = rt->gen;
        SDL_SemPost(rt->sem);
    }
    SDL_UnlockMutex(rt->mutex);
}

void bank_stream_update(SoundBank *bank, double pos_ms, int paused)
{
    if (!bank || !bank->streaming) return;
    if (paused) return;   /* ポーズ中はウィンドウを凍結する */
    /* ワーカーの間引き判定用に現在位置を共有する */
    struct SndStreamRt *rt0 = bank->st_rt;
    if (rt0 && rt0->mutex) {
        SDL_LockMutex(rt0->mutex);
        rt0->pos_ms = pos_ms;
        SDL_UnlockMutex(rt0->mutex);
    }

    /* 昇格は毎回（発音より前に呼ばれる前提で、READY を常駐へ） */
    snd_promote_ready(bank);
    /* 予算超過分は全体更新を待たずに落とす。VM のようにフレーム
     * レートが実時間より速い環境では、100ms 区切りの全体更新の
     * 間に昇格が積み上がり、常駐が予算を大きく超えてしまうため */
    if (bank->st_resident_bytes > bank->st_budget)
        snd_evict_pass(bank, pos_ms);

    /* 全体更新（依頼・退避）は、位置が 100ms 以上進んだときだけ
     * 行う（BGA と同じ律速。VM の高速フレームでも破綻しない） */
    int full = !bank->st_full_valid ||
               pos_ms - bank->st_last_full_ms >= 100.0 ||
               pos_ms < bank->st_last_full_ms - 100.0;
    if (!full) return;
    if (bank->st_full_valid &&
        pos_ms < bank->st_last_full_ms - 100.0) {
        /* 大きな巻き戻しは seek 経由が原則だが、安全側に倒す */
        bank_stream_seek(bank, pos_ms);
        return;
    }
    bank->st_last_full_ms = pos_ms;
    bank->st_full_valid = 1;

    int ids[BMS_MAX_DEFS];
    double nexts[BMS_MAX_DEFS];
    int n = snd_window_ids(bank, pos_ms, ids, nexts, BMS_MAX_DEFS);
    /* 依頼は次回使用が近い順に、見積りの累積が予算に収まる範囲
     * だけ出す。常駐・仕掛かり・昇格待ちは、その使用順位の枠を
     * 既に占めているものとして累積に含める。常駐量そのもので
     * ゲートを開閉すると、退避された音源が次の更新で即再依頼
     * され、デコードが空転する（スラッシング）ため、累積方式で
     * 判定を安定させる。差し迫った使用は予算に関わらず依頼
     * する。閾値は「使用まで 3000ms」: VM 検証のように再生が
     * 実時間の数十倍で進む環境でも、実時間で数十ms のデコード
     * 余裕が残るように取る（実機の実時間では十分に先行する） */
    struct SndStreamRt *rt = bank->st_rt;
    int sync_left = (rt && rt->thread) ? 0 : SND_SYNC_PER_UPDATE;
    size_t planned = 0;
    memset(bank->st_keep, 0, sizeof(bank->st_keep));
    unsigned char states[BMS_MAX_DEFS], fails[BMS_MAX_DEFS];
    snd_snapshot_state_fail(bank, states, fails);
    for (int i = 0; i < n; i++) {
        int id = ids[i];
        if (fails[id] != BANK_FAIL_NONE) continue;
        int urgent = nexts[i] <= pos_ms + 3000.0;
        if (states[id] != SND_ST_NONE) {
            planned += bank->st_est[id];   /* 枠は占有済み */
            /* 累積が予算内に収まる順位のものと、差し迫ったものは
             * トリムから保護する（ゲートとトリムの判定一致） */
            if (planned <= bank->st_budget || urgent)
                bank->st_keep[id] = 1;
            continue;
        }
        if (!urgent && planned + bank->st_est[id] > bank->st_budget)
            continue;   /* 予算の枠外は今回見送り（使用が近づけば入る） */
        bank->st_keep[id] = 1;
        if (rt && rt->thread) {
            snd_enqueue(bank, id, urgent);
            planned += bank->st_est[id];
        } else if (sync_left > 0) {
            if (snd_load_sync(bank, id)) planned += bank->st_est[id];
            sync_left--;
        }
    }
    snd_evict_pass(bank, pos_ms);
}

void bank_stream_seek(SoundBank *bank, double pos_ms)
{
    if (!bank || !bank->streaming) return;
    /* ワーカーの世代を進め、キューを空にする。デコード中の1件は
     * 完了時に世代不一致で破棄される */
    struct SndStreamRt *rt = bank->st_rt;
    if (rt && rt->mutex) {
        SDL_LockMutex(rt->mutex);
        rt->gen++;
        rt->pos_ms = pos_ms;
        while (rt->count > 0) {
            int id = rt->ids[rt->head];
            rt->head = (rt->head + 1) % SND_QUEUE_MAX;
            rt->count--;
            if (bank->st_state[id] == SND_ST_QUEUED)
                bank->st_state[id] = SND_ST_NONE;
        }
        SDL_UnlockMutex(rt->mutex);
    }
    bank->st_full_valid = 0;
    snd_sync_window(bank, pos_ms);
}

void bank_stream_stats(const SoundBank *bank, SoundStreamStats *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!bank) return;
    SoundBank *b = (SoundBank *)bank;
    snd_rt_lock(b);
    out->promoted = bank->st_promoted;
    out->evicted = bank->st_evicted;
    out->decode_failed = bank->st_decode_failed;
    snd_rt_unlock(b);
    out->miss = g_snd_stream_miss;
    out->peak_resident = bank->st_peak_bytes;
    out->resident = bank->st_resident_bytes;
}

/* ラウンドEB: QOA キャッシュ事前読み（ページキャッシュ温め）。
 * 2026-12-05 の計測で、演奏中のキャッシュ読み（ヒット時）が
 * 2.5〜7.6 秒止まる事象を複数回確認した（SD の読み出し停滞。
 * 動画ワーカーの読みも同時に膨らみ、動画スタベーションの
 * 引き金になった）。演奏が始まる前に、この譜面で使う音の
 * キャッシュファイルを一通り読んでページキャッシュへ載せ、
 * 演奏中の SD 読みを（ログ書き込み以外）ほぼ無くす。
 * FUEKEY_SND_PREREAD=0 で無効化できる */
static int snd_preread_enabled(void)
{
    const char *e = FUEKEY_DEV_GETENV("FUEKEY_SND_PREREAD");
    return !(e && e[0] == '0');
}

static void snd_preread_cache(SoundBank *bank, const BmsChart *chart)
{
    if (!snd_preread_enabled()) return;
    if (!snd_qoa_product_enabled() || !snd_qoacache_enabled()) return;
    const Uint64 t0 = SDL_GetPerformanceCounter();
    char *buf = (char *)malloc(256 * 1024);
    if (!buf) return;
    int files = 0;
    double total = 0.0;
    for (int id = 0; id < BMS_MAX_DEFS; id++) {
        if (!bank->loaded[id] ||
            snd_fail_reason_get(bank, id) != BANK_FAIL_NONE) continue;
        if (bank->st_use_cnt[id] == 0) continue;   /* 未使用は温めない */
        char full[1200], actual[1200], cpath[1200];
        snd_full_path(chart, id, full, sizeof(full));
        if (!snd_resolve_actual(full, actual, sizeof(actual))) continue;
        snd_qoacache_path(actual, cpath, sizeof(cpath));
        FILE *f = fopen(cpath, "rb");
        if (!f) continue;   /* キャッシュ無しは通常デコード経路 */
        size_t r;
        while ((r = fread(buf, 1, 256 * 1024, f)) > 0)
            total += (double)r;
        fclose(f);
        files++;
        if (total >= 96.0 * 1048576.0) break;   /* 安全上限 */
    }
    free(buf);
    const double ms =
        (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 /
        (double)SDL_GetPerformanceFrequency();
    SDL_Log("sound: stream: cache preread: %d files, %.1f MB "
            "in %.0f ms", files, total / 1048576.0, ms);
}

/* 分割読み込みでの bank_load 本体。est/preason はプローブ結果
 * （呼び出し側が所有）。失敗は使用時刻テーブルの確保失敗のみで、
 * その場合は副作用なく 0 を返し、呼び出し側が従来経路へ倒す */
static int bank_load_streaming(SoundBank *bank, const BmsChart *chart,
                               const size_t *est, const int *preason)
{
    if (!snd_build_use_table(bank, chart)) return 0;
    bank->streaming = 1;
    bank->st_chart = chart;
    /* 予算（テスト/診断用に環境変数で上書き可） */
    bank->st_budget = SOUND_STREAM_BUDGET_BYTES;
    const char *be = FUEKEY_DEV_GETENV("FUEKEY_SND_BUDGET");
    if (be && be[0]) {
        long v = strtol(be, NULL, 10);
        if (v >= 65536) bank->st_budget = (size_t)v;
    }
    int used = 0;
    size_t est_total = 0;
    for (int id = 0; id < BMS_MAX_DEFS; id++) {
        if (!chart->wav_defined[id]) continue;
        if (preason[id] == BANK_FAIL_NONE) {
            bank->loaded[id] = 1;
            bank->loaded_count++;
            bank->st_est[id] = est[id];
            bank->st_state[id] = SND_ST_NONE;
            est_total += est[id];
            if (bank->st_use_cnt[id] > 0) used++;
        } else {
            /* プローブで失敗した定義は従来経路でも失敗する。
             * 従来と同じ形式でログに残す */
            char idstr[3];
            wav_id_str(id, chart->base62, idstr);
            bank->fail_reason[id] = (unsigned char)preason[id];
            bank->failed_count++;
            SDL_Log("sound: bank: #WAV%s '%s' load failed: %s",
                    idstr, chart->wav_name[id],
                    bank_fail_str(preason[id]));
        }
    }
    SDL_Log("sound: stream: %d sounds registered, used %d, events %d",
            bank->loaded_count, used, bank->st_use_total);
    SDL_Log("sound: stream: estimated stored %.1f MB -> windowed "
            "(budget %.1f MB)",
            est_total / 1048576.0, bank->st_budget / 1048576.0);
    /* デコードの一過性バッファ（数百KB〜数MB）は mmap で確保させ、
     * 解放時に OS へ返させる。既定のままでは glibc のアリーナに
     * 残り続け、メイン/ワーカー両スレッド分がピーク RSS を
     * 押し上げる（プロセス全域の設定で、一度きりでよい）。
     * §43: 閾値を 256KB→64KB に下げ、トリム閾値も 64KB にする。
     * キャッシュ全滅状態の初回プレイ（実機 ectoplasm・キャッシュ
     * 無効）でピーク RSS 61.9MB と OOM 境界（62.3MB で kill 実績）
     * に接していたため、小さめのデコードバッファもアリーナに
     * 滞留させない */
    /* FUEKEY169: Miyoo版の mallopt 調整（glibc 固有）は削除 */
    /* ラウンドEB: 先にキャッシュを一通り読んでページキャッシュを
     * 温めてから、曲頭のウィンドウを同期で用意し、ワーカーを起こす
     * （同期ウィンドウの読みが温まったキャッシュに当たるように） */
    snd_preread_cache(bank, chart);
    /* 曲頭のウィンドウを同期で用意してからワーカーを起こす */
    snd_sync_window(bank, 0.0);
    snd_worker_start(bank);
    SDL_Log("sound: stream: windowed: initial window %.1f / %.1f MB, "
            "worker %s",
            bank->st_resident_bytes / 1048576.0,
            bank->st_budget / 1048576.0,
            (bank->st_rt && bank->st_rt->thread) ? "on"
                                                 : "unavailable (sync fallback)");
    return 1;
}

/* 従来経路: 全件デコード（64MB 上限で失敗）。bank_load から
 * 呼ばれる前提で、bank の初期化は呼び出し側が行う */
/* 常駐済み PCM16 サンプルを ADPCM ステレオへその場で変換する
 * （検証専用）。モノラル（形式0）は L=R=元のモノラルで広げる
 * ため、聞こえは量子化誤差を除いて元の PCM 再生と一致する。
 * ステレオ（形式2、§29）はインターリーブをそのまま符号化する。
 * OGG 形式（形式3）は変換対象外（圧縮保持のまま）。
 * バイト数カウンタ（total_bytes / st_resident_bytes）は差分調整
 * する。st_peak_bytes は変換前の実ピークなので据え置く */
int bank_adpcm_convert(SoundBank *bank, int wav_id)
{
    if (!bank || wav_id < 0 || wav_id >= BMS_MAX_DEFS) return 0;
    if (bank->streaming) return 0;
    Sample *s = &bank->samples[wav_id];
    if (!bank->loaded[wav_id] || !s->pcm || s->frames <= 0) return 0;
    if (s->format != SAMPLE_FMT_PCM16_MONO &&
        s->format != SAMPLE_FMT_PCM16_STEREO) return 0;
    int16_t *inter = (int16_t *)malloc(sizeof(int16_t) *
                                       (size_t)s->frames * 2);
    if (!inter) return 0;
    if (s->format == SAMPLE_FMT_PCM16_STEREO) {
        memcpy(inter, s->pcm, sizeof(int16_t) * (size_t)s->frames * 2);
    } else {
        for (int i = 0; i < s->frames; i++)
            inter[(size_t)i * 2] = inter[(size_t)i * 2 + 1] = s->pcm[i];
    }
    Sample enc;
    memset(&enc, 0, sizeof(enc));
    int ok = sample_adpcm_encode(inter, s->frames, &enc);
    free(inter);
    if (!ok) return 0;
    size_t old_bytes = sample_stored_bytes(s);
    size_t new_bytes = sample_stored_bytes(&enc);
    int old_format = s->format;
    free(s->pcm);
    *s = enc;
    bank->total_bytes = bank->total_bytes - old_bytes + new_bytes;
    bank->st_resident_bytes =
        bank->st_resident_bytes - old_bytes + new_bytes;
    SDL_Log("sound: adpcm-test: wav %d converted PCM16 fmt %d -> "
            "IMA-ADPCM stereo (%zu -> %zu bytes, %d frames)",
            wav_id, old_format, old_bytes, new_bytes, s->frames);
    return 1;
}

/* 常駐済み PCM16 サンプルを QOA ステレオへその場で変換する
 * 本体（§31）。契約は bank_adpcm_convert と同一: モノラル
 * （形式0）は L=R に広げ、ステレオ（形式2）はそのまま符号化
 * する。ADPCM（形式1）と OGG（形式3）、QOA 自身（形式4）は
 * 対象外。バイト数カウンタも差分調整する。guard=1 は製品経路用
 * （サイズガード付き、サンプル単位のログは出さない） */
static int bank_qoa_convert_impl(SoundBank *bank, int wav_id,
                                 int guard, int verbose)
{
    if (!bank || wav_id < 0 || wav_id >= BMS_MAX_DEFS) return 0;
    if (bank->streaming) return 0;
    Sample *s = &bank->samples[wav_id];
    if (!bank->loaded[wav_id] || !s->pcm || s->frames <= 0) return 0;
    if (s->format != SAMPLE_FMT_PCM16_MONO &&
        s->format != SAMPLE_FMT_PCM16_STEREO) return 0;
    size_t old_bytes = sample_stored_bytes(s);
    int old_format = s->format;
    if (!sample_make_qoa(s, guard)) return 0;
    size_t new_bytes = sample_stored_bytes(s);
    bank->total_bytes = bank->total_bytes - old_bytes + new_bytes;
    bank->st_resident_bytes =
        bank->st_resident_bytes - old_bytes + new_bytes;
    if (verbose)
        SDL_Log("sound: qoa-test: wav %d converted PCM16 fmt %d -> "
                "QOA stereo (%zu -> %zu bytes, %d frames)",
                wav_id, old_format, old_bytes, new_bytes, s->frames);
    return 1;
}

/* 検証フック／selftest 用の無ガード変換（従来契約） */
int bank_qoa_convert(SoundBank *bank, int wav_id)
{
    return bank_qoa_convert_impl(bank, wav_id, 0, 1);
}

/* FUEKEY_SND_ADPCM_TEST の ID リスト（カンマ区切り 10 進）に
 * id が含まれるか */
static int adpcm_test_id_listed(const char *env, int id)
{
    const char *p = env;
    while (*p) {
        while (*p == ',' || *p == ' ') p++;
        if (!*p) break;
        char *end = NULL;
        long v = strtol(p, &end, 10);
        if (end == p) break;
        if (v == id) return 1;
        p = end;
    }
    return 0;
}

/* FUEKEY_SND_OGG_TEST の対象マップ（検証専用。§30）。
 * "all" またはカンマ区切りの #WAV ID（10 進。解釈は
 * FUEKEY_SND_ADPCM_TEST と同じ）で指定された定義を、全量ロード
 * 時に BGM 用ローダー（load_bgm_sample）で読む。OGG ソースは
 * 形式3（圧縮保持＋再生時デコード）になるため、キー音を含む
 * 全サンプルを OGG 化する検証ができる。未指定時は無効で、
 * 通常実行には一切影響しない。分割読み込み経路では発火しない
 * （ADPCM フックと同じ） */
static void snd_ogg_test_map(unsigned char out[BMS_MAX_DEFS])
{
    memset(out, 0, BMS_MAX_DEFS);
    const char *env = FUEKEY_DEV_GETENV("FUEKEY_SND_OGG_TEST");
    if (!env || !env[0]) return;
    if (strcmp(env, "all") == 0) {
        memset(out, 1, BMS_MAX_DEFS);
        return;
    }
    for (int id = 0; id < BMS_MAX_DEFS; id++)
        if (adpcm_test_id_listed(env, id)) out[id] = 1;
}

static int bank_load_full(SoundBank *bank, const BmsChart *chart,
                          char *err, size_t err_size)
{
    /* §29: BGM-only の定義は BGM 用ローダー（OGG は圧縮保持、
     * WAV はステレオ PCM）で読む。それ以外は従来どおり */
    unsigned char bgm_only[BMS_MAX_DEFS];
    snd_bgm_only_map(chart, bgm_only);
    /* 検証フック（§30）: FUEKEY_SND_OGG_TEST の対象も BGM 用
     * ローダーで読む（OGG ソースは形式3 で圧縮保持される） */
    unsigned char ogg_test[BMS_MAX_DEFS];
    snd_ogg_test_map(ogg_test);
    int ogg_hook = 0;
    for (int id = 0; id < BMS_MAX_DEFS; id++)
        if (ogg_test[id]) ogg_hook = 1;
    /* ロード進捗通知用: 定義済み ID の総数を先に数える */
    int total = 0;
    for (int id = 0; id < BMS_MAX_DEFS; id++)
        if (chart->wav_defined[id]) total++;
    int defined = 0;
    for (int id = 0; id < BMS_MAX_DEFS; id++) {
        if (!chart->wav_defined[id]) continue;
        defined++;
        char full[1200];
        snd_full_path(chart, id, full, sizeof(full));
        Sample s;
        memset(&s, 0, sizeof(s));
        int reason = BANK_FAIL_NONE;
        int loaded_ok = (bgm_only[id] || ogg_test[id])
            ? load_bgm_sample(full, &s, &reason)
            : load_one(full, &s, &reason);
        if (loaded_ok) {
            bank->samples[id] = s;
            bank->loaded[id] = 1;
            bank->loaded_count++;
            bank->total_bytes += sample_stored_bytes(&s);
            if (bank->total_bytes > BANK_LIMIT_BYTES) {
                if (err) snprintf(err, err_size,
                                  "decoded sounds exceed 64MB limit (id %d)", id);
                bank_free(bank);
                return 0;
            }
        } else {
            /* 定義ごとの失敗を、名前と理由付きでログに残す（実機では
             * FUEKEY.txt。「どの音がなぜ鳴らないか」を譜面単位で
             * 切り分けられるようにするのが目的。鳴らない定義は
             * mixer_play 側で無音として扱われる） */
            char idstr[3];
            wav_id_str(id, chart->base62, idstr);
            bank->fail_reason[id] = (unsigned char)reason;
            bank->failed_count++;
            SDL_Log("sound: bank: #WAV%s '%s' load failed: %s",
                    idstr, chart->wav_name[id], bank_fail_str(reason));
        }
        load_progress(defined, total);
    }
    /* ラウンドCO: 全件読み込み経路でも常駐量をカウンタへ反映する
     * （fps 行の res_snd がこの経路では 0 のままにならないように。
     * bank_free の統計行はストリーミング時のみなので影響しない） */
    bank->st_resident_bytes = bank->total_bytes;
    if (bank->st_resident_bytes > bank->st_peak_bytes)
        bank->st_peak_bytes = bank->st_resident_bytes;
    /* 検証フック（2026-11-25）: FUEKEY_SND_ADPCM_TEST にカンマ区切りの
     * #WAV ID（10 進）または "all" を指定すると、対象サンプルを
     * 読み込み直後に ADPCM ステレオ形式へ変換して格納する。
     * 未指定の通常実行には一切影響しない */
    {
        const char *env = FUEKEY_DEV_GETENV("FUEKEY_SND_ADPCM_TEST");
        if (env && env[0]) {
            int all = strcmp(env, "all") == 0;
            for (int id = 0; id < BMS_MAX_DEFS; id++) {
                if (!bank->loaded[id]) continue;
                if (all || adpcm_test_id_listed(env, id))
                    bank_adpcm_convert(bank, id);
            }
        }
    }
    /* QOA 製品化（§31）: キー音（BGM-only でない定義）を読み込み
     * 直後に QOA ステレオ形式へ変換して格納する。サイズガード
     * 付き（QOA 化で PCM 以上になる短いサンプルは PCM のまま）。
     * BGM-only は従来どおり（OGG ソースは形式3、WAV ソースは
     * 形式2/0）。無効化は FUEKEY_SND_QOA=0、ADPCM フック指定時
     * はそちらを優先して製品変換しない */
    if (snd_qoa_product_enabled()) {
        int n_conv = 0, n_kept = 0;
        size_t bytes_before = bank->total_bytes;
        for (int id = 0; id < BMS_MAX_DEFS; id++) {
            if (!bank->loaded[id] || bgm_only[id]) continue;
            Sample *s = &bank->samples[id];
            if (s->format != SAMPLE_FMT_PCM16_MONO &&
                s->format != SAMPLE_FMT_PCM16_STEREO) continue;
            if (bank_qoa_convert_impl(bank, id, 1, 0)) n_conv++;
            else n_kept++;
        }
        if (n_conv > 0 || n_kept > 0)
            SDL_Log("sound: qoa: keysounds stored as QOA: %d "
                    "converted, %d kept PCM (size guard), bank "
                    "%zu -> %zu bytes",
                    n_conv, n_kept, bytes_before, bank->total_bytes);
    }
    /* 検証フック（§31）: FUEKEY_SND_QOA_TEST も同じ流儀で、対象
     * サンプルを読み込み直後に QOA ステレオ形式へ変換する。
     * ADPCM フックと同時指定した場合は ADPCM が先に変換し、
     * QOA 変換は形式1 を対象外とするため ADPCM のまま残る。
     * 製品変換の後では、残った形式0/2（BGM-only の WAV や
     * サイズガードで残ったキー音）が対象になる */
    {
        const char *env = FUEKEY_DEV_GETENV("FUEKEY_SND_QOA_TEST");
        if (env && env[0]) {
            int all = strcmp(env, "all") == 0;
            int n = 0;
            for (int id = 0; id < BMS_MAX_DEFS; id++) {
                if (!bank->loaded[id]) continue;
                if (all || adpcm_test_id_listed(env, id))
                    if (bank_qoa_convert(bank, id)) n++;
            }
            if (n > 0)
                SDL_Log("sound: qoa-test: FUEKEY_SND_QOA_TEST active: "
                        "%d samples converted to QOA", n);
        }
    }
    if (ogg_hook) {
        int n3 = 0;
        size_t b3 = 0;
        for (int id = 0; id < BMS_MAX_DEFS; id++)
            if (bank->loaded[id] &&
                bank->samples[id].format == SAMPLE_FMT_OGG_VORBIS) {
                n3++;
                b3 += sample_stored_bytes(&bank->samples[id]);
            }
        SDL_Log("sound: ogg-test: FUEKEY_SND_OGG_TEST active: %d "
                "samples retained as OGG (%zu bytes), slots %d",
                n3, b3, ogg_voice_limit());
    }
    SDL_Log("sound: bank: sounds loaded %d/%d (%d failed)",
            bank->loaded_count, defined, bank->failed_count);
    return 1;
}

/* ラウンドCO: 演奏中の常駐量を fps 行から読むためのライブ参照。
 * 観測専用（カウンタを読むだけ）で、割り当て・回収の挙動は変えない */
static const SoundBank *g_snd_live;

double sound_live_resident_mb(void)
{
    return g_snd_live ? g_snd_live->st_resident_bytes / 1048576.0 : 0.0;
}

int bank_load(SoundBank *bank, const BmsChart *chart, char *err, size_t err_size)
{
    g_snd_live = bank;
    memset(bank, 0, sizeof(*bank));
    g_snd_stream_miss = 0;
    mixer_stats_reset();   /* ミキサー統計は曲単位で数える */
    /* ロード進捗通知用: 定義済み ID の総数を先に数える */
    int total = 0;
    for (int id = 0; id < BMS_MAX_DEFS; id++)
        if (chart->wav_defined[id]) total++;

    /* プローブ: デコードせずに各定義のデコード後バイト数を見積
     * もる。見積り総量が 64MB に収まれば従来経路（全件ロード、
     * 挙動不変）。超える場合だけ分割読み込みへ倒す。プローブ
     * 自体が失敗（メモリ確保失敗）したら見積りなしで従来経路へ
     * （従来どおり上限で失敗するのが正直な挙動）。
     * テスト/診断用に FUEKEY_SND_STREAM_FORCE=1 で分割読み込み
     * を強制できる。
     * ラウンドBF（本人の決定）: base62 譜面は見積り総量に関係
     * なく常時分割読み込みへ倒す。base62 でない譜面の振り分け
     * は従来どおり（見積り 64MB 超過か強制 env のみ）
     * ラウンドCU: 空きメモリに余裕を持って収まらない場合も
     * 分割読み込みへ倒す（下記の mem_tight 判定） */
    size_t *est = (size_t *)calloc(BMS_MAX_DEFS, sizeof(size_t));
    int *preason = (int *)calloc(BMS_MAX_DEFS, sizeof(int));
    const char *force_env = FUEKEY_DEV_GETENV("FUEKEY_SND_STREAM_FORCE");
    int force = force_env && force_env[0] && force_env[0] != '0';
    int streaming = 0;
    if (est && preason) {
        /* §29: 振り分け判定の見積りは全量ロード時の格納モデル
         * （BGM-only の OGG は圧縮保持、ステレオ WAV はステレオ
         * PCM）で数える。est[] は streaming 側の常駐推定用で、
         * §38 からはロード後の実格納量（キー音は QOA 量、BGM-only
         * はチャンネル数分の PCM 量）で数える */
        unsigned char bgm_only[BMS_MAX_DEFS];
        snd_bgm_only_map(chart, bgm_only);
        /* 検証フック（§30）: FUEKEY_SND_OGG_TEST の対象も全量
         * ロード時の格納モデル（OGG は圧縮保持）で見積もる */
        unsigned char ogg_test[BMS_MAX_DEFS];
        snd_ogg_test_map(ogg_test);
        Uint32 t0 = SDL_GetTicks();
        size_t est_total = 0;
        int est_capped = 0;
        int done = 0;
        for (int id = 0; id < BMS_MAX_DEFS; id++) {
            if (!chart->wav_defined[id]) continue;
            done++;
            char full[1200];
            snd_full_path(chart, id, full, sizeof(full));
            ProbeInfo info;
            memset(&info, 0, sizeof(info));
            int reason = BANK_FAIL_NONE;
            if (probe_one_ex(full, &info, &reason)) {
                est[id] = probe_stream_est_bytes(&info, bgm_only[id]);
                if (!est_capped) {
                    est_total += probe_full_model_bytes(
                        &info, bgm_only[id] || ogg_test[id]);
                    if (est_total > BANK_LIMIT_BYTES) {
                        est_total = BANK_LIMIT_BYTES + 1;   /* 飽和 */
                        est_capped = 1;
                    }
                }
            } else {
                preason[id] = reason;
            }
            load_progress(done, total);
        }
        SDL_Log("sound: bank: probe: estimated stored %s%.1f MB "
                "(%d sounds, %u ms)",
                est_capped ? ">= " : "",
                est_total / 1048576.0, total,
                (unsigned)(SDL_GetTicks() - t0));
        /* ラウンドCU: 空きメモリ基準の判定も加える。見積りが
         * 64MB 以下でも、その時点の空き（MemAvailable）に
         * 18MB の余裕を残して収まらなければ分割読み込みにする。
         * 実機で推定 54.4MB のバンクを残留 RSS 48MB のプロセスが
         * 全件読み込みして OOM キルされた事故（debut 初回ロード）
         * の対策。/proc が読めない環境（VM 等）では従来判定のみ */
        long avail_kb = -1;
        {
            FILE *mf = fopen("/proc/meminfo", "r");
            if (mf) {
                char ml[256];
                while (fgets(ml, sizeof(ml), mf)) {
                    long v;
                    if (sscanf(ml, "MemAvailable: %ld kB", &v) == 1) {
                        avail_kb = v;
                        break;
                    }
                }
                fclose(mf);
            }
        }
        int mem_tight = 0;
        if (avail_kb > 0) {
            double avail_b = (double)avail_kb * 1024.0;
            double margin = 18.0 * 1048576.0;
            mem_tight = (double)est_total > avail_b - margin;
            if (mem_tight)
                SDL_Log("sound: bank: estimate %.1f MB does not fit "
                        "in available %.1f MB (margin %.0f MB) -> "
                        "windowed streaming",
                        est_total / 1048576.0, avail_b / 1048576.0,
                        margin / 1048576.0);
        }
        /* 絶対量の上限（§32）: 推定総量が 25MB 超なら空きに
         * 関わらず streaming に倒す */
        int over_cap = est_total > BANK_FULLLOAD_CAP_BYTES;
        if (over_cap)
            SDL_Log("sound: bank: estimate %.1f MB exceeds full-load "
                    "cap %.0f MB -> windowed streaming (absolute cap)",
                    est_total / 1048576.0,
                    (double)BANK_FULLLOAD_CAP_BYTES / 1048576.0);
        streaming = force || chart->base62 || mem_tight || over_cap ||
                    est_total > BANK_LIMIT_BYTES;
        if (streaming &&
            !bank_load_streaming(bank, chart, est, preason)) {
            /* 使用時刻テーブルの確保失敗のみ。副作用はない
             * （bank_load_streaming のコメント参照）ので、そのまま
             * 従来経路へ倒す */
            SDL_Log("sound: stream: setup failed, falling back to "
                    "full load");
            streaming = 0;
        }
    } else if (force) {
        SDL_Log("sound: bank: probe unavailable, forced streaming "
                "ignored");
    }
    free(est);
    free(preason);
    if (streaming) return 1;
    return bank_load_full(bank, chart, err, err_size);
}

void bank_free(SoundBank *bank)
{
    if (g_snd_live == bank) g_snd_live = NULL;
    if (bank->streaming) {
        /* ワーカーは必ず join してからリソースを解放する
         * （デコード中の PCM が st_staged へ渡る競合を避ける。
         * BGA の bank_free と同じ規律） */
        snd_worker_stop(bank);
        SDL_Log("sound: stream stats: promoted %d, evicted %d, "
                "peak resident %.1f MB, final %.1f MB, miss %ld, "
                "decode_failed %d",
                bank->st_promoted, bank->st_evicted,
                bank->st_peak_bytes / 1048576.0,
                bank->st_resident_bytes / 1048576.0,
                g_snd_stream_miss, bank->st_decode_failed);
    }
    if (g_ogg_acquires > 0 || g_ogg_drops > 0)
        SDL_Log("sound: ogg voices: acquires %ld, steals %ld, "
                "drops %ld (slots %d)",
                g_ogg_acquires, g_ogg_steals, g_ogg_drops,
                ogg_voice_limit());
    if (g_stats.peak_voices > 0)
        SDL_Log("sound: mixer stats: peak_voices %llu, "
                "voice_steals %llu, retrigger_stops %llu",
                (unsigned long long)g_stats.peak_voices,
                (unsigned long long)g_stats.voice_steals,
                (unsigned long long)g_stats.retrigger_stops);
    SDL_Log("sound: output stats: callbacks %llu, cb_frames %llu, "
            "mix_frames %llu, peak_in %.4f, peak_out %.4f",
            (unsigned long long)g_cb_calls,
            (unsigned long long)g_cb_frames,
            (unsigned long long)g_stats.total_samples,
            g_stats.peak_in, g_stats.peak_out);
    /* ラウンドZ: PCM を解放する前に全ボイスを止める。Voice.pcm は
     * このバンクのサンプルを指しており、OSS/ALSA のライタースレッド
     * や SDL オーディオコールバックが mixer_render から並行して
     * 読んでいる。ボイスを止めずに解放すると、ライター側が解放済み
     * （mmap 済みならアンマップ済み）の PCM を読んで落ちる。
     * 実機の検証モードはリザルト画面を省くため、曲終了直後（まだ
     * ボイスが鳴っている状態）で bank_free に到達し、実際に
     * Segmentation fault になった。通常プレイはリザルト表示の
     * 数秒間にボイスが鳴り終わるため表面化しなかった。
     * mixer_stop_all は voice_lock（ライター側は mixer_render の
     * 前後で同じロックを取る）で進行中の描画を待ってから全ボイスを
     * 止めるので、以降の描画は PCM に触れない */
    mixer_stop_all();
    for (int id = 0; id < BMS_MAX_DEFS; id++) {
        free(bank->samples[id].pcm);
        bank->samples[id].pcm = NULL;
        bank->samples[id].format = SAMPLE_FMT_PCM16_MONO;
        /* 分割読み込み: 未昇格（READY）の PCM も解放する。
         * ワーカーは上で join 済みなので競合しない */
        free(bank->st_staged[id].pcm);
        bank->st_staged[id].pcm = NULL;
        bank->st_staged[id].frames = 0;
        bank->st_staged[id].format = SAMPLE_FMT_PCM16_MONO;
        bank->st_state[id] = SND_ST_NONE;
        bank->loaded[id] = 0;
        bank->fail_reason[id] = BANK_FAIL_NONE;
    }
    free(bank->st_use_times);
    bank->st_use_times = NULL;
    bank->st_use_total = 0;
    bank->streaming = 0;
    bank->st_chart = NULL;
    bank->st_resident_bytes = 0;
    bank->st_peak_bytes = 0;
    bank->st_promoted = 0;
    bank->st_evicted = 0;
    bank->st_decode_failed = 0;
    bank->st_full_valid = 0;
    bank->total_bytes = 0;
    bank->loaded_count = 0;
    bank->failed_count = 0;
}

/* ------------------------------------------------------------------ */
/* 次曲プリロード（契約は sound.h の bank_load_preload 参照）          */
/*                                                                     */
/* bank_load をそのまま使うと、演奏中セッションに対して次の副作用が  */
/* あるため専用経路にする:                                             */
/*   - g_snd_live をプリロード側バンクへ付け替える（fps 行の常駐量   */
/*     が次曲側を指し、bank_free で NULL に戻ってしまう）             */
/*   - mixer_stats_reset と g_snd_stream_miss リセットで演奏中曲の    */
/*     統計が消える                                                    */
/*   - load_progress が演奏中セッションのロード進捗記録へ書く         */
/*   - 分割読み込み判定になるとワーカースレッドが起動し、初期         */
/*     ウィンドウ分しか温まらないうえ、破棄時の bank_free が          */
/*     mixer_stop_all で演奏中のボイスを全て止めてしまう              */
/*   - 全量ロード経路は QOA ディスクキャッシュを読まない・書かない    */
/*     ため、次曲が分割読み込みの場合に一番効くキャッシュ温めに       */
/*     ならない                                                        */
/* そこで、分割読み込みの1ファイル処理（snd_load_sync / ワーカーと   */
/* 同じ手順）を全定義について呼び出しスレッドで回し、サンプルは      */
/* 1件ずつ即解放する。触る共有状態は QOA ディスクキャッシュ           */
/* （一時名＋rename で原子的に置き換わり、演奏中ワーカーと同時に     */
/* 書いても読み手は壊れたファイルを見ない）と pathutil の解決         */
/* キャッシュ（内部ロックあり）だけで、どちらも既にワーカーと         */
/* メインの並行利用が前提になっている。                              */
/* ------------------------------------------------------------------ */

/* プリロード中断フラグ（bank_preload_cancel が任意スレッド
 * から立てる。ファイル単位で確認する） */
static volatile int g_preload_cancel;

void bank_preload_cancel(void)
{
    g_preload_cancel = 1;
}

int bank_preload_cancelled(void)
{
    return g_preload_cancel;
}

int bank_load_preload(const BmsChart *chart, int *defined_out,
                      int *failed_out)
{
    if (defined_out) *defined_out = 0;
    if (failed_out) *failed_out = 0;
    if (!chart) return -1;
    g_preload_cancel = 0;

    int defined = 0, warmed = 0, failed = 0;
    for (int id = 0; id < BMS_MAX_DEFS; id++) {
        if (g_preload_cancel) break;
        if (!chart->wav_defined[id]) continue;
        defined++;
        char full[1200];
        snd_full_path(chart, id, full, sizeof(full));
        Sample s;
        memset(&s, 0, sizeof(s));
        int reason = BANK_FAIL_NONE;
        /* §42: QOA ディスクキャッシュがあればデコードごと省く
         * （キャッシュファイル自体のページキャッシュも温まる） */
        char actual[1200];
        int have_actual = 0, cache_hit = 0;
        if (snd_qoa_product_enabled() && snd_qoacache_enabled()) {
            have_actual = snd_resolve_actual(full, actual, sizeof(actual));
            if (have_actual) cache_hit = snd_qoacache_read(actual, &s);
        }
        if (!cache_hit && !load_one_stream(full, &s, &reason)) {
            failed++;
            continue;   /* 個別失敗は bank_load と同じく致命傷にしない */
        }
        if (!cache_hit) {
            /* 分割読み込み経路と同じく BGM-only も含めて QOA 化し、
             * 結果をディスクキャッシュへ書く（次曲ロード時の
             * デコード＋エンコードを省くのが狙い） */
            if (snd_qoa_product_enabled())
                sample_make_qoa(&s, 1);
            if (have_actual) snd_qoacache_write(actual, &s);
        }
        free(s.pcm);
        warmed++;
    }
    if (defined_out) *defined_out = defined;
    if (failed_out) *failed_out = failed;
    return warmed;
}
