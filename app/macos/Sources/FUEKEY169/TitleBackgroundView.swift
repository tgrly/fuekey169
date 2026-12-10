import CFuekeyCore
import ImageIO
import SwiftUI

/// タイトル画面の背景動画レイヤー（2026-12-10 本人指示）。
///
/// 供給元は「既に生成済みのプレビュー GIF」のみ:
/// キャッシュ（AppSettings.cacheDir/previews/）にある *.gif を
/// 列挙して使う。この画面のために新規生成は一切しない
/// （生成キューにも積まない）。静止画 BGA 由来の1フレーム GIF
/// （実質静止画）は対象から外す（2026-12-10 本人指示）。
/// 対象が1本も無い環境では何も描かず、タイトル画面は
/// 現行の見た目（白基調）のまま。
/// 曲名ロゴ GIF は置き場所が cache/logos/ で別なので対象外。
///
/// 再生は表示中の1本だけ。1本の再生が終わるタイミングで
/// ランダムな次の1本へ切り替え続ける（同じ曲の連続は避ける）。
/// 音声は一切使わない。タイトル画面を離れると .task が
/// キャンセルされ、NSView 側も dismantle で画像を外すため
/// デコードは止まる。
struct TitleBackgroundView: View {
    /// 再生候補（生成済みプレビュー GIF のパス、シャッフル済み）
    @State private var candidates: [String] = []
    @State private var currentPath: String?
    /// 直前に再生したパス（連続再生の回避用）
    @State private var lastPath: String?

    var body: some View {
        ZStack {
            if let path = currentPath {
                CoverGIFView(path: path)
                    .id(path)
                    .transition(.opacity)
                // 可読性のための白のウォッシュ（白基調は維持）。
                // 文字のある左側ほど濃く、右へ抜ける
                Color.juiceBackground.opacity(0.50)
                LinearGradient(
                    colors: [Color.juiceBackground.opacity(0.45),
                             Color.juiceBackground.opacity(0)],
                    startPoint: .leading, endPoint: .trailing)
                CRTOverlayView()
            }
        }
        .animation(.easeInOut(duration: 0.6), value: currentPath)
        .task {
            await loadCandidates()
        }
        .task(id: currentPath) {
            await scheduleNext()
        }
    }

    /// 生成済み GIF の列挙（ファイル一覧のみ。新規生成はしない）。
    /// 1フレーム GIF（実質静止画）はフレーム数を見て除外する
    private func loadCandidates() async {
        let dir = AppSettings.cacheDir + "/previews"
        let (found, stillCount) = await Task.detached(priority: .utility) {
            let fm = FileManager.default
            let names = (try? fm.contentsOfDirectory(atPath: dir)) ?? []
            let paths = names
                .filter { $0.lowercased().hasSuffix(".gif") }
                .map { dir + "/" + $0 }
                .filter {
                    ((try? fm.attributesOfItem(atPath: $0))?[.size]
                        as? NSNumber)?.intValue ?? 0 > 0
                }
            var still = 0
            let movies = paths.filter { path in
                if Self.gifFrameCount(path: path) > 1 { return true }
                still += 1
                return false
            }
            return (movies.shuffled(), still)
        }.value
        candidates = found
        if found.isEmpty {
            fuekey169_shell_log(
                "titlebg: no generated preview gifs"
                + " (excluded \(stillCount) still 1-frame)")
            return
        }
        fuekey169_shell_log(
            "titlebg: start, \(found.count) gifs"
            + " (excluded \(stillCount) still 1-frame)")
        advance()
    }

    /// 現在の GIF の総再生時間だけ待って次へ切り替える。
    /// 時間が読めない場合は 10 秒。極端な値は 4〜20 秒に丸める
    private func scheduleNext() async {
        guard let path = currentPath else { return }
        let duration = await Task.detached(priority: .utility) {
            Self.gifDuration(path: path)
        }.value
        let wait = min(max(duration ?? 10, 4), 20)
        try? await Task.sleep(nanoseconds: UInt64(wait * 1_000_000_000))
        if Task.isCancelled { return }
        advance()
    }

    /// ランダムな次の1本へ（候補が2本以上なら直前と同じ曲は避ける）
    private func advance() {
        guard !candidates.isEmpty else { return }
        var next = candidates.randomElement()
        if candidates.count > 1 {
            var guardCount = 0
            while next == lastPath && guardCount < 8 {
                next = candidates.randomElement()
                guardCount += 1
            }
        }
        lastPath = next
        currentPath = next
        if let next {
            fuekey169_shell_log(
                "titlebg: switch -> \((next as NSString).lastPathComponent)")
        }
    }

