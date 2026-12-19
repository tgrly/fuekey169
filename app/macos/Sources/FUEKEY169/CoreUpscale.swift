import CFuekeyCore
import CryptoKit
import Foundation

/// アップスケール変換の実行モジュール（選曲タイル ⋯ メニュー用）。
///
/// 導線:
///   ⋯ メニュー「BGAをアップスケール」
///     → その譜面の BGA 素材（動画/静止画を自動判定）を C ブリッジで列挙
///     → 設定 upscale_mode が ON のとき、固定仕様（×2 /
///       realesr-animevideov3）で tools/upscale/upscale_convert.py を
///       子プロセスで起動して
///       バックグラウンド変換（ffmpeg 分解 → realesrgan-ncnn-vulkan
///       → H.264 再エンコード。静止画は realesrgan を直接適用）
///     → 出力は Application Support/FUEKEY169/cache/upscale/ へ、
///       upscale_cached.py と同じ命名
///       {stem}__{model}__x{scale}__{sha256先頭16}.mp4（静止画は .png）
///       で置き、.json メタデータも併せて残す
///
/// ゲーム側（movie.c）は、AppSettings.loadConfig がブリッジ API
/// （fuekey169_set_upscale_cache_dir）で知らせた上記キャッシュ
/// フォルダを最優先で探索するので、変換済みの曲は次のプレイから
/// 自動的にキャッシュ映像で再生される。
///
/// 変換済みの判定は「現在の設定（倍率・モデル）に対応する
/// キャッシュファイルが全素材ぶん実在するか」で行い、変換済みの
/// 曲は再変換しない。

/// モデル選択（config の upscale_model）→ ncnn モデル名と
/// キャッシュ名への対応。x4plus 系は倍率が ×4 固定。
struct UpscaleModelSpec {
    let ncnnName: String
    let cacheName: String
    let fixedScale: Int? // nil なら設定の倍率を使う

    static func spec(for model: Int) -> UpscaleModelSpec {
        switch model {
        case 1:
            return UpscaleModelSpec(ncnnName: "realesrgan-x4plus-anime",
                                    cacheName: "realesrgan-x4plus-anime",
                                    fixedScale: 4)
        case 2:
            return UpscaleModelSpec(ncnnName: "realesrgan-x4plus",
                                    cacheName: "realesrgan-x4plus",
                                    fixedScale: 4)
        default:
            return UpscaleModelSpec(ncnnName: "realesr-animevideov3",
                                    cacheName: "realesr-animevideov3",
                                    fixedScale: nil)
        }
    }
}

/// 変換に使う外部ツールの解決。配布形態では .app 同梱版
/// （ffmpeg / realesrgan / logogen-runtime の python3）で完結し、
/// ユーザーの追加インストールは不要。解決順は環境変数 →
/// .app 同梱 → 開発機の既知パスの順。
enum UpscaleTools {
    static var cacheDir: String { AppSettings.cacheDir + "/upscale" }

    private static func resolve(envKey: String,
                                candidates: [String]) -> String? {
        let env = ProcessInfo.processInfo.environment[envKey] ?? ""
        if !env.isEmpty, FileManager.default.isExecutableFile(atPath: env) {
            return env
        }
        return candidates.first {
            FileManager.default.isExecutableFile(atPath: $0)
        }
    }

    /// 変換スクリプト: 環境変数 → .app 同梱（Resources）→
    /// Air 上の開発ツリー（~/fuekey169-build/fuekey169）の順
    static var scriptPath: String? {
        if let bundled = Bundle.main.path(forResource: "upscale_convert",
                                          ofType: "py") {
            return bundled
        }
#if DEBUG || FUEKEY169_DEV_HOOKS
        return resolve(envKey: "FUEKEY169_UPSCALE_SCRIPT", candidates: [
            NSHomeDirectory()
                + "/fuekey169-build/fuekey169/tools/upscale/upscale_convert.py",
        ])
#else
        return resolve(envKey: "FUEKEY169_UPSCALE_SCRIPT", candidates: [])
#endif
    }

