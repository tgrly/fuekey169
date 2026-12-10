/*
 * bms.h - BMS パーサー（設計メモ §4）
 *
 * 対応範囲（2000年代 BMS / SP 5keys 前提）:
 *   ヘッダ: #PLAYER #GENRE #TITLE #ARTIST #BPM #PLAYLEVEL #RANK #TOTAL
 *           #VOLWAV #WAVxx #BMPxx #LNTYPE #LNOBJ #STOPxx #BPMxx
 *   62進数定義（ラウンドBE）: 定義 ID やオブジェクトデータに小文字が
 *           現れる譜面は base62 譜面と判定し、全 ID を base62 で解釈
 *           する（検出条件は bms.c の line_suggests_base62 参照）。
 *           判定されなければ従来どおり base36（大小同一視）で解釈する
 *   チャンネル: 01 BGM / 02 小節長 / 03 BPM変更(16進) / 08 拡張BPM /
 *           09 STOP / 04 BGA / 07 レイヤー / 0A ミスレイヤー /
 *           11-15 鍵盤 / 16 スクラッチ / 51-56 ロングノート /
 *           31-36 1P不可視オブジェクト（表示・判定せず音だけ鳴らす。
 *           BGM イベントとして取り込む。ラウンドAJ）
 *   FUEKEY169 フェーズ1で追加: 7keys 増分鍵 18/19（通常）、
 *           58/59（LN）、38/39（不可視）。詳細はファイル末尾ではなく
 *           src/core/NOTES.md と bms.c の channel_lane() を参照
 *   FUEKEY169 フェーズ3先行で追加: 9keys（PMS、ポップンミュージック系
 *           9ボタン譜面。本人決定 2026-12-06、design.md §9-5）。
 *           チャンネル解釈は通常の BMS と異なる「別モード」として扱う:
 *             - Standard 形式: K1-K5 = 11-15、K6-K9 = 22-25
 *               （LN は 51-55 / 62-65、不可視は 31-35 / 42-45）
 *             - BME-type 形式: K1-K5 = 11-15、K6=18 K7=19 K8=16 K9=17
 *               （LN は 58/59/56/57、不可視は 38/39/36/37）
 *           判定は「拡張子 .pms」または「Standard の K6-K9 チャンネルを
 *           使い、かつ DP（#PLAYER 3 / 他の 2P チャンネル）の兆候が無い」
 *           こと。両形式が混在する譜面は Standard を優先し、BME-type 側
 *           のオブジェクトは落とす（beatoraja の挙動に倣う）。
 *           根拠の出典は phase3-log.md に記録した
 *   FUEKEY169 フェーズ3で追加: DP（10/14keys）。2P 側チャンネル
 *           21-26/28/29（通常）、61-66/68/69（LN）、41-46/48/49
 *           （不可視）を BMS_LANE_2P_* へ取り込む。判定は #PLAYER 3
 *           または PMS と重ならない 2P 専用チャンネルの使用。
 *           PMS 判定（Standard の 22-25 系のみ使用等）が優先される
 *   値 00 は全チャンネル共通で「空スロット（イベントなし）」として
 *   読み捨てる。BGA 系チャンネルでも例外にしない: 実在譜面 YU-RA-GI
 *   では 00 がフレーム間のグリッド空きマスとして大量に使われており、
 *   消去として扱うと実機で BGA が激しく点滅するため（bms.c の該当
 *   コメント参照）。BGA 画像は次のイベントまで表示が持続する。
 *   ロングノート: LNTYPE 1 / 2 両対応、#LNOBJ 形式も対応。
 *
 * パース時に BPM 変更・STOP・小節長変更を織り込み、全ノート/イベントの
 * 絶対時刻（ms, double）をテーブル化する。再生側はテーブル参照のみ。
 *
 * 同一 (小節, チャンネル) のチャンネル文が複数行ある場合の扱い:
 *   - イベント系チャンネル（01 BGM / 03・08 BPM / 09 STOP / BGA /
 *     ノート / LN）は、全行のイベントを統合（union）する。原仕様の
 *     解説でも BGM チャンネルは「複数行を指定できる」とされており、
 *     実在譜面 YU-RA-GI では ch01 が小節あたり 2〜3 行で別レイヤー
 *     （ドラム隊と 808/ブレイク等）を重ねている。後勝ちで先行行を
 *     捨てると BGM の大半（この譜面では 510 件中 382 件）が欠落
 *     するため、行は捨てない。同一分数位置に複数イベントが重なっ
 *     た場合はファイル内の行順（seq）で処理し、BPM は後の行が勝つ。
 *   - 小節長チャンネル 02 とヘッダ文は従来どおり後勝ち（BMS
 *     command memo に記された一般的な実装挙動に合わせる）。
 *
 * 注意（文字コード）: BMS ファイルは Shift_JIS のことが多い。本モジュールは
 * テキストを「バイト列のまま」保持し、パースが化けないことを優先する。
 * UTF-8 への表示用変換は Phase 5 で行う。
 *
 * 同一分数位置でのイベント処理順（本実装の定義）:
 *   1. その位置までの時刻を旧 BPM で進める
 *   2. ノート/BGA イベントの時刻を確定する（STOP より前に置く）
 *   3. BPM 変更を適用する
 *   4. STOP を、変更後の BPM で換算して時刻を進める
 */

