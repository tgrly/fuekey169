/*
 * bga.h - BGA（土台/レイヤー/ミスレイヤー）表示（FUEKEY169 移植版）
 *
 * Miyoo版 bga.c/h（約4.6k行）からの移植にあたっての切り分け
 * （フェーズ1仕上げ、2026-12-06。詳細は src/render/NOTES.md）:
 *
 *   持ち込んだ中核:
 *     - bga_state_at(): 譜面位置＋最後の POOR 位置から表示状態を
 *       再計算する純粋関数（Miyoo版からロジックをそのまま移植）
 *     - #BMP 定義の一括デコード（BMP は SDL ローダー、PNG 等は
 *       stb_image。拡張子違いに備えた相互フォールバック、失敗は
 *       読み飛ばして継続＝BGA が無くても演奏できる割り切り）
 *     - 透過仕様: 土台は不透明（黒は黒）、レイヤー/ミスは PNG の
 *       α チャンネル / BMP の黒 (0,0,0) 透過
 *     - 描画順「黒背景 → 土台 → レイヤー → ミス」と、アスペクト
 *       維持フィット矩形（bga_fit_rect、Miyoo版と同式）
 *
 *   切り離した Miyoo 固有部:
 *     - 512x512 上限 → 1920 へ（BGA_MAX_DIM）。保持形式は RGB565 /
 *       ARGB1555 ではなく RGBA32（RGB888+α）に統一
 *     - 分割読み込み（先読みウィンドウ＋ワーカー＋帯転送）、fitted
 *       テクスチャ LRU、合成キャッシュ、moviecache オーバーライド、
 *       malloc_trim 等のメモリ逼迫対策一式（128MB 機前提のため。
 *       macOS では全量デコード＋遅延テクスチャ化で足りる）
 *     - fbdev 固有部は元々 bga 側には無い（SDL 標準 API のみ）
 *
 *   動画（movie.c）の扱い（本フェーズの範囲）:
 *     動画は 2026-12-06 に再生統合した: src/render/movie.c で
 *     デコードし（MPEG-1 = pl_mpeg、H.264 mp4 = macOS の
 *     AVFoundation、アップスケール済みキャッシュ優先）、フレーム
 *     を surf に保持して静止画と同じ経路で描く。デコーダを開け
 *     なかった動画は検出・登録のみ（黒のまま）。
 */

#ifndef F169_BGA_H
#define F169_BGA_H

#include <SDL.h>
#include <stddef.h>
#include "bms.h"

struct Movie; /* movie.h のデコーダ（不透明ポインタで保持） */

#define BGA_MAX_DIM            1920   /* 1辺の上限 (px)。超える画像は
                                         アスペクト維持で縮小して保持 */
#define BGA_BANK_LIMIT_BYTES   (256u * 1024u * 1024u) /* デコード済み
                                         RGBA 合計の上限。超えた分は
                                         読み飛ばしてログに出す */
#define BGA_MISS_SHOW_MS       250.0  /* ミスレイヤー表示時間（Miyoo版と同値） */

typedef struct {
    SDL_Surface *surf;      /* RGBA32 に統一済み（縮小後の寸法）。
                               α はデコード結果のまま（土台の不透明化と
                               BMP 黒抜きはテクスチャ生成時に行う） */
    int w, h;               /* 保持寸法（縮小後） */
    int src_w, src_h;       /* 元画像の寸法 */
    int from_bmp;           /* BMP 形式か（黒透過の対象判定） */
    int alpha_opaque;       /* 全ピクセルの α が 255 か */
    int is_movie;           /* 動画定義 */
    int is_live;            /* 生成映像のライブ注入画像（静止画扱い。
                               surf は bga_genbga_apply_frame で
                               外部生成フレームに差し替わる） */
    /* 静止画のアップスケール済みキャッシュ使用（動画でないときのみ。
     * キャッシュの PNG を読んだ場合は upscaled=1 で、実際に読んだ
     * ファイルが upscaled_path に入る。原素材のときは両方とも 0/NULL） */
    int   upscaled;
    char *upscaled_path;
    /* 動画の再生状態（is_movie のときのみ使う）。surf には最新
     * フレームが RGBA32 で入り、w/h は動画の寸法になる */
    struct Movie *movie;    /* デコーダ。開けなければ NULL（黒のまま） */
    char *movie_path;       /* 実際に開いたファイル（キャッシュ優先の結果） */
    int   movie_upscaled;   /* アップスケール済みキャッシュを使ったか */
    double movie_presented_ms; /* 最後に提示したフレームの動画内時刻 */
    long   movie_frames;    /* 提示した distinct フレーム数 */
    SDL_Texture *tex;       /* 不透明版テクスチャ（遅延生成） */
    SDL_Texture *tex_key;   /* 透過版テクスチャ（遅延生成。
                               PNG では tex と共有する場合がある） */
    int tex_key_ready;
    int tex_key_shared;     /* tex_key が tex と同一ポインタか */
    int tex_dirty;          /* is_live: surf 更新済みでテクスチャへの
                               転送待ち（描画スレッドで UpdateTexture） */
} BgaImage;