    /// GIF のフレーム数（読めない場合は 0）
    static func gifFrameCount(path: String) -> Int {
        guard let src = CGImageSourceCreateWithURL(
            URL(fileURLWithPath: path) as CFURL, nil) else { return 0 }
        return CGImageSourceGetCount(src)
    }

    /// GIF の総再生時間（全フレームの遅延合計、秒）
    static func gifDuration(path: String) -> Double? {
        guard let src = CGImageSourceCreateWithURL(
            URL(fileURLWithPath: path) as CFURL, nil) else { return nil }
        let count = CGImageSourceGetCount(src)
        guard count > 0 else { return nil }
        var total = 0.0
        for i in 0..<count {
            var delay = 0.1
            if let props = CGImageSourceCopyPropertiesAtIndex(src, i, nil)
                as? [String: Any],
               let gif = props[kCGImagePropertyGIFDictionary as String]
                as? [String: Any] {
                if let unclamped = gif[
                    kCGImagePropertyGIFUnclampedDelayTime as String]
                    as? Double, unclamped > 0 {
                    delay = unclamped
                } else if let clamped = gif[
                    kCGImagePropertyGIFDelayTime as String] as? Double,
                          clamped > 0 {
                    delay = clamped
                }
            }
            total += delay
        }
        return total > 0 ? total : nil
    }
}

/// GIF をアスペクト比を保ったまま枠いっぱいに拡大（cover）して
/// 再生するビュー。NSImageView の animates でフレーム再生し、
/// はみ出しはコンテナの clipsToBounds で切り取る。
private struct CoverGIFView: NSViewRepresentable {
    let path: String

    func makeCoordinator() -> Coordinator { Coordinator() }

    func makeNSView(context: Context) -> CoverGIFContainerView {
        CoverGIFContainerView()
    }

    func updateNSView(_ view: CoverGIFContainerView,
                      context: Context) {
        if context.coordinator.path != path {
            context.coordinator.path = path
            view.imageView.image = NSImage(contentsOfFile: path)
            view.imageView.animates = true
            view.needsLayout = true
        }
    }

    static func dismantleNSView(_ view: CoverGIFContainerView,
                                coordinator: Coordinator) {
        view.imageView.animates = false
        view.imageView.image = nil
    }

    final class Coordinator {
        var path: String?
    }
}

/// cover 配置専用コンテナ。layout のたびに画像のアスペクト比で
/// 「枠を覆う最小拡大」を計算し、中央に置く
final class CoverGIFContainerView: NSView {
    let imageView = NSImageView()

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        clipsToBounds = true
        imageView.animates = true
        imageView.imageScaling = .scaleAxesIndependently
        addSubview(imageView)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError() }

    override func layout() {
        super.layout()
        guard let image = imageView.image, image.size.width > 0,
              image.size.height > 0 else {
            imageView.frame = bounds
            return
        }
        let scale = max(bounds.width / image.size.width,
                        bounds.height / image.size.height)
        let w = image.size.width * scale
        let h = image.size.height * scale
        imageView.frame = NSRect(x: (bounds.width - w) / 2,
                                 y: (bounds.height - h) / 2,
                                 width: w, height: h)
    }
}

/// CRT エフェクトの重ね描き。生成ロゴ（logogen）の CRT の
/// 静的要素と系統を揃える: 走査線（横縞）＋アパーチャグリル
/// （縦の明暗変調）＋周辺減光。フリッカーやローリングバー等の
/// 時間変化要素は、既に動いている GIF の上では足さない。
private struct CRTOverlayView: View {
    var body: some View {
        GeometryReader { geo in
            ZStack {
                Canvas { context, size in
                    // 走査線: 3pt 周期で 1pt の暗線
                    var y: CGFloat = 0
                    while y < size.height {
                        context.fill(
                            Path(CGRect(x: 0, y: y, width: size.width,
                                        height: 1)),
                            with: .color(.black.opacity(0.10)))
                        y += 3
                    }
                    // アパーチャグリル: 3pt 周期の縦変調（ごく薄く）
                    var x: CGFloat = 0
                    while x < size.width {
                        context.fill(
                            Path(CGRect(x: x, y: 0, width: 1,
                                        height: size.height)),
                            with: .color(.black.opacity(0.035)))
                        x += 3
                    }
                }
                // 周辺減光（logogen の vignette と同じ考え方）
                RadialGradient(
                    gradient: Gradient(stops: [
                        .init(color: .clear, location: 0.55),
                        .init(color: .black.opacity(0.20), location: 1.0),
                    ]),
                    center: .center,
                    startRadius: 0,
                    endRadius: max(geo.size.width, geo.size.height) * 0.75)
            }
        }
        .allowsHitTesting(false)
    }
}