    /// ffmpeg: 環境変数 → .app 同梱（Resources/ffmpeg、LGPL
    /// ビルド）→ 開発機の既知パスの順。同梱版は
    /// h264_videotoolbox 前提の引数で呼ぶため、外部の
    /// ffmpeg より同梱版を優先する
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
        var candidates: [String] = []
#if DEBUG || FUEKEY169_DEV_HOOKS
        candidates.append(
            NSHomeDirectory() + "/fuekey169-build/realesrgan/ffmpeg-mac")
#endif
        candidates += ["/opt/homebrew/bin/ffmpeg",
                       "/usr/local/bin/ffmpeg"]
        return resolve(envKey: "FUEKEY169_FFMPEG",
                       candidates: candidates)
    }

    /// realesrgan-ncnn-vulkan: 環境変数 → .app 同梱
    /// （Resources/realesrgan/、モデルはバイナリ隣の models/）
    /// → 開発機の既知パスの順
    static var realesrganPath: String? {
        let env = ProcessInfo.processInfo
            .environment["FUEKEY169_REALESRGAN"] ?? ""
        if !env.isEmpty,
           FileManager.default.isExecutableFile(atPath: env) {
            return env
        }
        if let res = Bundle.main.resourcePath {
            let bundled = res + "/realesrgan/realesrgan-ncnn-vulkan"
            if FileManager.default.isExecutableFile(atPath: bundled) {
                return bundled
            }
        }
        var candidates: [String] = []
#if DEBUG || FUEKEY169_DEV_HOOKS
        candidates.append(
            NSHomeDirectory()
                + "/fuekey169-build/realesrgan/extracted/realesrgan-ncnn-vulkan")
#endif
        candidates += ["/opt/homebrew/bin/realesrgan-ncnn-vulkan",
                       "/usr/local/bin/realesrgan-ncnn-vulkan"]
        return resolve(envKey: "FUEKEY169_REALESRGAN",
                       candidates: candidates)
    }

    /// 変換スクリプト実行用 python3: .app 同梱の
    /// logogen-runtime を優先する（素の Mac では
    /// /usr/bin/python3 が CLT インストール誘導のスタブで
    /// 実行できないため）。同梱が無い開発環境では
    /// システムの python3 に落ちる
    static var pythonPath: String {
        if let res = Bundle.main.resourcePath {
            let bundled = res + "/logogen-runtime/bin/python3"
            if FileManager.default.isExecutableFile(atPath: bundled) {
                return bundled
            }
        }
        return FileManager.default.isExecutableFile(atPath: "/usr/bin/python3")
            ? "/usr/bin/python3" : "/usr/local/bin/python3"
    }

    /// 変換に必要な道具が揃っているか（メニューの有効/無効表示用）
    static var isAvailable: Bool {
        scriptPath != nil && ffmpegPath != nil && realesrganPath != nil
    }
}

/// 1素材ぶんの変換先キャッシュパス（upscale_cached.py と同じ規則）。
enum UpscaleCache {
    /// ファイル全体の SHA-256（16進）。大きめの動画でも
    /// ストリーム読みで処理する
    static func sha256Hex(ofFile path: String) -> String? {
        guard let handle = FileHandle(forReadingAtPath: path) else {
            return nil
        }
        defer { try? handle.close() }
        var hasher = SHA256()
        while true {
            let data = handle.readData(ofLength: 1 << 20)
            if data.isEmpty { break }
            hasher.update(data: data)
        }
        return hasher.finalize().map { String(format: "%02x", $0) }
            .joined()
    }

    static func cachePath(assetPath: String, isMovie: Bool,
                          spec: UpscaleModelSpec, scale: Int) -> String? {
        guard let digest = sha256Hex(ofFile: assetPath) else { return nil }
        let stem = (assetPath as NSString).lastPathComponent
        let base = (stem as NSString).deletingPathExtension
        let ext = isMovie ? "mp4" : "png"
        let name = "\(base)__\(spec.cacheName)__x\(scale)__"
            + "\(digest.prefix(16)).\(ext)"
        return UpscaleTools.cacheDir + "/" + name
    }

