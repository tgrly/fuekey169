/*
 * movie_avf.m - AVFoundation 動画バックエンド（macOS 専用）
 *
 * AVAssetReader でビデオトラックを BGRA で読み、RGBA32 へ変換して
 * 呼び出し側バッファへ渡す。順方向デコードが基本。逆方向シークは
 * timeRange を張り直してリーダーを再生成する。
 *
 * 注意: AVAssetReader は同一サンプルを再読できないため、提示済み
 * フレームは内部ステージングバッファに保持し、movie.c 側の契約
 * （同じ時刻の再呼び出しでは 0 を返す）に応える。
 */

#import <Foundation/Foundation.h>
#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>

#include <stdlib.h>
#include <string.h>

#include "movie_avf.h"

struct MovieAvf {
    AVURLAsset *asset;
    AVAssetReader *reader;
    AVAssetReaderTrackOutput *output;
    int w, h;
    double fps;
    unsigned char *staging;   /* 提示中フレーム (RGBA, w*h*4) */
    double presented_ms;      /* 提示中フレームの時刻 */
    double next_pts_ms;       /* 次に読むサンプルの提示時刻（未読は -1） */
    unsigned char *next_buf;  /* 読み済み・未提示の次フレーム */
    int eof;
};

static void avf_teardown_reader(MovieAvf *m)
{
    if (m->reader) {
        if (m->reader.status == AVAssetReaderStatusReading)
            [m->reader cancelReading];
        /* start_reader で CFBridgingRetain した分を解放する */
        CFBridgingRelease(m->reader);
        CFBridgingRelease(m->output);
        m->reader = nil;
        m->output = nil;
    }
}

/* start_ms 以降を読むリーダーを作る。成功で 1 */
static int avf_start_reader(MovieAvf *m, double start_ms)
{
    avf_teardown_reader(m);
    NSError *err = nil;
    AVAssetReader *reader = [AVAssetReader assetReaderWithAsset:m->asset
                                                            error:&err];
    if (!reader) return 0;
    AVAssetTrack *track = [[m->asset tracksWithMediaType:AVMediaTypeVideo]
                              firstObject];
    if (!track) return 0;
    NSDictionary *settings = @{
        (id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA)
    };
    AVAssetReaderTrackOutput *out =
        [AVAssetReaderTrackOutput assetReaderTrackOutputWithTrack:track
                                                     outputSettings:settings];
    out.alwaysCopiesSampleData = NO;
    if (![reader canAddOutput:out]) return 0;
    [reader addOutput:out];
    if (start_ms > 0) {
        CMTime start = CMTimeMakeWithSeconds(start_ms / 1000.0, 600);
        reader.timeRange = CMTimeRangeMake(start, kCMTimePositiveInfinity);
    }
    if (![reader startReading]) return 0;
    /* C 構造体に保持するため retain（teardown で解放） */
    m->reader = (AVAssetReader *)CFBridgingRetain(reader);
    m->output = (AVAssetReaderTrackOutput *)CFBridgingRetain(out);
    m->eof = 0;
    m->next_pts_ms = -1;
    return 1;
}

/* 次サンプルを next_buf へ読み込む。読めたら 1 */
static int avf_read_next(MovieAvf *m)
{
    CMSampleBufferRef sb = [m->output copyNextSampleBuffer];
    if (!sb) { m->eof = 1; return 0; }
    CMTime pts = CMSampleBufferGetPresentationTimeStamp(sb);
    m->next_pts_ms = CMTimeGetSeconds(pts) * 1000.0;
    CVImageBufferRef ib = CMSampleBufferGetImageBuffer(sb);
    CVPixelBufferLockBaseAddress(ib, kCVPixelBufferLock_ReadOnly);
    const unsigned char *base =
        (const unsigned char *)CVPixelBufferGetBaseAddress(ib);
    size_t bpr = CVPixelBufferGetBytesPerRow(ib);
    for (int y = 0; y < m->h; y++) {
        const unsigned char *src = base + (size_t)y * bpr;
        unsigned char *dst = m->next_buf + (size_t)y * m->w * 4;
        for (int x = 0; x < m->w; x++) {
            dst[x * 4 + 0] = src[x * 4 + 2]; /* R (BGRA -> RGBA) */
            dst[x * 4 + 1] = src[x * 4 + 1]; /* G */
            dst[x * 4 + 2] = src[x * 4 + 0]; /* B */
            dst[x * 4 + 3] = 255;
        }
    }
    CVPixelBufferUnlockBaseAddress(ib, kCVPixelBufferLock_ReadOnly);
    CFRelease(sb);
    return 1;
}

