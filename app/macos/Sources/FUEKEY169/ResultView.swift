import AppKit
import SwiftUI

/// リザルト画面 — Juice B（Editorial）準拠。
/// SCORE（20万点満点）を主役に、判定内訳・最大コンボ・ゲージ・
/// CLEAR/FAILED を並べる。スクロールしない固定画面。
struct ResultView: View {
    let song: SongItem
    let result: PlayResultData
    var onBackToLibrary: () -> Void = {}
    var onRetry: () -> Void = {}

    /// ベストスコアが更新されたら true（表示時に一度だけ記録する。
    /// オートプレイの結果は記録しない）
    @State private var isNewBest = false
    @State private var didRecord = false

    private let ink = Color.juiceInk
    private let muted = Color.juiceMuted

    private let judgeLabels = ["PGREAT", "GREAT", "GOOD", "BAD", "POOR", "EMPTY"]

    var body: some View {
        VStack(alignment: .leading, spacing: 26) {
            HStack(alignment: .lastTextBaseline, spacing: 18) {
                Text("Result.")
                    .font(.system(size: 52, weight: .bold))
                    .foregroundStyle(ink)
                badge(text: result.cleared ? "CLEAR" : "FAILED",
                      glyph: result.cleared ? "check_circle" : "error",
                      filled: result.cleared)
                if isNewBest {
                    badge(text: "NEW BEST", glyph: "emoji_events",
                          filled: true)
                }
                if result.fullCombo {
                    badge(text: "FULL COMBO", glyph: "bolt",
                          filled: true)
                }
                if result.rewindUsed {
                    badge(text: "REWIND USED", glyph: "fast_rewind",
                          filled: false)
                }
                if result.autoplay {
                    badge(text: "AUTOPLAY", glyph: "smart_display",
                          filled: false)
                }
                Spacer()
            }

            VStack(alignment: .leading, spacing: 2) {
                Text(song.title)
                    .font(.system(size: 22, weight: .bold))
                    .foregroundStyle(ink)
                Text("\(song.artist) · \(song.keyLabel)")
                    .font(.system(size: 14))
                    .foregroundStyle(muted)
            }

            HStack(alignment: .top, spacing: 64) {
                VStack(alignment: .leading, spacing: 4) {
                    Text("SCORE")
                        .font(.system(size: 13, weight: .semibold, design: .monospaced))
                        .tracking(3)
                        .foregroundStyle(muted)
                    Text("\(result.score)")
                        .font(.system(size: 84, weight: .bold, design: .monospaced))
                        .foregroundStyle(ink)
                    Text("EX \(result.exScore)")
                        .font(.system(size: 15, weight: .regular, design: .monospaced))
                        .foregroundStyle(muted)
                }

                VStack(alignment: .leading, spacing: 10) {
                    ForEach(0..<judgeLabels.count, id: \.self) { i in
                        HStack(spacing: 16) {
                            Text(judgeLabels[i])
                                .font(.system(size: 14, weight: .semibold, design: .monospaced))
                                .foregroundStyle(i == 0 ? Color.juiceAccentText : muted)
                                .frame(width: 76, alignment: .leading)
                            Text("\(result.counts[i])")
                                .font(.system(size: 18, weight: .bold, design: .monospaced))
                                .foregroundStyle(ink)
                        }
                    }
                }

                VStack(alignment: .leading, spacing: 14) {
                    stat(label: "MAX COMBO", value: "\(result.maxCombo)")
                    stat(label: "JUDGED", value: "\(result.judged) / \(result.totalNotes)")
                    VStack(alignment: .leading, spacing: 6) {
                        Text("GROOVE GAUGE")
                            .font(.system(size: 12, weight: .semibold, design: .monospaced))
                            .tracking(2)
                            .foregroundStyle(muted)
                        ZStack(alignment: .leading) {
                            Rectangle()
                                .fill(Color.juiceSurfaceAlt)
                                .frame(width: 260, height: 10)
                            Rectangle()
                                .fill(result.cleared ? Color.juiceAccent : Color.juiceFaint)
                                .frame(width: 260 * result.gauge / 100.0, height: 10)
                        }
                        Text(String(format: "%.1f%%", result.gauge))
                            .font(.system(size: 15, weight: .bold, design: .monospaced))
                            .foregroundStyle(ink)
                    }
                }
            }

            if result.gaugeHistoryPos.count >= 8 {
                Rectangle()
                    .fill(Color.juiceHairline)
                    .frame(height: 1)
                GaugeHistoryGraph(posMs: result.gaugeHistoryPos,
                                  gauges: result.gaugeHistoryGauge,
                                  breaks: result.comboBreaks,
                                  finalGauge: result.gauge)
            }

            Spacer()

            HStack(spacing: 16) {
                // キー操作（2026-12-08 本人指示）: Enter = 選曲へ
                // 戻る、P = もう一度プレイ。各ボタンにキーを併記
                // して、キーボードでも操作できることが分かる
                // ようにする
                Button(action: onBackToLibrary) {
                    HStack(spacing: 9) {
                        MSIcon(name: "arrow_back", size: 17)
                        Text(L("選曲へ戻る"))
                        Text("Enter")
                            .font(.system(size: 11, weight: .semibold,
                                          design: .monospaced))
                            .opacity(0.65)
                    }
                    .font(.system(size: 15, weight: .semibold))
                    .padding(.horizontal, 22)
                    .padding(.vertical, 11)
                }
                .buttonStyle(.plain)
                .background(ink)
                .foregroundStyle(Color.juiceOnInk)
                .clipShape(Capsule())
                .juiceHover(cornerRadius: 999)
                .keyboardShortcut(.return, modifiers: [])
                .help(L("選曲画面へ戻る（Enter）"))

                Button(action: onRetry) {
                    HStack(spacing: 9) {
                        MSIcon(name: "replay", size: 17)
                        Text(L("もう一度プレイ"))
                        Text("P")
                            .font(.system(size: 11, weight: .semibold,
                                          design: .monospaced))
                            .foregroundStyle(ink)
                            .padding(.horizontal, 6)
                            .padding(.vertical, 2)
                            .background(Color.juiceSurface)
                            .clipShape(RoundedRectangle(cornerRadius: 4))
                    }
                    .font(.system(size: 15, weight: .semibold))
                    .padding(.horizontal, 10)
                    .padding(.vertical, 6)
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .foregroundStyle(Color.juiceAccentText)
                .juiceHover(cornerRadius: 999)
                .keyboardShortcut(KeyEquivalent("p"), modifiers: [])
                .help(L("同じ譜面をもう一度プレイ（P）"))
            }
        }
        .padding(.horizontal, 56)
        .padding(.vertical, 40)
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
        .background(Color.juiceBackground)
        .onAppear {
            // ベストスコアを記録する（初回表示時のみ。リトライで
            // 作り直される場合は新しい結果として改めて記録される）
            if !didRecord {
                didRecord = true
                if !result.autoplay {
                    isNewBest = CoreScores.record(path: song.id,
                                                  result: result)
                }
            }
#if DEBUG || FUEKEY169_DEV_HOOKS
            // 開発用: SSH 経由の通し確認では、リザルト表示後に
            // アプリを自動終了させる（FUEKEY169_QUIT_AFTER_RESULT=1）。
            // 配布ビルドでは無効
            if ProcessInfo.processInfo.environment["FUEKEY169_QUIT_AFTER_RESULT"] == "1" {
                DispatchQueue.main.asyncAfter(deadline: .now() + 2.0) {
                    NSApp.terminate(nil)
                }
            }
#endif
        }
    }

    private func badge(text: String, glyph: String,
                       filled: Bool) -> some View {
        HStack(spacing: 6) {
            MSIcon(name: glyph, size: 16)
            Text(text)
                .font(.system(size: 13, weight: .bold,
                              design: .monospaced))
                .tracking(1)
        }
        .padding(.horizontal, 13)
        .padding(.vertical, 6)
        .background(filled ? Color.juiceAccent : Color.juiceSurface)
        .foregroundStyle(filled ? Color.juiceOnAccent : ink)
        .clipShape(Capsule())
    }

    private func stat(label: String, value: String) -> some View {
        VStack(alignment: .leading, spacing: 3) {
            Text(label)
                .font(.system(size: 12, weight: .semibold, design: .monospaced))
                .tracking(2)
                .foregroundStyle(muted)
            Text(value)
                .font(.system(size: 24, weight: .bold, design: .monospaced))
                .foregroundStyle(ink)
        }
    }
}

/// ゲージ推移グラフ（案A: 既存レイアウト下部の全幅帯）。
/// 線はモック（make_line_variants.py の moving_average, half=4）と
/// 同じ「前後約2秒の移動平均」で平滑化してから描く。サンプルは
/// C 側で 250ms 間隔に記録されたものなので、±4 点 = ±1 秒、
/// 窓幅は約2秒になる。末尾は移動平均で丸めず最終ゲージそのもの
/// に戻す（モックと同じ扱い）。
private struct GaugeHistoryGraph: View {
    let posMs: [Double]
    let gauges: [Double]
    let breaks: [Double]
    let finalGauge: Double

