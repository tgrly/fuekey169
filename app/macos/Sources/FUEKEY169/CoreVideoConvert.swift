import CFuekeyCore
import CryptoKit
import Foundation

/// 動画BGAの自動変換（2026-12-08 本人決定）。
///
/// WMV など macOS（AVFoundation）でデコードできない動画BGAは、
/// そのままだとプレビュー GIF も作れずゲーム内でも再生できない。
/// 検出したら ffmpeg で H.264/mp4 へ変換し、ゲーム側
/// （movie.c の movie_open_bga）が優先参照するキャッシュ規約
/// どおり <素材フォルダ>/cache/upscale/{stem}__{元拡張子}.mp4 へ
/// 置く。以後の GIF 生成・BGA 再生は変換済みファイルを参照する。
///
/// 変換は専用の直列キューでバックグラウンド実行し、選曲画面の
/// 操作やホバーをブロックしない。失敗した素材は
/// App Support/cache/videoconv_ng/ に（パス＋mtime＋サイズ由来の
/// キーで）マーカーを残し、無限リトライを避ける（素材が差し
/// 替わればキーが変わり再試行される。.nogif と同じ考え方）。
///
/// ffmpeg の解決はアプリの既存流儀（UpscaleTools）に倣い、
/// 環境変数 → .app 同梱（Resources/ffmpeg）→ 既知パスの順。
/// 同梱版は LGPL 構成の自前ビルド（tools/ffmpeg/ 参照）で、
/// H.264 エンコードは libx264 ではなく Apple の
/// h264_videotoolbox を使う（-q:v 72 が従来の crf 18 相当。
/// 2026-12-10 実測、tools/ffmpeg/README.md）。
enum VideoConvert {
    /// movie.c が自前デコードできる拡張子（pl_mpeg 系と
    /// AVFoundation 系）。これ以外は変換対象
    private static let decodableExts: Set<String> = [
        "mpg", "mpeg", "m1v", "m2v", "mp4", "m4v", "mov",
    ]

    static var ffmpegPath: String? {
        let env = ProcessInfo.processInfo.environment["FUEKEY169_FFMPEG"]
            ?? ""
        if !env.isEmpty,
           FileManager.default.isExecutableFile(atPath: env) {
            return env
        }
        if let bundled = Bundle.main.path(forResource: "ffmpeg",
                                          ofType: nil),
           FileManager.default.isExecutableFile(atPath: bundled) {
            return bundled
        }
        return UpscaleTools.ffmpegPath
    }

    static var isAvailable: Bool { ffmpegPath != nil }

    /// 変換先パス（<素材dir>/cache/upscale/{stem}__{ext}.mp4）。
    /// 2026-12-08 の手動対応（Ghost__wmv.mp4 等）と同じ命名
    static func convertedPath(assetPath: String) -> String {
        let ns = assetPath as NSString
        let dir = ns.deletingLastPathComponent
        let base = ns.lastPathComponent
        let stem = (base as NSString).deletingPathExtension
        let ext = (base as NSString).pathExtension.lowercased()
        return "\(dir)/cache/upscale/\(stem)__\(ext).mp4"
    }

    /// ゲーム側と同じ規則で変換済みキャッシュが実在するか
    static func hasConvertedCache(assetPath: String) -> Bool {
        var buf = [CChar](repeating: 0, count: 1400)
        return fuekey169_upscale_find(assetPath, &buf, Int32(buf.count))
            != 0
    }

    /// この素材が変換を必要とするか（動画で、デコード不可の
    /// 拡張子で、変換済みが無く、変換失敗マーカーも無い）
    static func needsConversion(assetPath: String) -> Bool {
        let ext = (assetPath as NSString).pathExtension.lowercased()
        if decodableExts.contains(ext) { return false }
        if hasConvertedCache(assetPath: assetPath) { return false }
        if isMarkedFailed(assetPath) { return false }
        return true
    }

    // MARK: - 変換失敗マーカー（無限リトライ防止）

    private static var ngDir: String {
        AppSettings.cacheDir + "/videoconv_ng"
    }

