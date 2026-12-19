import CFuekeyCore
import CryptoKit
import Foundation

/// 曲名ロゴサムネイル（BGA 素材が無くサムネイルもプレビュー GIF も
/// 作れない曲向けのフォールバック、2026-12-09 本人決定で本実装）。
///
/// 生成は試作（assets/mock/title-logo-v5）と同一の Python スクリプト
/// （tools/logogen/make_title_logos.py、PIL + numpy、フォント21書体
/// 同梱）を外部プロセスで実行する方式。PIL 前提の生成を Swift/C で
/// 再実装すると試作との品質差が出るため、確実に同じ絵が出る同梱
/// ランタイム方式を選んだ（方式の詳細は tools/logogen 側の
/// ヘッダコメント参照）。
///   - 静止画 PNG: 通常サムネイルとして既存の解決に乗せる
///     （CoreLibrary.load のマッピング末尾）。
///   - アニメーション GIF: ホバー時のみ再生。既存のホバー GIF と
///     同じ作法で PreviewResolveQueue 上で解決し、生成キューの
///     末尾フォールバックとしても生成する（生成中チップ／
///     ステータス帯は PreviewGenStore.activeChartIDs 経由で
///     既存どおり効く）。
///   - 音声プレビューの扱い: ロゴ曲でも音声プレビューが解決できる
///     場合は従来どおりその同期ウィンドウで再生し、GIF は自前の
///     約2.9秒ループで独立に回る。音声が無い場合は GIF だけが
///     ホバー中ループし、ホバーを外すと止まる（既存のホバー
///     モデルの開始・停止にそのまま乗る）。
///   - 決定論: スクリプト側が SHA-256(タイトル|アーティスト) で
///     パターン・フォント・配色・アニメーション・映像飛びの
///     タイミングまで決める。同じ曲は常に同じロゴ・同じ動き。
///   - 対象は「土台 BGA イベントが実在ファイルを参照していない」
///     曲のみ（fuekey169_chart_has_base_bga）。既存サムネイルが
///     ある曲には触れない。
enum LogoGenTools {
    /// 生成ランタイム（python-build-standalone の CPython +
    /// Pillow/numpy）の python3。解決順は CoreVideoConvert の
    /// ffmpeg と同じ流儀: 環境変数 → アプリ同梱 → 開発パス。
    static var pythonPath: String? {
        let fm = FileManager.default
        if let env = ProcessInfo.processInfo
            .environment["FUEKEY169_LOGOGEN_PYTHON"],
           !env.isEmpty, fm.isExecutableFile(atPath: env) {
            return env
        }
        if let res = Bundle.main.resourcePath {
            let bundled = res + "/logogen-runtime/bin/python3"
            if fm.isExecutableFile(atPath: bundled) { return bundled }
        }
#if DEBUG || FUEKEY169_DEV_HOOKS
        let dev = NSHomeDirectory()
            + "/fuekey169-build/logogen-runtime/bin/python3"
        return fm.isExecutableFile(atPath: dev) ? dev : nil
#else
        return nil
#endif
    }

    /// 生成スクリプト本体（フォントはスクリプト隣の fonts/）。
    static var scriptPath: String? {
        let fm = FileManager.default
        if let env = ProcessInfo.processInfo
            .environment["FUEKEY169_LOGOGEN_SCRIPT"],
           !env.isEmpty, fm.fileExists(atPath: env) {
            return env
        }
        if let bundled = Bundle.main.path(
            forResource: "make_title_logos", ofType: "py",
            inDirectory: "logogen"),
           fm.fileExists(atPath: bundled) {
            return bundled
        }
#if DEBUG || FUEKEY169_DEV_HOOKS
        let dev = NSHomeDirectory()
            + "/fuekey169-build/fuekey169/tools/logogen/make_title_logos.py"
        return fm.fileExists(atPath: dev) ? dev : nil
#else
        return nil
#endif
    }

    static var isAvailable: Bool { pythonPath != nil && scriptPath != nil }
}