#ifndef BMS_H
#define BMS_H

#include <stddef.h>

#define BMS_MAX_DEFS 3844          /* base62 の2桁 ID 空間 (00..zz)。
                                       base36 譜面でも同じ表を使う（ID は
                                       1295 以下に収まる） */
#define BMS_NAME_LEN 128
#define BMS_TEXT_LEN 256

/* レーン番号（Miyoo版 main.c の LANE_* と同一順序を基礎とする）
 *
 * FUEKEY169 フェーズ1の 7keys 一般化（design.md §3.1）:
 *   - 5keys の既存値 0..5 は一切変えない（後方互換。5keys 譜面の
 *     パース結果・判定・保存データが Miyoo版と一致する）
 *   - 7keys の増分鍵は末尾に足す: 黒3 (ch 18/58/38) = 6、白4 (ch 19/59/39) = 7
 *   - BMS_LANE_COUNT は「SP の最大レーン数」。フェーズ1で 8（7keys+
 *     スクラッチ）、フェーズ3先行で 9（PMS の 9 レーン）に拡張した。
 *     実際に使うレーン数は BmsChart.lane_count（5keys=6 / 7keys=8 /
 *     PMS=9）で運用する
 *   - PMS のレーンは beat 系と排他（1つの譜面が両モードになることは
 *     無い）ため、同じ 0..8 を表示順 K1..K9 として再利用する
 *     （BMS_PMS_LANE_*。レーンの意味は key_mode で切り替えて解釈する）
 *   - DP（10/14keys、フェーズ3で実装）: 2P 側は BMS_LANE_2P_OFFSET
 *     以降に、1P と同じ相対配置（白1/黒1/白2/黒2/白3/ｽｸﾗｯﾁ/黒3/白4）
 *     で置く。judge/player の固定配列は BMS_LANE_COUNT_MAX で確保する */
enum {
    BMS_LANE_WHITE1 = 0,
    BMS_LANE_BLACK1,
    BMS_LANE_WHITE2,
    BMS_LANE_BLACK2,
    BMS_LANE_WHITE3,
    BMS_LANE_SCRATCH,
    BMS_LANE_BLACK3,        /* 7keys 増分（ch 18） */
    BMS_LANE_WHITE4,        /* 7keys 増分（ch 19） */
    BMS_LANE_COUNT = 9      /* SP 最大（PMS 9レーン。beat 系は 8 まで） */
};

#define BMS_LANE_2P_OFFSET 9    /* DP: 2P側レーンの開始 */
#define BMS_LANE_COUNT_MAX 18   /* 全モード最大: 1P 9 + 2P 9 */

/* DP（10/14keys）の 2P 側レーン: 1P と同じ相対配置を OFFSET 分ずらす。
 * チャンネル対応は 21-26/28/29（通常）、61-66/68/69（LN）、
 * 41-46/48/49（不可視） */
enum {
    BMS_LANE_2P_WHITE1 = BMS_LANE_2P_OFFSET + BMS_LANE_WHITE1,
    BMS_LANE_2P_BLACK1 = BMS_LANE_2P_OFFSET + BMS_LANE_BLACK1,
    BMS_LANE_2P_WHITE2 = BMS_LANE_2P_OFFSET + BMS_LANE_WHITE2,
    BMS_LANE_2P_BLACK2 = BMS_LANE_2P_OFFSET + BMS_LANE_BLACK2,
    BMS_LANE_2P_WHITE3 = BMS_LANE_2P_OFFSET + BMS_LANE_WHITE3,
    BMS_LANE_2P_SCRATCH = BMS_LANE_2P_OFFSET + BMS_LANE_SCRATCH,
    BMS_LANE_2P_BLACK3 = BMS_LANE_2P_OFFSET + BMS_LANE_BLACK3,
    BMS_LANE_2P_WHITE4 = BMS_LANE_2P_OFFSET + BMS_LANE_WHITE4
};