typedef struct {
    BgaImage      images[BMS_MAX_DEFS];
    unsigned char loaded[BMS_MAX_DEFS];
    size_t        total_bytes;   /* デコード済み RGBA バイト数の合計 */
    int           loaded_count;  /* loaded[] が立った数（動画・生成映像含む） */
    int           movie_count;   /* 動画として検出・登録した数 */
} BgaBank;

/* #BMP 定義を全て処理する。静止画はデコード（アップスケール済み
 * キャッシュの PNG があればそちらを優先し、読めなければ原素材へ
 * フォールバック）、動画はデコーダを開く（フレームデコードは
 * 描画時に遅延）。個別の失敗は読み飛ばしてログに出し、常時成功
 * (1) を返す */
int  bga_bank_load(BgaBank *bank, const BmsChart *chart);
/* play_movie=0（config の play_movie OFF）では動画定義の
 * デコーダを開かず、loaded のまま黒表示にする（静止画 BGA と
 * 生成映像は影響しない。土台が動画の譜面は「土台 BGA あり」
 * のままなので生成映像へは置き換わらない）。それ以外は
 * bga_bank_load と同じ */
int  bga_bank_load_ex(BgaBank *bank, const BmsChart *chart,
                      int play_movie);
void bga_bank_free(BgaBank *bank);

/* 読み込めた土台 BGA イベントが1つでもあるか（bank 走査。
 * playview_square_bga_layout の走査と同じく、土台イベントの
 * 参照先が loaded かだけを見る。デコーダを開けなかった動画も
 * bga_bank_load が loaded にするため「ある」扱いになる） */
int  bga_has_loaded_base(const BgaBank *bank, const BmsChart *chart);

/* 生成映像をリアルタイム描画の「疑似・土台 BGA」として注入
 * する（2026-12-19、config の gen_bga。事前生成 mp4 方式から
 * 変更）。bga_bank_load の直後に呼ぶ前提で、条件を満たせば
 * 未使用 ID（!bmp_defined && !loaded、1 以上）へ w×h の黒
 * サーフェス（is_live=1、is_movie=0）を作って登録し、
 * chart->bga の先頭へ {time_ms=0, kind=BMS_BGA_BASE, bmp=id}
 * を挿入する。フレームは bga_genbga_apply_frame で差し替える。
 * あわせて既存の土台イベントのうち bank->loaded でないもの
 * （#BMP 未定義・素材未ロード）は chart->bga から除去する。
 * 時刻 0 の注入イベントより後の未ロード土台イベントが生成
 * 映像を黒で上書きするのを防ぐため（YU-RA-GI のように
 * #BMP 定義が無いのに土台イベントだけ多数ある譜面）。
 * レイヤー/ミスイベントは触らない。
 * 注入しない条件: w/h が不正（0 以下・BGA_MAX_DIM 超）／
 * 読み込めた土台 BGA がある／未使用 ID が無い／確保失敗。
 * 注入しない場合は bank/chart とも無変更。戻り値は注入した
 * ID、注入しなければ -1。判定・スコア・リワインドには影響
 * しない。9/10/14keys でも注入してよい（16:9 枠に 1:1 が
 * レターボックス表示される） */
