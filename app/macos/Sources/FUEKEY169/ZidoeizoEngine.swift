import CFuekeyCore
import CoreGraphics
import Darwin
import Foundation
import ImageIO
import JavaScriptCore

/// BGA 無し譜面への zidoeizo 生成映像（リアルタイム描画）。
///
/// zidoeizo の JS（tools/zidoeizo/js、無改変）を JavaScriptCore 上で実行し、
/// Canvas 2D シム（ZidoeizoCanvas.swift）へ 1 フレームずつ描画する。
/// エンジン座標系は 1080x1080 固定（engine.js の S=1080）で、実ピクセル
/// 辺長 size へのスケーリングはメインサーフェスの logicalSize が行う。
/// パラメータ組み立ては tools/zidoeizo/host.js（Playlist モード準拠）。
///
/// 使い方:
///   let session = try ZidoeizoLiveSession(request: req, size: 720)
///   try session.renderFrame(tSec: chartTimeSec)
///   session.withPixels { ptr, w, h, pitch in ... }  // テクスチャ転送等
///
/// スレッド契約: 1 セッションは単一スレッド（描画キュー）から使うこと。
/// 複数セッションの同時存在は可能だが、JS 実行（init / renderFrame /
/// deinit）は内部ロックで全セッション直列化される。setTimeout キューの
/// グローバル参照も JS 実行のたびに自セッションのものへ差し替えるため、
/// セッション同士で混ざらない。withPixels はロックを取らないので、
/// renderFrame と同じスレッドから呼ぶこと。

struct ZidoeizoRequest {
    var title: String
    var artist: String
    var genre: String
    var bpm: Double          // 主BPM
    var durationSec: Double
    var seed: Int            // 200000〜299999（呼び出し側がランダムに決める）
    var coverPath: String?   // stagefile画像パス（無ければnil）
    var structureJSON: String // 下記形式
    var onsetsMs: [Int]      // ノート+BGM発音時刻（疑似波形用）
}

enum ZidoeizoError: LocalizedError {
    case resourcesNotFound(String)
    case scriptError(String)
    case invalidRequest(String)

    var errorDescription: String? {
        switch self {
        case .resourcesNotFound(let m):
            return "zidoeizo リソースが見つかりません: \(m)"
        case .scriptError(let m):
            return "zidoeizo JS エラー: \(m)"
        case .invalidRequest(let m):
            return "生成リクエストが不正です: \(m)"
        }
    }
}

/// リソース解決。流儀は CoreUpscale / CoreLogo と同じ:
/// 環境変数 → .app 同梱（Resources/zidoeizo）→ 開発ツリー。
/// 開発ツリー探索は開発ビルド（DEBUG または
/// FUEKEY169_DEV_HOOKS 定義時）のみで、配布ビルドでは
/// 同梱リソースだけを使う。
/// レイアウト（同梱・環境変数指定時）:
///   <dir>/host.js, <dir>/js/*.js, <dir>/fonts/*.ttf
/// 開発ツリーでは tools/zidoeizo/{host.js,js/} と assets/fonts/gb。
struct ZidoeizoResources {
    var hostJSPath: String
    var jsDir: String
    var fontsDir: String

    static let scriptNames = [
        "fonts.js", "engine.js",
        "set01-extra.js", "set02-typography.js", "set03-brush.js",
        "set04-glitch.js", "set05-bg-shapes.js", "set06-composition.js",
        "set07-space.js", "set08-op-art.js", "set09-city.js",
        "set10-generative.js", "set11-overlays.js", "set12-scenes.js",
        "playlist-colors.js",
    ]

    /// JS ソースのメモリキャッシュ（パス → 内容）。プレイの
    /// たびに15本のスクリプトをディスクから読み直さない。
    /// setup は jsLock 下で直列化されるためロックは不要
    private static var sourceCache: [String: String] = [:]

    static func source(at path: String) -> String? {
        if let cached = sourceCache[path] { return cached }
        guard let source = try? String(
            contentsOfFile: path, encoding: .utf8) else {
            return nil
        }
        sourceCache[path] = source
        return source
    }