enum CoreLogo {
    static var logoDir: String { AppSettings.cacheDir + "/logos" }

    /// キャッシュキー = 譜面パスの SHA-256 先頭16桁。
    /// スクリプト側の決定論とは独立（こちらは置き場所の都合）
    static func cacheKey(chartPath: String) -> String {
        let digest = SHA256.hash(data: Data(chartPath.utf8))
        let hex = digest.map { String(format: "%02x", $0) }.joined()
        return String(hex.prefix(16))
    }

    static func pngPath(chartPath: String) -> String {
        logoDir + "/" + cacheKey(chartPath: chartPath) + ".png"
    }

    static func gifPath(chartPath: String) -> String {
        logoDir + "/" + cacheKey(chartPath: chartPath) + ".gif"
    }

    /// 生成済みの静止 PNG があればそのパス（無ければ nil）。
    /// ライブラリ読み込み時のサムネイル解決用（存在確認のみ）
    static func thumbnailCached(chartPath: String) -> String? {
        let p = pngPath(chartPath: chartPath)
        return FileManager.default.fileExists(atPath: p) ? p : nil
    }

    /// 生成済みのロゴ GIF があればそのパス（無ければ nil）
    static func gifCached(chartPath: String) -> String? {
        let p = gifPath(chartPath: chartPath)
        return FileManager.default.fileExists(atPath: p) ? p : nil
    }

    /// ロゴ対象曲か（土台 BGA 素材が無い）。C 側で譜面を解析する
    /// ので、呼び出しはバックグラウンド前提
    static func isLogoTarget(chartPath: String) -> Bool {
        chartPath.withCString { fuekey169_chart_has_base_bga($0) } == 0
    }

    /// PNG + GIF を生成する（ブロッキング。バックグラウンドの
    /// キューから呼ぶこと）。片方だけ欠けている場合は欠けた方
    /// だけを作る。120秒で見切る（通常は数秒）
    @discardableResult
    static func generate(chart: SongItem) -> Bool {
        let fm = FileManager.default
        let png = pngPath(chartPath: chart.id)
        let gif = gifPath(chartPath: chart.id)
        let needPng = !fm.fileExists(atPath: png)
        let needGif = !fm.fileExists(atPath: gif)
        if !needPng && !needGif { return true }
        guard let python = LogoGenTools.pythonPath,
              let script = LogoGenTools.scriptPath else { return false }
        try? fm.createDirectory(atPath: logoDir,
                                withIntermediateDirectories: true)
        // タイトル未設定の譜面はファイル名（拡張子なし）で作る
        let title = chart.title.isEmpty
            ? ((chart.id as NSString).lastPathComponent as NSString)
                .deletingPathExtension
            : chart.title
        var args = [script, "--title", title,
                    "--artist", chart.artist, "--genre", chart.genre]
        if needPng { args += ["--png", png] }
        if needGif { args += ["--gif", gif] }
        let proc = Process()
        proc.executableURL = URL(fileURLWithPath: python)
        proc.arguments = args
        proc.standardOutput = FileHandle.nullDevice
        proc.standardError = FileHandle.nullDevice
        do {
            try proc.run()
        } catch {
            return false
        }
        let deadline = Date().addingTimeInterval(120)
        while proc.isRunning && Date() < deadline {
            Thread.sleep(forTimeInterval: 0.05)
        }
        if proc.isRunning {
            proc.terminate()
            return false
        }
        guard proc.terminationStatus == 0 else { return false }
        if needPng && !fm.fileExists(atPath: png) { return false }
        if needGif && !fm.fileExists(atPath: gif) { return false }
        return true
    }

    /// ホバー用: キャッシュがあればそれを返し、無ければ対象曲の
    /// ときだけ生成して返す。対象外（BGA 素材あり）は nil
    static func gif(song: SongItem) -> String? {
        if let cached = gifCached(chartPath: song.id) { return cached }
        guard isLogoTarget(chartPath: song.id) else { return nil }
        return generate(chart: song) ? gifCached(chartPath: song.id) : nil
    }
}