int  bga_inject_genbga_live(BgaBank *bank, BmsChart *chart,
                            int w, int h);

/* ライブ注入画像（is_live）へ外部生成フレーム（RGBA32、
 * 1 行 pitch バイト）をコピーし、tex_dirty を立てる。
 * テクスチャは破棄・再作成せず、次回描画時に描画スレッドで
 * SDL_UpdateTexture する（毎フレームの再確保がカクつき要因
 * だったため。2026-12-19）。
 * rgba が NULL、pitch < w*4、注入画像と寸法が一致しない、
 * ライブ画像が無い場合は何もしない。surf/tex を触るため
 * 描画スレッド（メインスレッド）からのみ呼ぶこと */
void bga_genbga_apply_frame(BgaBank *bank, const unsigned char *rgba,
                            int w, int h, int pitch);

/* ライブ注入を取り消す（生成・描画の失敗時のフォールバック）。
 * 注入画像と注入土台イベントを除去し、従来表示（土台BGA
 * 無し）へ戻す。注入時に除去した未ロード土台イベントは
 * 復元しない（未ロード画像は黒表示になるだけのため）。
 * surf/tex を触るため描画スレッド（メインスレッド）からのみ
 * 呼ぶこと。除去したら 1、注入が無ければ 0 */
int  bga_remove_genbga_live(BgaBank *bank, BmsChart *chart);

/* ファイル1枚をデコードする（縮小ルールはバンクと共通、上限管理は
 * 含まない）。成功で 1。生成したサーフェスは bga_image_free で解放 */
int  bga_decode_file(const char *path, BgaImage *img);
void bga_image_free(BgaImage *img);

/* 画像のピクセルを RGBA 成分で返す（テスト/検証用）。範囲外は全て 0 */
void bga_image_pixel(const BgaImage *img, int x, int y,
                     int *r, int *g, int *b, int *a);

/* 動画拡張子かどうか（検出用に公開） */
int  bga_path_is_movie(const char *path);

/* ---- BGA 状態（純粋関数。Miyoo版からロジックをそのまま移植） ---- */

typedef struct {
    int base_bmp;         /* 現在の土台 #BMP ID。無ければ -1 */
    int layer_bmp;        /* 現在のレイヤー #BMP ID。無ければ -1 */
    int miss_bmp;         /* 設定されているミス #BMP ID。無ければ -1 */
    int miss_visible;     /* ミスレイヤーを今表示すべきか */
    double base_since_ms; /* 現在の土台イベントの発生位置。無ければ負値 */
    double layer_since_ms;/* 同・レイヤー版 */
    double miss_since_ms; /* 同・ミス版 */
    double pos_ms;        /* 状態を求めた譜面位置そのもの（動画の
                             相対時刻 = pos_ms - *_since_ms の計算用） */
} BgaState;

/* pos_ms 時点の BGA 状態を求める。last_poor_ms は「最後に POOR が
 * 確定した譜面位置」で、無ければ負値を渡す。ミス画像が設定済みで
 * POOR 確定から BGA_MISS_SHOW_MS 未満の間だけ miss_visible が立つ */
void bga_state_at(const BmsChart *chart, double pos_ms, double last_poor_ms,
                  BgaState *out);

/* area 矩形に「黒背景 → 土台 → レイヤー → ミスレイヤー」の順で描く。
 * 各画像はアスペクト維持で area にフィットさせる（余白は黒）。
 * 動画 ID は state の時刻でフレームを更新してから静止画と同じ
 * 経路で描く。テクスチャは bank 内に遅延生成でキャッシュする
 * （生成に使ったレンダラでのみ有効。動画はフレームが進むたびに
 * 作り直す） */
void bga_render(SDL_Renderer *ren, BgaBank *bank, const BgaState *state,
                const SDL_Rect *area);

/* 現在の土台/レイヤーが動画定義か（描画側の判定用） */
int bga_base_is_movie(const BgaBank *bank, const BgaState *state);
int bga_layer_is_movie(const BgaBank *bank, const BgaState *state);

#endif /* F169_BGA_H */