    private let muted = Color.juiceMuted
    private let ink = Color.juiceInk

    private var smoothed: [Double] {
        let n = gauges.count
        guard n > 1 else { return gauges }
        let half = 4
        var out = [Double](repeating: 0, count: n)
        for i in 0..<n {
            let lo = max(0, i - half)
            let hi = min(n, i + half + 1)
            var sum = 0.0
            for k in lo..<hi { sum += gauges[k] }
            out[i] = sum / Double(hi - lo)
        }
        out[n - 1] = gauges[n - 1]
        return out
    }

    private func timeLabel(_ ms: Double) -> String {
        let sec = Int(ms / 1000.0)
        return String(format: "%d:%02d", sec / 60, sec % 60)
    }

    /// 平滑化後の曲線上で、任意位置のゲージを線形補間する
    /// （コンボ切れマーカーの y 座標用）
    private func gaugeAt(_ ms: Double, sm: [Double]) -> Double {
        guard let first = posMs.first, let last = posMs.last,
              !sm.isEmpty else { return 0 }
        if ms <= first { return sm[0] }
        if ms >= last { return sm[sm.count - 1] }
        var i = 1
        while i < posMs.count && posMs[i] < ms { i += 1 }
        let t0 = posMs[i - 1], t1 = posMs[i]
        let f = t1 > t0 ? (ms - t0) / (t1 - t0) : 0
        return sm[i - 1] + (sm[i] - sm[i - 1]) * f
    }