    static func exists(_ path: String) -> Bool {
        var isDir: ObjCBool = false
        guard FileManager.default.fileExists(atPath: path,
                                              isDirectory: &isDir),
              !isDir.boolValue,
              let attrs = try? FileManager.default
                .attributesOfItem(atPath: path),
              let size = attrs[.size] as? NSNumber
        else { return false }
        return size.int64Value > 0
    }

    /// upscale_cached.py と同じ形の .json メタデータを書く
    static func writeMeta(cachePath: String, sourcePath: String,
                          spec: UpscaleModelSpec, scale: Int,
                          convertSec: Double) {
        guard let digest = sha256Hex(ofFile: sourcePath) else { return }
        let f = ISO8601DateFormatter()
        let meta: [String: Any] = [
            "source": sourcePath,
            "sha256": digest,
            "model": spec.cacheName,
            "scale": scale,
            "cache_file": (cachePath as NSString).lastPathComponent,
            "produced_by": "FUEKEY169 app (upscale_convert.py)",
            "created_at": f.string(from: Date()),
            "convert_sec": (convertSec * 100).rounded() / 100,
        ]
        if let data = try? JSONSerialization.data(
            withJSONObject: meta, options: [.prettyPrinted, .sortedKeys]) {
            try? data.write(to: URL(fileURLWithPath: cachePath + ".json"))
        }
    }
}

/// 譜面の BGA 素材（Cブリッジ fuekey169_bga_assets_* の Swift 表現）。
struct BgaAsset {
    let path: String
    let isMovie: Bool
}

enum CoreUpscale {
    /// 譜面の BGA 素材を列挙する（パースを伴うのでバック
    /// グラウンドから呼ぶこと）
    static func assets(chartPath: String) -> [BgaAsset] {
        let n = fuekey169_bga_assets_load(chartPath)
        guard n > 0 else {
            fuekey169_bga_assets_release()
            return []
        }
        var result: [BgaAsset] = []
        for i in 0..<Int(n) {
            guard let a = fuekey169_bga_asset_at(Int32(i)) else { continue }
            result.append(BgaAsset(path: String(cString: a.pointee.path),
                                   isMovie: a.pointee.is_movie != 0))
        }
        fuekey169_bga_assets_release()
        return result
    }
}

/// 変換状態のストア。LibraryView が所有し、タイルへ配る。
/// 状態は「変換中（進捗）」「失敗（理由）」だけを保持し、
/// 「変換済み」はキャッシュの実在から都度判定する（設定が
/// 変われば自動的に未変換へ戻る）。
final class UpscaleStore: ObservableObject {
    @Published private(set) var progress: [String: Double] = [:]
    @Published private(set) var failures: [String: String] = [:]
    @Published private(set) var convertedCharts: Set<String> = []

    private var checkedSignature: [String: String] = [:]
    private let queue = DispatchQueue(label: "fuekey169.upscale",
                                      qos: .utility)

    init() {
        // 設定画面でキャッシュを削除したら「変換済み」判定を
        // 捨てる（タイルの AI バッジが実在しないキャッシュを
        // 指したままにならないように。2026-12-10 キャッシュ削除）
        NotificationCenter.default.addObserver(
            forName: .fuekeyCacheCleared, object: nil, queue: .main
        ) { [weak self] _ in
            self?.checkedSignature = [:]
            self?.convertedCharts = []
        }
    }

    /// 変換倍率・モデルは固定（2026-12-08 本人指示で設定は
    /// ON/OFF のみ。動画／静止画の別は素材列挙時に自動判定
    /// される）。倍率 ×2、モデルは realesr-animevideov3
    var settingsScale: Int { AppSettings.upscaleMode != 0 ? 2 : 0 }
    var currentSpec: UpscaleModelSpec {
        UpscaleModelSpec.spec(for: 0)
    }
    /// 実際に使う倍率（x4plus 系は ×4 固定）
    var effectiveScale: Int {
        currentSpec.fixedScale ?? settingsScale
    }