    private static func ngKey(assetPath: String) -> String {
        var s = assetPath
        if let attrs = try? FileManager.default
            .attributesOfItem(atPath: assetPath) {
            let mtime = (attrs[.modificationDate] as? Date)?
                .timeIntervalSince1970 ?? 0
            let size = (attrs[.size] as? NSNumber)?.int64Value ?? 0
            s += "|\(mtime)|\(size)"
        }
        let digest = SHA256.hash(data: Data(s.utf8))
        return digest.map { String(format: "%02x", $0) }.joined()
    }

    static func isMarkedFailed(_ assetPath: String) -> Bool {
        FileManager.default.fileExists(
            atPath: ngDir + "/" + ngKey(assetPath: assetPath) + ".ng")
    }

    private static func markFailed(_ assetPath: String) {
        try? FileManager.default.createDirectory(
            atPath: ngDir, withIntermediateDirectories: true)
        FileManager.default.createFile(
            atPath: ngDir + "/" + ngKey(assetPath: assetPath) + ".ng",
            contents: nil)
    }

    // MARK: - 変換本体

    /// 1素材を変換する（ブロッキング。直列キューから呼ぶこと）。
    /// 成功したら変換先パス、失敗したら nil（マーカーを残す）
    static func convertOne(assetPath: String,
                           processBox: ProcessBox) -> String? {
        guard let ffmpeg = ffmpegPath else { return nil }
        let out = convertedPath(assetPath: assetPath)
        let outDir = (out as NSString).deletingLastPathComponent
        try? FileManager.default.createDirectory(
            atPath: outDir, withIntermediateDirectories: true)
        // テンポラリは .mp4 で終わる名前にする（ffmpeg は拡張子で
        // 出力形式を決めるため）。かつ {stem}__* の探索パターンに
        // 当たらない名前にし、変換途中のファイルをゲーム側が
        // 「変換済み」として拾わないようにする
        let tmp = outDir
            + "/.tmpconv-\(ProcessInfo.processInfo.processIdentifier).mp4"
        defer { try? FileManager.default.removeItem(atPath: tmp) }

        let p = Process()
        p.executableURL = URL(fileURLWithPath: ffmpeg)
        p.arguments = [
            "-y", "-v", "error", "-i", assetPath,
            "-an", "-c:v", "h264_videotoolbox", "-q:v", "72",
            "-pix_fmt", "yuv420p", "-movflags", "+faststart", tmp,
        ]
        p.standardOutput = FileHandle.nullDevice
        p.standardError = FileHandle.nullDevice
        processBox.process = p
        defer { processBox.process = nil }
        do {
            try p.run()
        } catch {
            markFailed(assetPath)
            return nil
        }
        p.waitUntilExit()
        let ok = p.terminationStatus == 0
            && UpscaleCache.exists(tmp)
        if !ok {
            markFailed(assetPath)
            return nil
        }
        do {
            if FileManager.default.fileExists(atPath: out) {
                try FileManager.default.removeItem(atPath: out)
            }
            try FileManager.default.moveItem(atPath: tmp, toPath: out)
        } catch {
            markFailed(assetPath)
            return nil
        }
        return out
    }
}

/// 実行中プロセスの共有箱（キャンセル時に terminate するため）
final class ProcessBox {
    var process: Process?
}

/// 動画BGA自動変換の進捗ストア（設定画面のプログレスバーと、
/// 選曲画面の自動変換で共有する）。変換は直列バックグラウンド。
/// 変換が終わった譜面は .nogif を解除してからプレビュー生成へ
/// 連鎖させる（変換前に生成不可として記録されていた場合の救済）
final class VideoConvertStore: ObservableObject {
    static let shared = VideoConvertStore()

    @Published var running = false
    @Published var done = 0
    @Published var total = 0
    @Published var lastSummary = ""
    /// 変換待ち・変換中の譜面（選曲タイルの「生成中」アイコン用。
    /// inFlight の公開ミラー）
    @Published var activeChartIDs: Set<String> = []

    private let queue = DispatchQueue(
        label: "fuekey169.video-convert", qos: .utility)
    private var generation = 0
    private let processBox = ProcessBox()
    /// 変換待ち・変換中の譜面（重複投入の防止）
    private var inFlight: Set<String> = []
    private let inFlightLock = NSLock()