/* PMS（9keys）のレーン番号: 表示順 K1..K9（左白/左黄/左緑/左青/赤/
 * 右青/右緑/右黄/右白）。key_mode == 9 の譜面でのみ有効で、beat 系の
 * BMS_LANE_* とは値が重なってよい（モード排他） */
enum {
    BMS_PMS_LANE_K1 = 0,    /* 左白 */
    BMS_PMS_LANE_K2,        /* 左黄 */
    BMS_PMS_LANE_K3,        /* 左緑 */
    BMS_PMS_LANE_K4,        /* 左青 */
    BMS_PMS_LANE_K5,        /* 赤（中央） */
    BMS_PMS_LANE_K6,        /* 右青 */
    BMS_PMS_LANE_K7,        /* 右緑 */
    BMS_PMS_LANE_K8,        /* 右黄 */
    BMS_PMS_LANE_K9,        /* 右白 */
    BMS_PMS_LANE_COUNT = 9
};

/* PMS の形式（BmsChart.pms_variant） */
enum {
    BMS_PMS_NONE = 0,       /* PMS ではない（beat 系） */
    BMS_PMS_STANDARD,       /* K6-K9 が 22-25 系（2P 上段流用） */
    BMS_PMS_BME             /* K6-K9 が 18/19/16/17（BME 型） */
};

/* BGA イベント種別 */
enum {
    BMS_BGA_BASE = 0,   /* チャンネル 04 */
    BMS_BGA_LAYER,      /* チャンネル 07 */
    BMS_BGA_MISS        /* チャンネル 0A */
};

typedef struct {
    double time_ms;     /* ノート開始時刻（絶対, ms） */
    double end_ms;      /* LN 終端時刻。通常ノートでは time_ms と同値 */
    int    lane;        /* BMS_LANE_* */
    int    wav;         /* #WAV の ID (base36 値) */
    int    is_ln;
    /* bmson のスライス再生用（BMS では常に 0 / 0）。bmson では音声
     * ファイルはチャンネル先頭ノートを起点とする連続ステムで、各
     * ノートはそのスライスを鳴らす: wav_offset_ms はファイル内での
     * スライス開始位置（= ノート時刻 − チャンネル先頭ノート時刻）。
     * cont は bmson の継続フラグ c: 1 のノートは音を再スタート
     * させない（再生中ならそのまま、止まっていればスライス位置
     * から開始する）。根拠: bmson 仕様のスライス再生（2026-12-06） */
    double wav_offset_ms;
    int    cont;
    /* スライスの終了位置（ファイル内 ms）。同じチャンネルの次の
     * エントリの開始位置で、再生はここで打ち切られる（2026-12-07
     * 本人指示: 他の BMS プレイヤーの仕様に則り、キー音は叩いた
     * ノートの区間だけ鳴らす。ミスしたノートの区間は、前のスライス
     * が既に境界で終わっているため自動的に無音になる）。0 は
     * 「ファイル末尾まで」（BMS では常に 0 で従来どおり） */
    double wav_end_ms;
} BmsNote;

typedef struct {
    double time_ms;
    int    wav;         /* #WAV の ID */
    double wav_offset_ms;   /* BmsNote と同じ（BMS では 0） */
    int    cont;            /* BmsNote と同じ（BMS では 0） */
    double wav_end_ms;      /* BmsNote と同じ（BMS では 0） */
} BmsBgmEvent;

/* 不可視オブジェクト（ch 31-36）のキー音。表示も判定もしない。
 * その位置・レーンを実際に叩いたときだけ鳴る（ラウンドCU で
 * 本人が仕様を確定。従来は BGM として自動再生していた） */
typedef struct {
    double time_ms;
    int    lane;        /* BMS_LANE_* */
    int    wav;         /* #WAV の ID */
} BmsGhost;

typedef struct {
    double time_ms;
    int    kind;        /* BMS_BGA_* */
    int    bmp;         /* #BMP の ID（1 以上。00 はパーサーが読み捨てる
                           ため、bmp=0 のイベントは生成されない） */
    int    seq;         /* ファイル内の出現順（同時刻・同種別のイベントの
                           並びを安定させるための連番。後に現れたものが
                           「現在の画像」として勝つ） */
} BmsBgaEvent;

/* テンポ区間（BPM 変更点）。time_ms 以降は bpm が有効 */
typedef struct {
    double time_ms;
    double bpm;
} BmsTempoSeg;