    private static func bundledLayout(_ dir: String)
        -> ZidoeizoResources? {
        let fm = FileManager.default
        let host = dir + "/host.js"
        let js = dir + "/js"
        let fonts = dir + "/fonts"
        guard fm.fileExists(atPath: host),
              fm.fileExists(atPath: js + "/engine.js"),
              fm.fileExists(atPath: fonts) else { return nil }
        return ZidoeizoResources(
            hostJSPath: host, jsDir: js, fontsDir: fonts)
    }

#if DEBUG || FUEKEY169_DEV_HOOKS
    private static func devLayout(_ root: String) -> ZidoeizoResources? {
        let fm = FileManager.default
        let host = root + "/tools/zidoeizo/host.js"
        let js = root + "/tools/zidoeizo/js"
        let fonts = root + "/assets/fonts/gb"
        guard fm.fileExists(atPath: host),
              fm.fileExists(atPath: js + "/engine.js"),
              fm.fileExists(atPath: fonts) else { return nil }
        return ZidoeizoResources(
            hostJSPath: host, jsDir: js, fontsDir: fonts)
    }
#endif

    static func resolve() -> ZidoeizoResources? {
        if let env = ProcessInfo.processInfo
            .environment["FUEKEY169_ZIDOEIZO_DIR"], !env.isEmpty {
            if let r = bundledLayout(env) { return r }
#if DEBUG || FUEKEY169_DEV_HOOKS
            if let r = devLayout(env) { return r }
#endif
        }
        if let res = Bundle.main.resourcePath,
           let r = bundledLayout(res + "/zidoeizo") {
            return r
        }
#if DEBUG || FUEKEY169_DEV_HOOKS
        let home = NSHomeDirectory()
        for root in [
            home + "/fuekey169-build/fuekey169",
            home + "/workspace/projects/fuekey169",
        ] {
            if let r = devLayout(root) { return r }
        }
#endif
        return nil
    }
}

/// setTimeout スタブのキュー。cover マスクの事前生成用で、
/// setup 後に Swift 側から同期的に消化する。
final class ZidoeizoTimerQueue {
    struct Entry {
        var function: JSValueRef
        var args: [JSValueRef]
    }
    var entries: [Entry] = []
    let jsContext: JSContextRef

    init(jsContext: JSContextRef) {
        self.jsContext = jsContext
    }

    func enqueue(function: JSValueRef, args: [JSValueRef]) {
        JSValueProtect(jsContext, function)
        for arg in args { JSValueProtect(jsContext, arg) }
        entries.append(Entry(function: function, args: args))
    }

    /// 残りを実行せず捨てる（protect を外す）
    func discard() {
        for entry in entries {
            JSValueUnprotect(jsContext, entry.function)
            for arg in entry.args {
                JSValueUnprotect(jsContext, arg)
            }
        }
        entries.removeAll()
    }

    /// キューが空になるまで（上限付きで）実行する
    func drain(limit: Int = 256) throws {
        var ran = 0
        while !entries.isEmpty, ran < limit {
            let entry = entries.removeFirst()
            ran += 1
            var args: [JSValueRef?] = entry.args.map { $0 }
            var exception: JSValueRef?
            _ = JSObjectCallAsFunction(
                jsContext,
                JSValueToObject(jsContext, entry.function, nil),
                nil, args.count, &args, &exception)
            JSValueUnprotect(jsContext, entry.function)
            for arg in entry.args {
                JSValueUnprotect(jsContext, arg)
            }
            if let exception {
                // 例外時も残りの protect を外してから投げる
                discard()
                throw ZidoeizoError.scriptError(
                    ZidoeizoLiveSession.describeException(
                        jsContext, exception))
            }
        }
        // 上限を超えた分は捨てる（マスクは必要時に同期生成される）
        discard()
    }
}

/// setTimeout / console のコールバックが参照する現在のキュー。
/// JS 実行は ZidoeizoLiveSession.jsLock で直列化され、実行のたびに
/// 自セッションのキューへ差し替えるため単一でよい。
private var zidoeizoCurrentTimers: ZidoeizoTimerQueue?