    func isConverting(_ chartPath: String) -> Bool {
        progress[chartPath] != nil
    }

    func isConverted(_ chartPath: String) -> Bool {
        convertedCharts.contains(chartPath)
    }

    /// タイル表示時の状態確認（ハッシュ計算を伴うのでバック
    /// グラウンド。同じ設定では1回だけ調べる）
    func refresh(chartPath: String) {
        let sig = "\(settingsScale)"
        guard settingsScale != 0,
              checkedSignature[chartPath] != sig,
              progress[chartPath] == nil
        else { return }
        checkedSignature[chartPath] = sig
        queue.async { [weak self] in
            guard let self else { return }
            let done = self.allCached(chartPath: chartPath)
            DispatchQueue.main.async {
                if done {
                    self.convertedCharts.insert(chartPath)
                } else {
                    self.convertedCharts.remove(chartPath)
                }
            }
        }
    }

    /// 全素材ぶんのキャッシュが現在の設定で揃っているか
    func allCached(chartPath: String) -> Bool {
        let scale = effectiveScale
        guard scale != 0 else { return false }
        let spec = currentSpec
        let assets = CoreUpscale.assets(chartPath: chartPath)
        guard !assets.isEmpty else { return false }
        return assets.allSatisfy { asset in
            guard let cp = UpscaleCache.cachePath(
                assetPath: asset.path, isMovie: asset.isMovie,
                spec: spec, scale: scale)
            else { return false }
            return UpscaleCache.exists(cp)
        }
    }

    /// 変換を開始する。変換中の曲は無視し、変換済みの素材は
    /// スキップする（再変換しない）。completion は成否と経過秒・
    /// 変換した素材数を返す（開発用フックのログ用）。
    func convert(chartPath: String,
                 completion: ((Bool, Double, Int) -> Void)? = nil) {
        guard progress[chartPath] == nil else {
            completion?(false, 0, 0)
            return
        }
        let scale = effectiveScale
        guard scale != 0 else {
            completion?(false, 0, 0)
            return
        }
        guard let script = UpscaleTools.scriptPath,
              let ffmpeg = UpscaleTools.ffmpegPath,
              let realesrgan = UpscaleTools.realesrganPath
        else {
            failures[chartPath] = L("変換ツールが見つかりません")
            completion?(false, 0, 0)
            return
        }
        let spec = currentSpec
        failures[chartPath] = nil
        progress[chartPath] = 0

        queue.async { [weak self] in
            guard let self else { return }
            let t0 = Date()
            let assets = CoreUpscale.assets(chartPath: chartPath)
            var convertedCount = 0
            var ok = !assets.isEmpty
            if ok {
                for (idx, asset) in assets.enumerated() {
                    guard let cp = UpscaleCache.cachePath(
                        assetPath: asset.path, isMovie: asset.isMovie,
                        spec: spec, scale: scale)
                    else { ok = false; break }
                    if UpscaleCache.exists(cp) { continue } // 変換済み
                    let base = Double(idx) / Double(assets.count)
                    let span = 1.0 / Double(assets.count)
                    let assetStart = Date()
                    let success = self.runConverter(
                        script: script, ffmpeg: ffmpeg,
                        realesrgan: realesrgan, asset: asset,
                        spec: spec, scale: scale, outPath: cp
                    ) { frac in
                        DispatchQueue.main.async {
                            self.progress[chartPath] = base + span * frac
                        }
                    }
                    if !success {
                        ok = false
                        DispatchQueue.main.async {
                            self.failures[chartPath] =
                                L("変換に失敗しました")
                        }
                        break
                    }
                    UpscaleCache.writeMeta(
                        cachePath: cp, sourcePath: asset.path,
                        spec: spec, scale: scale,
                        convertSec: Date().timeIntervalSince(assetStart))
                    convertedCount += 1
                }
            }
            let elapsed = Date().timeIntervalSince(t0)
            DispatchQueue.main.async {
                self.progress[chartPath] = nil
                if ok { self.convertedCharts.insert(chartPath) }
                completion?(ok, elapsed, convertedCount)
            }
        }
    }