    /// プレビュー生成側からの問い合わせ: この譜面に変換待ちの
    /// 動画BGAがあるなら変換を投入し、true（=GIF生成は今回見送り）
    /// を返す。変換が終われば生成は自動で連鎖する
    func deferIfNeeded(chart: SongItem) -> Bool {
        guard VideoConvert.isAvailable else { return false }
        let movies = CoreUpscale.assets(chartPath: chart.id)
            .filter { $0.isMovie }
        let pending = movies.filter {
            VideoConvert.needsConversion(assetPath: $0.path)
        }
        if pending.isEmpty { return false }
        convertMissing(charts: [chart])
        return true
    }

    /// 指定した譜面群について、変換が必要な動画BGAを直列に
    /// 変換する。実行中なら何もしない（投入済みの譜面は
    /// inFlight で重複を避ける）
    func convertMissing(charts: [SongItem]) {
        let fresh = charts.filter { chart in
            inFlightLock.lock()
            defer { inFlightLock.unlock() }
            if inFlight.contains(chart.id) { return false }
            inFlight.insert(chart.id)
            return true
        }
        if fresh.isEmpty { return }
        let freshIDs = fresh.map { $0.id }
        DispatchQueue.main.async { [weak self] in
            self?.activeChartIDs.formUnion(freshIDs)
        }
        queue.async { [weak self] in
            self?.run(charts: fresh)
        }
    }

    private func run(charts: [SongItem]) {
        // 対象素材の列挙（譜面パースを伴うので変換キューで）
        var jobs: [(chart: SongItem, asset: String)] = []
        for chart in charts {
            for asset in CoreUpscale.assets(chartPath: chart.id)
            where asset.isMovie
                && VideoConvert.needsConversion(assetPath: asset.path) {
                jobs.append((chart, asset.path))
            }
        }
        defer {
            inFlightLock.lock()
            for chart in charts { inFlight.remove(chart.id) }
            inFlightLock.unlock()
            let ids = charts.map { $0.id }
            DispatchQueue.main.async { [weak self] in
                self?.activeChartIDs.subtract(ids)
            }
        }
        if jobs.isEmpty { return }

        generation += 1
        let gen = generation
        DispatchQueue.main.async { [weak self] in
            guard let self, self.generation == gen else { return }
            self.running = true
            self.done = 0
            self.total = jobs.count
        }
        var converted = 0
        var affected: [SongItem] = []
        var seen = Set<String>()
        for job in jobs {
            if generation != gen { break }  // キャンセル
            if VideoConvert.convertOne(assetPath: job.asset,
                                       processBox: processBox) != nil {
                converted += 1
                if seen.insert(job.chart.id).inserted {
                    affected.append(job.chart)
                }
            }
            DispatchQueue.main.async { [weak self] in
                guard let self, self.generation == gen else { return }
                self.done += 1
            }
        }
        let wasCancelled = generation != gen
        DispatchQueue.main.async { [weak self] in
            guard let self else { return }
            if self.generation == gen {
                self.running = false
                self.lastSummary = wasCancelled
                    ? L("動画変換: 中止しました")
                    : Lf("動画変換: %d/%d 件",
                         Int32(converted), Int32(jobs.count))
            }
        }
        if wasCancelled || affected.isEmpty { return }
        // 変換できた譜面は .nogif を解除し、プレビュー生成へ連鎖
        for chart in affected {
            _ = fuekey169_preview_clear_ng(chart.id,
                                           AppSettings.cacheDir)
        }
        DispatchQueue.main.async { [weak self] in
            self?.chainGenerate(charts: affected, attemptsLeft: 30)
        }
    }

    /// プレビュー生成が実行中だと generateMissing は受け付け
    /// ないため、空くまで少し待ってから連鎖させる
    private func chainGenerate(charts: [SongItem], attemptsLeft: Int) {
        if PreviewGenStore.shared.running, attemptsLeft > 0 {
            DispatchQueue.main.asyncAfter(deadline: .now() + 2) {
                [weak self] in
                self?.chainGenerate(charts: charts,
                                    attemptsLeft: attemptsLeft - 1)
            }
            return
        }
        PreviewGenStore.shared.generateMissing(charts: charts)
    }

    func cancel() {
        generation += 1
        running = false
        processBox.process?.terminate()
    }
}