private func zidoeizoSetTimeout(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int,
    _ args: UnsafePointer<JSValueRef?>?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? {
    guard let ctx, let queue = zidoeizoCurrentTimers,
          let fn = ZidoeizoJS.arg(args, count, 0),
          JSValueIsObject(ctx, fn),
          let fnObject = JSValueToObject(ctx, fn, nil),
          JSObjectIsFunction(ctx, fnObject) else {
        return ctx.map { JSValueMakeNumber($0, 0) }
    }
    var rest: [JSValueRef] = []
    if count > 2 {
        for i in 2..<count {
            if let v = ZidoeizoJS.arg(args, count, i) { rest.append(v) }
        }
    }
    queue.enqueue(function: fn, args: rest)
    return JSValueMakeNumber(ctx, 0)
}

private func zidoeizoClearTimeout(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int,
    _ args: UnsafePointer<JSValueRef?>?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? {
    ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoConsoleLog(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int,
    _ args: UnsafePointer<JSValueRef?>?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? {
    guard let ctx else { return nil }
    var parts: [String] = []
    for i in 0..<count {
        parts.append(
            ZidoeizoJS.toString(ctx, ZidoeizoJS.arg(args, count, i))
                ?? "")
    }
    fuekey169_shell_log("[zidoeizo] " + parts.joined(separator: " "))
    return JSValueMakeUndefined(ctx)
}

/// リアルタイム描画セッション。1 曲ぶんの JSC コンテキストと
/// host インスタンスを保持し、renderFrame(tSec:) でその時刻の
/// フレームを size x size のバッファへ描く。
final class ZidoeizoLiveSession {
    /// エンジンの論理座標辺長（engine.js の S）
    static let logicalSize = 1080

    /// 全セッション共通の JS 実行ロック。init / renderFrame / deinit を
    /// 直列化し、グローバルなタイマーキュー参照の差し替えを安全にする。
    private static let jsLock = NSLock()
    private static let fonts = ZidoeizoFonts()

    /// 実ピクセル辺長（1:1）
    let size: Int
    private let surface: ZidoeizoSurface
    private var coverSurface: ZidoeizoSurface?

    private var ctx: JSGlobalContextRef?
    private var timers: ZidoeizoTimerQueue?
    private var canvasObject: JSObjectRef?
    private var coverObject: JSObjectRef?
    private var hostValue: JSValueRef?
    private var hostInstance: JSObjectRef?
    private var renderFunction: JSObjectRef?
    /// 直近フレームの描画時間（ms）。テキスト面積予算の適応に使う
    private var lastRenderMs: Double = 0
    /// テキスト面積予算を半減中かと、軽いフレームの連続数。
    /// 1フレームの実測だけで切り替えると半減→軽い→通常→
    /// 重いと発振してテキストが点滅するため、復帰には
    /// 軽いフレームの連続を要求する（ヒステリシス）
    private var reducedTextBudget = false
    private var lightFrameStreak = 0

    /// JSC コンテキスト生成・スクリプト評価・host 生成・cover 取り込み・
    /// タイマー消化（cover マスク事前生成）までをここで行う。
    /// 重いので描画開始前にバックグラウンドで作ること。
    init(request: ZidoeizoRequest, size: Int) throws {
        guard request.bpm > 0, request.durationSec > 0 else {
            throw ZidoeizoError.invalidRequest(
                "bpm=\(request.bpm) duration=\(request.durationSec)")
        }
        guard size >= 1, size <= 4096 else {
            throw ZidoeizoError.invalidRequest("size=\(size)")
        }
        self.size = size
        surface = ZidoeizoSurface(
            width: size, height: size, fonts: Self.fonts,
            logicalSize: Self.logicalSize)
        Self.jsLock.lock()
        defer { Self.jsLock.unlock() }
        do {
            try setup(request: request)
        } catch {
            cleanupLocked()
            throw error
        }
    }

    deinit {
        Self.jsLock.lock()
        cleanupLocked()
        Self.jsLock.unlock()
    }

    /// jsLock 保持中に呼ぶ。冪等。
    private func cleanupLocked() {
        if let timers, zidoeizoCurrentTimers === timers {
            zidoeizoCurrentTimers = nil
        }
        if let ctx {
            timers?.discard()
            if let renderFunction {
                JSValueUnprotect(ctx, renderFunction)
            }
            if let hostValue { JSValueUnprotect(ctx, hostValue) }
            if let canvasObject { JSValueUnprotect(ctx, canvasObject) }
            if let coverObject { JSValueUnprotect(ctx, coverObject) }
            JSGlobalContextRelease(ctx)
        }
        ctx = nil
        timers = nil
        canvasObject = nil
        coverObject = nil
        hostValue = nil
        hostInstance = nil
        renderFunction = nil
        coverSurface = nil
    }

    static func describeException(_ ctx: JSContextRef,
                                  _ exception: JSValueRef) -> String {
        var message = ZidoeizoJS.toString(ctx, exception) ?? "unknown"
        if JSValueIsObject(ctx, exception),
           let object = JSValueToObject(ctx, exception, nil),
           let stack = ZidoeizoJS.getProperty(ctx, object, "stack"),
           let stackString = ZidoeizoJS.toString(ctx, stack),
           !stackString.isEmpty {
            message += "\n" + stackString
        }
        return message
    }

    private static func evaluate(_ ctx: JSGlobalContextRef,
                                 source: String, name: String) throws {
        guard let script = JSStringCreateWithUTF8CString(source) else {
            throw ZidoeizoError.scriptError("\(name): 文字列化に失敗")
        }
        defer { JSStringRelease(script) }
        let url = JSStringCreateWithUTF8CString(name)
        defer { if let url { JSStringRelease(url) } }
        var exception: JSValueRef?
        _ = JSEvaluateScript(ctx, script, nil, url, 1, &exception)
        if let exception {
            throw ZidoeizoError.scriptError(
                "\(name): " + describeException(ctx, exception))
        }
    }

    private static func loadCover(path: String?,
                                  fonts: ZidoeizoFonts)
        -> ZidoeizoSurface? {
        guard let path, !path.isEmpty else { return nil }
        let url = URL(fileURLWithPath: path)
        // フル解像度展開を避け、サムネイル生成で長辺1024へ
        // 直接縮小する（EXIF 回転も反映）
        guard let source = CGImageSourceCreateWithURL(
            url as CFURL, nil),
              let image = CGImageSourceCreateThumbnailAtIndex(
                source, 0, [
                    kCGImageSourceCreateThumbnailFromImageAlways: true,
                    kCGImageSourceCreateThumbnailWithTransform: true,
                    kCGImageSourceThumbnailMaxPixelSize: 1024,
                ] as CFDictionary) else { return nil }
        // 長辺 1024 まで縮小（マスク生成は 360 角しか使わない）
        let maxSide = 1024
        var w = image.width
        var h = image.height
        guard w > 0, h > 0 else { return nil }
        if max(w, h) > maxSide {
            let scale = Double(maxSide) / Double(max(w, h))
            w = max(1, Int(Double(w) * scale))
            h = max(1, Int(Double(h) * scale))
        }
        // cover は論理スケールなし（実寸のまま JS へ渡す）
        let surface = ZidoeizoSurface(
            width: w, height: h, fonts: fonts)
        surface.drawNativeImage(
            image, in: CGRect(x: 0, y: 0, width: w, height: h))
        return surface
    }

    /// jsLock 保持中に呼ぶ
    private func setup(request req: ZidoeizoRequest) throws {
        guard let resources = ZidoeizoResources.resolve() else {
            throw ZidoeizoError.resourcesNotFound(
                "FUEKEY169_ZIDOEIZO_DIR / Resources/zidoeizo / "
                    + "開発ツリーのいずれにもありません")
        }
        let availableFonts = Self.fonts.register(
            fontsDir: resources.fontsDir)
        guard !availableFonts.isEmpty else {
            throw ZidoeizoError.resourcesNotFound(
                "フォントが1件も登録できません: "
                    + resources.fontsDir)
        }
        Self.fonts.warmup()

        guard let ctx = JSGlobalContextCreate(nil) else {
            throw ZidoeizoError.scriptError(
                "JSGlobalContextCreate に失敗")
        }
        self.ctx = ctx
        guard let global = JSContextGetGlobalObject(ctx) else {
            throw ZidoeizoError.scriptError("global object がありません")
        }

        // グローバル環境: self / window / setTimeout / console
        ZidoeizoJS.setProperty(ctx, global, "self", global)
        ZidoeizoJS.setProperty(ctx, global, "window", global)
        let timers = ZidoeizoTimerQueue(jsContext: ctx)
        self.timers = timers
        let previousTimers = zidoeizoCurrentTimers
        zidoeizoCurrentTimers = timers
        defer { zidoeizoCurrentTimers = previousTimers }
        func installFunction(
            _ name: String,
            _ callback: JSObjectCallAsFunctionCallback,
            on object: JSObjectRef
        ) {
            let nameString = JSStringCreateWithUTF8CString(name)
            defer {
                if let nameString { JSStringRelease(nameString) }
            }
            if let fn = JSObjectMakeFunctionWithCallback(
                ctx, nameString, callback) {
                ZidoeizoJS.setProperty(ctx, object, name, fn)
            }
        }
        installFunction("setTimeout", zidoeizoSetTimeout, on: global)
        installFunction(
            "clearTimeout", zidoeizoClearTimeout, on: global)
        if let console = ZidoeizoJS.plainObject(ctx) {
            for name in ["log", "info", "warn", "error", "debug"] {
                installFunction(name, zidoeizoConsoleLog, on: console)
            }
            ZidoeizoJS.setProperty(ctx, global, "console", console)
        }
        ZidoeizoJS.install(into: ctx, fonts: Self.fonts)

        // zidoeizo スクリプト群＋host を順に評価する
        for name in ZidoeizoResources.scriptNames {
            let path = resources.jsDir + "/" + name
            guard let source = ZidoeizoResources.source(at: path)
            else {
                throw ZidoeizoError.resourcesNotFound(path)
            }
            try Self.evaluate(ctx, source: source, name: name)
        }
        guard let hostSource = ZidoeizoResources.source(
            at: resources.hostJSPath) else {
            throw ZidoeizoError.resourcesNotFound(
                resources.hostJSPath)
        }
        try Self.evaluate(ctx, source: hostSource, name: "host.js")

        // 入力 JSON を組み立てる
        let structure: Any
        if let data = req.structureJSON.data(using: .utf8),
           let parsed = try? JSONSerialization.jsonObject(with: data) {
            structure = parsed
        } else {
            structure = [String: Any]()
        }
        let input: [String: Any] = [
            "title": req.title,
            "artist": req.artist,
            "genre": req.genre,
            "bpm": req.bpm,
            "durationSec": req.durationSec,
            "seed": req.seed,
            "structure": structure,
            "onsetsMs": req.onsetsMs,
            "availableFonts": availableFonts,
        ]
        guard let inputData = try? JSONSerialization.data(
            withJSONObject: input),
              let inputJSON = String(
                data: inputData, encoding: .utf8) else {
            throw ZidoeizoError.invalidRequest("入力 JSON 化に失敗")
        }
        // JSON.parse でオブジェクト化する
        guard let jsonValue = ZidoeizoJS.getProperty(
            ctx, global, "JSON"),
              JSValueIsObject(ctx, jsonValue),
              let jsonObject = JSValueToObject(ctx, jsonValue, nil),
              let parseValue = ZidoeizoJS.getProperty(
                ctx, jsonObject, "parse"),
              JSValueIsObject(ctx, parseValue),
              let parseFunction = JSValueToObject(ctx, parseValue, nil)
        else {
            throw ZidoeizoError.scriptError("JSON.parse がありません")
        }
        var parseArgs: [JSValueRef?] = [
            ZidoeizoJS.makeString(ctx, inputJSON)
        ]
        var exception: JSValueRef?
        guard let inputObject = JSObjectCallAsFunction(
            ctx, parseFunction, jsonObject, 1, &parseArgs, &exception),
              exception == nil else {
            throw ZidoeizoError.scriptError(
                "入力 JSON の parse に失敗: "
                    + (exception.map {
                        Self.describeException(ctx, $0)
                    } ?? ""))
        }

        // 描画先 canvas（論理 1080 → 実ピクセル size）とカバー
        guard let canvasObject = ZidoeizoJS.wrapCanvas(ctx, surface)
        else {
            throw ZidoeizoError.scriptError("canvas 生成に失敗")
        }
        self.canvasObject = canvasObject
        JSValueProtect(ctx, canvasObject)
        coverSurface = Self.loadCover(
            path: req.coverPath, fonts: Self.fonts)
        if let coverSurface {
            coverObject = ZidoeizoJS.wrapCanvas(ctx, coverSurface)
            if let coverObject { JSValueProtect(ctx, coverObject) }
        }

        // ZidoeizoHost.create(input, canvas, cover)
        guard let hostValue = ZidoeizoJS.getProperty(
            ctx, global, "ZidoeizoHost"),
              JSValueIsObject(ctx, hostValue),
              let hostObject = JSValueToObject(ctx, hostValue, nil),
              let createValue = ZidoeizoJS.getProperty(
                ctx, hostObject, "create"),
              JSValueIsObject(ctx, createValue),
              let createFunction = JSValueToObject(
                ctx, createValue, nil) else {
            throw ZidoeizoError.scriptError(
                "ZidoeizoHost.create がありません")
        }
        var createArgs: [JSValueRef?] = [
            inputObject, canvasObject,
            coverObject ?? JSValueMakeNull(ctx),
        ]
        exception = nil
        guard let host = JSObjectCallAsFunction(
            ctx, createFunction, hostObject, 3, &createArgs,
            &exception), exception == nil,
              JSValueIsObject(ctx, host),
              let hostInstance = JSValueToObject(ctx, host, nil),
              let renderValue = ZidoeizoJS.getProperty(
                ctx, hostInstance, "renderFrame"),
              JSValueIsObject(ctx, renderValue),
              let renderFunction = JSValueToObject(
                ctx, renderValue, nil) else {
            throw ZidoeizoError.scriptError(
                "ZidoeizoHost.create に失敗: "
                    + (exception.map {
                        Self.describeException(ctx, $0)
                    } ?? ""))
        }
        self.hostValue = host
        JSValueProtect(ctx, host)
        self.hostInstance = hostInstance
        self.renderFunction = renderFunction
        JSValueProtect(ctx, renderFunction)

        // cover マスクの事前生成（setTimeout キュー）を消化する
        try timers.drain()
    }

    /// tSec（譜面時刻、0 = 曲開始）のフレームを描画する。
    /// 任意の時刻へ飛べる（巻き戻し可）。描画結果は withPixels で読む。
    func renderFrame(tSec: Double) throws {
        guard tSec.isFinite else {
            throw ZidoeizoError.invalidRequest("tSec=\(tSec)")
        }
        Self.jsLock.lock()
        defer { Self.jsLock.unlock() }
        guard let ctx, let hostInstance, let renderFunction else {
            throw ZidoeizoError.scriptError(
                "セッションが初期化されていません")
        }
        let previousTimers = zidoeizoCurrentTimers
        zidoeizoCurrentTimers = timers
        defer { zidoeizoCurrentTimers = previousTimers }
        // テキスト面積予算（Miyoo版の上限移植）。重いフレーム
        // で半減し、軽いフレームが10連続したら通常へ戻す
        // （1フレーム判定だと発振してテキストが点滅する）
        if lastRenderMs > 40 {
            reducedTextBudget = true
            lightFrameStreak = 0
        } else if reducedTextBudget {
            if lastRenderMs < 25 {
                lightFrameStreak += 1
                if lightFrameStreak >= 10 {
                    reducedTextBudget = false
                    lightFrameStreak = 0
                }
            } else {
                lightFrameStreak = 0
            }
        }
        ZidoeizoSurface.beginTextBudget(
            reducedTextBudget ? 450_000 : 900_000)
        let renderStart = DispatchTime.now().uptimeNanoseconds
        defer {
            lastRenderMs = Double(
                DispatchTime.now().uptimeNanoseconds - renderStart)
                / 1_000_000
        }
        try autoreleasepool {
            var args: [JSValueRef?] = [JSValueMakeNumber(ctx, tSec)]
            var exception: JSValueRef?
            _ = JSObjectCallAsFunction(
                ctx, renderFunction, hostInstance, 1, &args, &exception)
            if let exception {
                throw ZidoeizoError.scriptError(
                    "renderFrame(tSec=\(tSec)): "
                        + Self.describeException(ctx, exception))
            }
        }
        // 描画中に積まれた setTimeout は実行しない設計
        // （setup 時の事前生成専用）。protect されたまま
        // 蓄積しないよう毎フレーム捨てる
        timers?.discard()
        // 明示GCはスパイク要因になるため行わない（JSCの自動GCに任せる）
    }

    /// 直近フレームの RGBA バッファを渡す。
    /// 形式は premultiplied RGBA（byteOrder32Big、premultipliedLast）、
    /// 引数は (pointer, width, height, pitch)。width = height = size、
    /// pitch = size * 4。ポインタは body の間だけ有効で、次の
    /// renderFrame で上書きされる。renderFrame と同じスレッドで呼ぶこと。
    /// 未描画の間は全面透明（ゼロ）。
    func withPixels<T>(
        _ body: (UnsafePointer<UInt8>, Int, Int, Int) throws -> T
    ) rethrows -> T {
        try surface.withPixelBuffer(body)
    }

    /// 直近フレームを PNG 保存する（ベンチ・デバッグ用）
    private func savePNG(to path: String) throws {
        guard let image = surface.snapshotImage() else {
            throw ZidoeizoError.scriptError("PNG 用画像がありません")
        }
        let url = URL(fileURLWithPath: path)
        try? FileManager.default.createDirectory(
            at: url.deletingLastPathComponent(),
            withIntermediateDirectories: true)
        guard let destination = CGImageDestinationCreateWithURL(
            url as CFURL, "public.png" as CFString, 1, nil) else {
            throw ZidoeizoError.scriptError(
                "PNG 書き出し先を作れません: \(path)")
        }
        CGImageDestinationAddImage(destination, image, nil)
        guard CGImageDestinationFinalize(destination) else {
            throw ZidoeizoError.scriptError(
                "PNG 書き出しに失敗: \(path)")
        }
    }

    // MARK: - 開発用ベンチ

#if DEBUG || FUEKEY169_DEV_HOOKS

    /// 開発用フック: 環境変数 FUEKEY169_ZIDOEIZO_BENCH=<秒数> があれば
    /// 固定パラメータ（seed はランダム、両サイズ共通）で size=576 と
    /// 720 のセッションを作り、実時間 30fps 相当のフレーム描画を
    /// その秒数分シミュレーションして結果を print し exit(0) する。
    /// 描画が 30fps スロット（33.3ms）に間に合わない分は、過ぎた
    /// スロットを落とした扱いで数える（実際には眠らない）。
    /// FUEKEY169_ZIDOEIZO_BENCH_PNG=<パス> もあれば、最後のフレーム
    /// （size=576 の最終フレーム）を PNG 保存する。
    /// 呼び出し配線（アプリ起動直後など）は統合担当が行う。
    static func benchIfRequested() {
        let env = ProcessInfo.processInfo.environment
        guard let value = env["FUEKEY169_ZIDOEIZO_BENCH"],
              !value.isEmpty else { return }
        guard let seconds = Double(value),
              seconds > 0, seconds <= 600 else {
            print("[zidoeizo bench] invalid seconds: \(value)")
            exit(1)
        }
        let pngPath = env["FUEKEY169_ZIDOEIZO_BENCH_PNG"]
        let seed = Int.random(in: 200_000...299_999)
        let durationSec = max(8, seconds.rounded(.up))
        let structure = """
        {"sections":[{"start":0,"len":4,"label":0},\
        {"start":4,"len":4,"label":1}],\
        "rhythm":{"nokick":[],"rolls":[]},\
        "groups":[{"kind":"loop","len":2,"starts":[0,2,4,6]}]}
        """
        var onsets: [Int] = []
        var t = 0
        while t < Int(durationSec * 1000) {
            onsets.append(t)
            t += 107
        }
        let request = ZidoeizoRequest(
            title: "Dev Test", artist: "Muse", genre: "",
            bpm: 140, durationSec: durationSec, seed: seed,
            coverPath: nil, structureJSON: structure,
            onsetsMs: onsets)
        print(
            "[zidoeizo bench] seed=\(seed) seconds=\(seconds) fps=30")
        do {
            for size in [576, 720] {
                let initStart = DispatchTime.now().uptimeNanoseconds
                var session: ZidoeizoLiveSession? =
                    try ZidoeizoLiveSession(
                        request: request, size: size)
                let initMs = Double(
                    DispatchTime.now().uptimeNanoseconds - initStart)
                    / 1_000_000
                let stats = try benchSession(
                    session!, seconds: seconds)
                if size == 576, let pngPath, !pngPath.isEmpty {
                    try session!.savePNG(to: pngPath)
                    print("[zidoeizo bench] png: \(pngPath)")
                }
                session = nil
                print(
                    "[zidoeizo bench] size=\(size) "
                        + String(format: "init=%.1fms ", initMs)
                        + "frames=\(stats.rendered) "
                        + "dropped=\(stats.dropped) "
                        + String(
                            format: "avg=%.2fms p95=%.2fms "
                                + "max=%.2fms achieved=%.1ffps",
                            stats.avgMs, stats.p95Ms, stats.maxMs,
                            stats.achievedFps))
            }
            exit(0)
        } catch {
            print("[zidoeizo bench] failed: \(error)")
            exit(1)
        }
    }

    private struct BenchStats {
        var rendered: Int
        var dropped: Int
        var avgMs: Double
        var p95Ms: Double
        var maxMs: Double
        var achievedFps: Double
    }

    /// 30fps スロットの仮想時計で描画し、スロットを過ぎたら
    /// 次のスロットを落として数える。計測にはバッファ flush
    /// （withPixels）まで含める。
    private static func benchSession(
        _ session: ZidoeizoLiveSession, seconds: Double
    ) throws -> BenchStats {
        let fps = 30.0
        let totalSlots = max(1, Int((seconds * fps).rounded()))
        var durationsMs: [Double] = []
        durationsMs.reserveCapacity(totalSlots)
        var dropped = 0
        var virtualNow = 0.0
        var slot = 0
        while slot < totalSlots {
            let slotTime = Double(slot) / fps
            let start = DispatchTime.now().uptimeNanoseconds
            try session.renderFrame(tSec: slotTime)
            session.withPixels { _, _, _, _ in }
            let elapsedMs = Double(
                DispatchTime.now().uptimeNanoseconds - start)
                / 1_000_000
            durationsMs.append(elapsedMs)
            virtualNow = max(virtualNow, slotTime) + elapsedMs / 1000
            slot += 1
            while slot < totalSlots,
                  Double(slot) / fps < virtualNow - 1e-9 {
                dropped += 1
                slot += 1
            }
        }
        let sorted = durationsMs.sorted()
        let avg = durationsMs.reduce(0, +)
            / Double(max(1, durationsMs.count))
        let p95Index = min(
            sorted.count - 1,
            max(0, Int((0.95 * Double(sorted.count)).rounded(.up)) - 1))
        return BenchStats(
            rendered: durationsMs.count,
            dropped: dropped,
            avgMs: avg,
            p95Ms: sorted.isEmpty ? 0 : sorted[p95Index],
            maxMs: sorted.last ?? 0,
            achievedFps: Double(durationsMs.count)
                / (Double(totalSlots) / fps))
    }
#else
    /// 配布ビルドでは開発用ベンチは無効（何もしない）
    static func benchIfRequested() {}
#endif
}