    /// upscale_convert.py を1素材ぶん実行する。stdout の
    /// PROGRESS 行を進捗コールバックへ流す。成功で true。
    private func runConverter(script: String, ffmpeg: String,
                              realesrgan: String, asset: BgaAsset,
                              spec: UpscaleModelSpec, scale: Int,
                              outPath: String,
                              onProgress: @escaping (Double) -> Void) -> Bool {
        let proc = Process()
        proc.executableURL = URL(fileURLWithPath: UpscaleTools.pythonPath)
        proc.arguments = [
            script,
            "--input", asset.path,
            "--kind", asset.isMovie ? "video" : "image",
            "--ncnn-model", spec.ncnnName,
            "--scale", String(scale),
            "--out", outPath,
            "--ffmpeg", ffmpeg,
            "--realesrgan", realesrgan,
        ]
        let outPipe = Pipe()
        proc.standardOutput = outPipe
        proc.standardError = Pipe()
        do {
            try proc.run()
        } catch {
            return false
        }
        // PROGRESS 行を逐次読む（パイプが詰まらないように）
        let handle = outPipe.fileHandleForReading
        var buffer = Data()
        while true {
            let chunk = handle.availableData
            if chunk.isEmpty { break }
            buffer.append(chunk)
            while let nl = buffer.firstIndex(of: 0x0A) {
                let lineData = buffer.subdata(in: 0..<nl)
                buffer.removeSubrange(0...nl)
                guard let line = String(data: lineData, encoding: .utf8)
                else { continue }
                if line.hasPrefix("PROGRESS "),
                   let v = Double(line.dropFirst("PROGRESS ".count)) {
                    onProgress(v)
                }
            }
        }
        proc.waitUntilExit()
        return proc.terminationStatus == 0 && UpscaleCache.exists(outPath)
    }

    // MARK: - 開発用フック（SSH 経由の通し確認）

#if DEBUG || FUEKEY169_DEV_HOOKS
    /// 環境変数 FUEKEY169_UPSCALE_CHART があれば、その譜面の変換を
    /// 開始し、経過を FUEKEY169_UPSCALE_LOG（無ければ標準出力）へ
    /// 残す。変換済みなら即 SKIP を記録して終わる。
    static func devConvertIfRequested(store: UpscaleStore) {
        let env = ProcessInfo.processInfo.environment
        guard let chart = env["FUEKEY169_UPSCALE_CHART"], !chart.isEmpty
        else { return }
        let logPath = env["FUEKEY169_UPSCALE_LOG"] ?? ""
        func log(_ line: String) {
            let text = line + "\n"
            if !logPath.isEmpty {
                if let h = FileHandle(forWritingAtPath: logPath) {
                    h.seekToEndOfFile()
                    h.write(Data(text.utf8))
                    try? h.close()
                } else {
                    try? text.write(toFile: logPath, atomically: true,
                                    encoding: .utf8)
                }
            }
            FileHandle.standardOutput.write(Data(text.utf8))
        }
        log("UPSCALE-DEV start chart=\(chart) scale=\(store.effectiveScale)"
            + " model=\(store.currentSpec.cacheName)")
        if store.allCached(chartPath: chart) {
            log("UPSCALE-DEV SKIP already-converted")
            return
        }
        store.convert(chartPath: chart) { ok, elapsed, count in
            log(String(format: "UPSCALE-DEV %@ elapsed=%.1f converted=%d",
                       ok ? "DONE" : "FAILED", elapsed, count))
        }
    }
#else
    /// 配布ビルドでは開発用アップスケール確認は無効（何もしない）
    static func devConvertIfRequested(store: UpscaleStore) {}
#endif
}