    var body: some View {
        let sm = smoothed
        let dur = max(posMs.last ?? 0, 1)
        VStack(alignment: .leading, spacing: 10) {
            HStack(spacing: 16) {
                Text("GAUGE HISTORY")
                    .font(.system(size: 12, weight: .semibold,
                                  design: .monospaced))
                    .tracking(3)
                    .foregroundStyle(muted)
                Spacer()
                if !breaks.isEmpty {
                    HStack(spacing: 6) {
                        Circle()
                            .fill(Color.juiceDanger)
                            .frame(width: 9, height: 9)
                        Text("COMBO BREAK")
                            .font(.system(size: 11, weight: .semibold,
                                          design: .monospaced))
                            .tracking(1)
                            .foregroundStyle(muted)
                    }
                }
                Text(String(format: "FINAL %.1f%%", finalGauge))
                    .font(.system(size: 15, weight: .bold,
                                  design: .monospaced))
                    .foregroundStyle(ink)
            }
            GeometryReader { geo in
                plot(size: geo.size, sm: sm, dur: dur)
            }
            .frame(height: 248)
        }
    }

    private func plot(size: CGSize, sm: [Double], dur: Double)
        -> some View
    {
        let left: CGFloat = 36
        let top: CGFloat = 6
        let bottom: CGFloat = 24
        let pw = max(size.width - left - 6, 10)
        let ph = max(size.height - top - bottom, 10)
        func x(_ ms: Double) -> CGFloat {
            left + CGFloat(ms / dur) * pw
        }
        func y(_ g: Double) -> CGFloat {
            top + ph - CGFloat(min(max(g, 0), 100) / 100.0) * ph
        }
        // 縦グリッドの間隔（本数が最大5本程度になる刻みを選ぶ）
        let stepSec: Double = [10, 15, 20, 30, 60, 120, 300]
            .first(where: { dur / 1000.0 / $0 <= 5 }) ?? 300
        var gridTimes: [Double] = []
        var t = 0.0
        while t < dur - 1 {
            gridTimes.append(t)
            t += stepSec * 1000
        }
        // 曲線パス（平滑化後）
        var line = Path()
        var fill = Path()
        if !posMs.isEmpty {
            line.move(to: CGPoint(x: x(posMs[0]), y: y(sm[0])))
            fill.move(to: CGPoint(x: x(posMs[0]), y: top + ph))
            fill.addLine(to: CGPoint(x: x(posMs[0]), y: y(sm[0])))
            for i in 1..<posMs.count {
                line.addLine(to: CGPoint(x: x(posMs[i]), y: y(sm[i])))
                fill.addLine(to: CGPoint(x: x(posMs[i]), y: y(sm[i])))
            }
            fill.addLine(to: CGPoint(x: x(posMs[posMs.count - 1]),
                                     y: top + ph))
            fill.closeSubpath()
        }
        // クリアライン（80%）の破線
        var clearLine = Path()
        clearLine.move(to: CGPoint(x: left, y: y(80)))
        clearLine.addLine(to: CGPoint(x: left + pw, y: y(80)))

        return ZStack(alignment: .topLeading) {
            // 横グリッド（0 / 50 / 100）と縦軸ラベル
            ForEach([0.0, 50.0, 100.0], id: \.self) { g in
                Path { p in
                    p.move(to: CGPoint(x: left, y: y(g)))
                    p.addLine(to: CGPoint(x: left + pw, y: y(g)))
                }
                .stroke(Color.juiceHairline, lineWidth: 1)
                Text("\(Int(g))")
                    .font(.system(size: 11, design: .monospaced))
                    .foregroundStyle(muted)
                    .position(x: left - 20, y: y(g))
            }
            // 縦グリッドと時刻ラベル
            ForEach(gridTimes, id: \.self) { gt in
                Path { p in
                    p.move(to: CGPoint(x: x(gt), y: top))
                    p.addLine(to: CGPoint(x: x(gt), y: top + ph))
                }
                .stroke(Color.juiceHairline, lineWidth: 1)
                Text(timeLabel(gt))
                    .font(.system(size: 11, design: .monospaced))
                    .foregroundStyle(muted)
                    .position(x: x(gt) + 12, y: top + ph + 12)
            }
            Text(timeLabel(dur))
                .font(.system(size: 11, design: .monospaced))
                .foregroundStyle(muted)
                .position(x: left + pw - 12, y: top + ph + 12)

            // クリアライン
            clearLine
                .stroke(Color.juiceAccent,
                        style: StrokeStyle(lineWidth: 1.5,
                                           dash: [6, 5]))
            Text("CLEAR 80%")
                .font(.system(size: 11, weight: .bold,
                              design: .monospaced))
                .foregroundStyle(Color.juiceAccentText)
                .position(x: left + pw - 34, y: y(80) + 12)

            // 曲線下の面と曲線
            fill.fill(Color.juiceAccent.opacity(0.12))
            line.stroke(Color.juiceAccent,
                        style: StrokeStyle(lineWidth: 2.5,
                                           lineCap: .round,
                                           lineJoin: .round))

            // コンボ切れマーカー
            ForEach(breaks.indices, id: \.self) { i in
                if breaks[i] <= dur {
                    Circle()
                        .fill(Color.juiceDanger)
                        .frame(width: 10, height: 10)
                        .position(x: x(breaks[i]),
                                  y: y(gaugeAt(breaks[i], sm: sm)))
                }
            }
            // 終端ドット
            if let lastPos = posMs.last, let lastG = sm.last {
                Circle()
                    .fill(Color.juiceAccent)
                    .frame(width: 11, height: 11)
                    .position(x: x(lastPos), y: y(lastG))
            }
        }
    }
}