MovieAvf *movie_avf_open(const char *path, int *out_w, int *out_h,
                         double *out_fps)
{
    @autoreleasepool {
        MovieAvf *m = calloc(1, sizeof(MovieAvf));
        if (!m) return NULL;
        m->presented_ms = -1;
        m->next_pts_ms = -1;
        NSURL *url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path]];
        m->asset = [AVURLAsset URLAssetWithURL:url options:nil];
        AVAssetTrack *track = [[m->asset tracksWithMediaType:AVMediaTypeVideo]
                                  firstObject];
        if (!track) { free(m); return NULL; }
        CGSize size = track.naturalSize;
        m->w = (int)size.width;
        m->h = (int)size.height;
        m->fps = track.nominalFrameRate > 0 ? track.nominalFrameRate : 30.0;
        if (m->w < 1 || m->h < 1) { free(m); return NULL; }
        m->staging = malloc((size_t)m->w * m->h * 4);
        m->next_buf = malloc((size_t)m->w * m->h * 4);
        if (!m->staging || !m->next_buf) {
            free(m->staging); free(m->next_buf); free(m);
            return NULL;
        }
        if (!avf_start_reader(m, 0)) {
            free(m->staging); free(m->next_buf); free(m);
            return NULL;
        }
        if (out_w) *out_w = m->w;
        if (out_h) *out_h = m->h;
        if (out_fps) *out_fps = m->fps;
        /* asset は C 構造体に保持するため retain（close で解放）。
         * reader/output は start_reader 側で retain 済み */
        m->asset = (AVURLAsset *)CFBridgingRetain(m->asset);
        return m;
    }
}

void movie_avf_close(MovieAvf *m)
{
    if (!m) return;
    @autoreleasepool {
        avf_teardown_reader(m);
        if (m->asset) CFBridgingRelease(m->asset);
        free(m->staging);
        free(m->next_buf);
        free(m);
    }
}

double movie_avf_presented_ms(const MovieAvf *m)
{
    return m ? m->presented_ms : -1.0;
}

int movie_avf_frame_at(MovieAvf *m, double t_ms, void *pixels, int pitch)
{
    if (!m || !pixels) return -1;
    @autoreleasepool {
        if (t_ms < 0) t_ms = 0;
        if (m->presented_ms >= 0 && t_ms < m->presented_ms - 1.0) {
            /* 逆方向: リーダーを張り直す */
            if (!avf_start_reader(m, t_ms)) return -1;
            m->presented_ms = -1;
        }
        int updated = 0;
        for (;;) {
            if (m->next_pts_ms < 0) {
                if (m->eof) break;
                if (!avf_read_next(m)) break;
            }
            if (m->next_pts_ms <= t_ms + 0.001) {
                memcpy(m->staging, m->next_buf, (size_t)m->w * m->h * 4);
                m->presented_ms = m->next_pts_ms;
                m->next_pts_ms = -1;
                updated = 1;
                continue; /* 同じ t 以下が続くなら落として追いつく */
            }
            break;
        }
        if (updated) {
            const unsigned char *src = m->staging;
            unsigned char *dst = (unsigned char *)pixels;
            if (pitch == m->w * 4) {
                memcpy(dst, src, (size_t)m->w * m->h * 4);
            } else {
                for (int y = 0; y < m->h; y++)
                    memcpy(dst + (size_t)y * pitch,
                           src + (size_t)y * m->w * 4, (size_t)m->w * 4);
            }
            return 1;
        }
        return m->presented_ms >= 0 ? 0 : -1;
    }
}