typedef struct {
    /* ヘッダ（文字列はバイト列のまま保持。Shift_JIS の可能性あり） */
    int    player;
    char   genre[BMS_TEXT_LEN];
    char   title[BMS_TEXT_LEN];
    char   artist[BMS_TEXT_LEN];
    char   stagefile[BMS_TEXT_LEN];  /* #STAGEFILE（ローディング画面用
                                        画像のファイル名）。無ければ空 */
    char   chart_name[BMS_TEXT_LEN]; /* 譜面種別名（bmson info の
                                        chart_name、例 "ANOTHER"）。
                                        BMS では空（#DIFFICULTY の数値
                                        から表示側でラベル化する） */
    char   preview[BMS_TEXT_LEN];    /* 選曲プレビュー音声のファイル名
                                        （BMS は #PREVIEW = beatoraja 拡張、
                                        bmson は info.preview_music）。
                                        無ければ空 */
    double bpm;                 /* 初期 BPM (#BPM)。無ければ 130 */
    int    playlevel;
    int    difficulty;          /* #DIFFICULTY (1-5)。無ければ 0 */
    int    rank;
    double total;               /* #TOTAL。無ければ 0 */
    int    volwav;              /* #VOLWAV (%)。無ければ 100 */
    int    key_mode;            /* キー数モード: 5 / 7（フェーズ1）、
                                   9 = PMS（フェーズ3先行）、
                                   10 / 14 = DP（フェーズ3）。
                                   使用チャンネル範囲と拡張子、#PLAYER
                                   から判定する（7keys 増分 ch があれば
                                   7、無ければ 5。DP は #PLAYER 3 か
                                   2P 専用チャンネルの使用で判定） */
    int    pms_variant;         /* PMS の形式: BMS_PMS_*。
                                   key_mode == 9 のときだけ意味を持つ */
    int    lane_count;          /* この譜面で使うレーン数
                                   （5keys=6 / 7keys=8 / PMS=9 /
                                   10keys=12 / 14keys=16、スクラッチ含む） */
    int    lntype;              /* #LNTYPE (1/2)。無ければ 1 */
    int    lnobj;               /* #LNOBJ の WAV ID。無ければ 0 */
    int    base62;              /* 62進数定義譜面と判定されたら 1
                                   （ラウンドBE）。1 のとき全 ID を
                                   base62（0-9A-Za-z）で解釈する */

    /* 定義テーブル */
    char          wav_name[BMS_MAX_DEFS][BMS_NAME_LEN];
    unsigned char wav_defined[BMS_MAX_DEFS];
    char          bmp_name[BMS_MAX_DEFS][BMS_NAME_LEN];
    unsigned char bmp_defined[BMS_MAX_DEFS];

    /* 時刻テーブル（いずれも時刻昇順） */
    BmsNote     *notes;         /* 演奏ノート（レーン付き） */
    int          note_count;
    BmsBgmEvent *bgm;
    int          bgm_count;
    BmsBgaEvent *bga;
    int          bga_count;
    BmsGhost    *ghosts;        /* 不可視オブジェクト（時刻昇順） */
    int          ghost_count;

    double *measure_start_ms;   /* 小節頭の絶対時刻 [0..measure_count] */
    int     measure_count;      /* データのある最終小節番号 + 1 */
    double  duration_ms;        /* 曲全体の長さ（最終小節の終端） */

    /* テンポテーブル（BPM 変更点、時刻昇順。先頭は時刻 0 = 初期 BPM）。
     * STOP は BPM を変えないので含まない。bpm_min/max は初期 BPM と
     * 全変更点を通じた最小/最大（表示用） */
    BmsTempoSeg *tempo;
    int          tempo_count;
    double       bpm_min;
    double       bpm_max;

    char dir[1024];             /* 譜面ファイルのディレクトリ（素材解決用） */
} BmsChart;

/* 1行が「62進数定義譜面」の兆候を示すか（ラウンドBE）。
 * 定義 ID（#WAVxx/#BMPxx/#BPMxx/#STOPxx の ID 部分、#LNOBJ の値）
 * またはオブジェクトチャンネルのデータペアに小文字 [a-z] が現れた
 * 行を兆候とする。ファイル名・タイトル等の小文字では発動しない
 * よう、見るのは ID の位置だけに限る。チャンネル 02（小節長）と
 * 03（BPM変更・16進値）は ID ではないので対象外。
 * bms_load の検出と browser.c の譜面走査で共用する */
int bms_line_suggests_base62(const char *line);

/* 譜面を読み込む。失敗時は NULL を返し err に理由を書く。 */
BmsChart *bms_load(const char *path, char *err, size_t err_size);
void bms_free(BmsChart *chart);

/* 位置 pos_ms における BPM（テンポテーブルの線形適用）。
 * pos_ms が最初の区間より前なら初期 BPM、テーブルが無ければ #BPM を返す */
double bms_bpm_at(const BmsChart *chart, double pos_ms);

#endif /* BMS_H */
