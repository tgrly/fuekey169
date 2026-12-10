/*
 * movie_avf.h - AVFoundation 動画バックエンドの内部インタフェース
 * （macOS 専用。実装は movie_avf.m、呼び出しは src/render/movie.c）
 *
 * AVAssetReader はシーク不可のため、順方向デコードを基本とし、
 * 逆方向はリーダーを作り直して対応する（movie.c 側の契約と同じ）。
 */
#ifndef F169_MOVIE_AVF_H
#define F169_MOVIE_AVF_H

typedef struct MovieAvf MovieAvf;

/* 開く。成功で非 NULL を返し、寸法と fps を書く */
MovieAvf *movie_avf_open(const char *path, int *out_w, int *out_h,
                         double *out_fps);
void movie_avf_close(MovieAvf *m);

/* t_ms 時点のフレームを RGBA32 バッファ（pitch バイト/行）へ書く。
 * 戻り値: 1 = 新フレーム / 0 = 変化なし / -1 = エラー */
int movie_avf_frame_at(MovieAvf *m, double t_ms, void *pixels, int pitch);

/* 最後に提示したフレームの時刻（ms）。未提示は -1 */
double movie_avf_presented_ms(const MovieAvf *m);

#endif /* F169_MOVIE_AVF_H */
