import CoreGraphics
import Darwin
import CoreText
import Foundation
import JavaScriptCore

/// zidoeizo（tools/zidoeizo/js）の Canvas 2D 互換シム。
///
/// JavaScriptCore 上で無改変の zidoeizo JS を実行するため、JS が使う範囲の
/// OffscreenCanvas / CanvasRenderingContext2D / CanvasGradient /
/// CanvasPattern / ImageData / DOMMatrix を CoreGraphics + CoreText 上に
/// 実装する。各 canvas は premultiplied RGBA バッファ＋CGContext を持ち、
/// 左上原点（canvas 座標系）に反転して描く。
///
/// 状態（変換行列・スタイル等）は Swift 側で全て追跡し、描画のたびに
/// CGContext へ適用する。CG の gstate に頼るのは CTM とクリップのみで、
/// save/restore は JS 側スタックと CG 側を同期させる。
/// setTransform は現在行列との差分を concat して実現する（クリップを
/// 保ったまま行列だけ差し替えるため）。特異行列で差分が作れない場合は
/// バッファを写し取って context を作り直し、クリップ列を再適用する。
///
/// logicalSize を指定したサーフェス（メイン描画面）は、JS からは
/// 論理サイズ（zidoeizo は 1080）の canvas に見え、実バッファだけが
/// 実ピクセル辺長になる。スケールは CGContext の初期 CTM
/// （反転 ∘ スケール）として入れ、追跡行列 U は論理座標のまま保つ。
/// そのため getTransform / setTransform / save・restore / clip は
/// スケールの影響を受けない。canvas.width・height、drawImage の
/// ソース矩形と既定サイズ、pattern のタイル寸法、get/putImageData は
/// 論理座標で扱い、内部で実ピクセルへ換算する。

// MARK: - フォント

/// 同梱 TTF（assets/fonts/gb）の登録と解決。
/// ファイル内のファミリー名は論理名と一致しないものがある
/// （例: archivo.ttf の内部名は "Archivo Black"）ため、ファイルから
/// 直接 descriptor を作る明示マッピングを持つ。
final class ZidoeizoFonts {
    /// 論理ファミリー名 → ファイル名（拡張子なし）
    static let fileByFamily: [String: String] = [
        "Anton": "anton",
        "Archivo Black": "archivo-black",
        "Bebas Neue": "bebas",
        "Big Shoulders Display": "bigshoulders",
        "Unbounded": "unbounded",
        "Inter Tight": "intertight",
        "Rubik Mono One": "rubikmono",
        "Bowlby One": "bowlby",
        "Oswald": "oswald",
        "Barlow Condensed": "barlowcond",
        "Syne": "syne",
        "Archivo": "archivo",
        "M PLUS 1p": "mplus",
        "Zen Kaku Gothic New": "zenkaku",
        "RocknRoll One": "rocknroll",
        "Libre Barcode 39": "barcode39",
        "Redacted": "redacted",
        "Flow Block": "flowblock",
        "Flow Circular": "flowcircular",
        "Monoton": "monoton",
        "Major Mono Display": "majormono",
        "Silkscreen": "silkscreen",
        "Rubik Glitch": "rubikglitch",
        "Bungee Outline": "bungeeoutline",
        "Train One": "trainone",
        "Rampart One": "rampart",
        "DM Serif Display": "dmserif",
        "Shippori Mincho": "shippori",
        "Josefin Sans": "josefin",
        "Antonio": "antonio",
        "Space Mono": "spacemono",
        "JetBrains Mono": "jetbrainsmono",
    ]

    private(set) var fontsDir: String?
    private var descriptors: [String: CTFontDescriptor] = [:]
    private var fontCache: [String: CTFont] = [:]
    private let lock = NSLock()

    /// fontsDir 配下の TTF を登録し、利用可能な論理ファミリー名を返す。
    /// 同じディレクトリの再登録はしない（CTFontManager は二重登録で
    /// エラーを返すため）。
    @discardableResult
    func register(fontsDir dir: String) -> [String] {
        lock.lock()
        defer { lock.unlock() }
        if fontsDir != dir {
            fontsDir = dir
            descriptors.removeAll()
            fontCache.removeAll()
            let fm = FileManager.default
            if let names = try? fm.contentsOfDirectory(atPath: dir) {
                for name in names where name.hasSuffix(".ttf") {
                    let url = URL(fileURLWithPath: dir + "/" + name)
                    var error: Unmanaged<CFError>?
                    _ = CTFontManagerRegisterFontsForURL(
                        url as CFURL, .process, &error)
                    error?.release()
                }
            }
            for (family, file) in Self.fileByFamily {
                let path = dir + "/" + file + ".ttf"
                guard fm.fileExists(atPath: path) else { continue }
                let url = URL(fileURLWithPath: path)
                if let list = CTFontManagerCreateFontDescriptorsFromURL(
                    url as CFURL), CFArrayGetCount(list) > 0,
                   let raw = CFArrayGetValueAtIndex(list, 0) {
                    descriptors[family] =
                        Unmanaged<CTFontDescriptor>.fromOpaque(raw)
                        .takeUnretainedValue()
                }
            }
        }
        return Array(descriptors.keys)
    }

    /// システムフォント名の解決（ウェイトで太字版を選ぶ）。
    /// 未知の名前は nil（次のフォールバックへ進む）。
    private func systemFontName(_ family: String, weight: Int) -> String? {
        switch family {
        case "Hiragino Sans", "Hiragino Kaku Gothic ProN", "sans-serif",
             "system-ui", "-apple-system", "Helvetica", "Arial":
            return weight >= 600 ? "HiraginoSans-W6" : "HiraginoSans-W3"
        case "Hiragino Mincho ProN", "serif":
            return weight >= 600 ? "HiraMinProN-W6" : "HiraMinProN-W3"
        case "Menlo", "ui-monospace", "monospace":
            return weight >= 600 ? "Menlo-Bold" : "Menlo-Regular"
        default:
            return nil
        }
    }

    private func descriptor(for family: String, weight: Int)
        -> CTFontDescriptor? {
        if let d = descriptors[family] { return d }
        if let name = systemFontName(family, weight: weight) {
            let attrs: [String: Any] = [
                kCTFontNameAttribute as String: name
            ]
            return CTFontDescriptorCreateWithAttributes(
                attrs as CFDictionary)
        }
        return nil
    }

    /// ファミリー候補列＋ウェイト＋サイズから CTFont を作る。
    /// 先頭の解決可能な書体を主とし、残り＋日本語フォールバック
    /// （M PLUS 1p → Hiragino Sans）をカスケードに付けるので、
    /// Latin 書体で日本語を描いても豆腐にならない。
    func font(families: [String], weight: Int, size: CGFloat) -> CTFont {
        let key = families.joined(separator: ",") + "|\(weight)|"
            + String(format: "%.1f", Double(size))
        lock.lock()
        defer { lock.unlock() }
        if let cached = fontCache[key] { return cached }

        var main: CTFontDescriptor?
        var cascade: [CTFontDescriptor] = []
        for family in families {
            guard let d = descriptor(for: family, weight: weight) else {
                continue
            }
            if main == nil { main = d } else { cascade.append(d) }
        }
        // 日本語フォールバックを末尾に保証する
        if let jp = descriptors["M PLUS 1p"] { cascade.append(jp) }
        if let hira = descriptor(for: "Hiragino Sans", weight: weight) {
            cascade.append(hira)
        }
        let base: CTFont
        if let main {
            base = CTFontCreateWithFontDescriptor(main, size, nil)
        } else {
            base = CTFontCreateWithName(
                (weight >= 600 ? "HiraginoSans-W6" : "HiraginoSans-W3")
                    as CFString, size, nil)
        }
        let attrs: [String: Any] = [
            kCTFontCascadeListAttribute as String: cascade
        ]
        let cascadeDesc = CTFontDescriptorCreateWithAttributes(
            attrs as CFDictionary)
        let font = CTFontCreateCopyWithAttributes(
            base, size, nil, cascadeDesc)
        if fontCache.count > 512 { fontCache.removeAll() }
        fontCache[key] = font
        return font
    }

    /// 全書体を一度ずつ実体化して計測し、初回描画のスパイクを
    /// 演奏開始前へ寄せる（Miyoo版GENBGAのフォントプリロード移植）。
    /// セッション生成時に1回だけ呼ぶ想定で、2回目以降は何もしない
    private var warmedUp = false
    func warmup() {
        lock.lock()
        let done = warmedUp
        warmedUp = true
        lock.unlock()
        guard !done else { return }
        for family in descriptors.keys {
            for weight in [400, 700] {
                let f = font(
                    families: [family], weight: weight, size: 100)
                let attrs: [NSAttributedString.Key: Any] = [
                    NSAttributedString.Key(
                        kCTFontAttributeName as String): f
                ]
                let line = CTLineCreateWithAttributedString(
                    NSAttributedString(
                        string: "Agあいう0123", attributes: attrs)
                        as CFAttributedString)
                var a: CGFloat = 0
                var d: CGFloat = 0
                var l: CGFloat = 0
                _ = CTLineGetTypographicBounds(line, &a, &d, &l)
                _ = CTLineGetBoundsWithOptions(
                    line, .useGlyphPathBounds)
            }
        }
    }
}

// MARK: - 色とスタイル

struct ZidoeizoColor {
    var r: CGFloat
    var g: CGFloat
    var b: CGFloat
    var a: CGFloat

    var cgColor: CGColor {
        CGColor(red: r, green: g, blue: b, alpha: a)
    }

    var cssString: String {
        if a >= 1 {
            return String(
                format: "#%02x%02x%02x",
                Int((r * 255).rounded()), Int((g * 255).rounded()),
                Int((b * 255).rounded()))
        }
        return String(
            format: "rgba(%d, %d, %d, %.3f)",
            Int((r * 255).rounded()), Int((g * 255).rounded()),
            Int((b * 255).rounded()), Double(a))
    }

    /// '#rgb' / '#rrggbb' / '#rrggbbaa' / 'rgb()' / 'rgba()' / 基本色名
    static func parse(_ s: String) -> ZidoeizoColor? {
        let t = s.trimmingCharacters(in: .whitespaces).lowercased()
        switch t {
        case "black": return ZidoeizoColor(r: 0, g: 0, b: 0, a: 1)
        case "white": return ZidoeizoColor(r: 1, g: 1, b: 1, a: 1)
        case "transparent": return ZidoeizoColor(r: 0, g: 0, b: 0, a: 0)
        case "red": return ZidoeizoColor(r: 1, g: 0, b: 0, a: 1)
        case "green": return ZidoeizoColor(r: 0, g: 128 / 255, b: 0, a: 1)
        case "blue": return ZidoeizoColor(r: 0, g: 0, b: 1, a: 1)
        default: break
        }
        if t.hasPrefix("#") {
            let hex = String(t.dropFirst())
            func byte(_ i: Int) -> CGFloat? {
                let start = hex.index(hex.startIndex, offsetBy: i)
                let end = hex.index(start, offsetBy: 2)
                guard let v = Int(hex[start..<end], radix: 16) else {
                    return nil
                }
                return CGFloat(v) / 255
            }
            switch hex.count {
            case 3, 4:
                let cs = Array(hex)
                func nib(_ i: Int) -> CGFloat? {
                    guard let v = Int(String(cs[i]), radix: 16) else {
                        return nil
                    }
                    return CGFloat(v * 17) / 255
                }
                guard let r = nib(0), let g = nib(1), let b = nib(2)
                else { return nil }
                let a = hex.count == 4 ? (nib(3) ?? 1) : 1
                return ZidoeizoColor(r: r, g: g, b: b, a: a)
            case 6, 8:
                guard let r = byte(0), let g = byte(2), let b = byte(4)
                else { return nil }
                let a = hex.count == 8 ? (byte(6) ?? 1) : 1
                return ZidoeizoColor(r: r, g: g, b: b, a: a)
            default:
                return nil
            }
        }
        if t.hasPrefix("rgb") {
            guard let open = t.firstIndex(of: "("),
                  let close = t.lastIndex(of: ")") else { return nil }
            let inner = t[t.index(after: open)..<close]
            let parts = inner.split(separator: ",").map {
                $0.trimmingCharacters(in: .whitespaces)
            }
            guard parts.count == 3 || parts.count == 4 else { return nil }
            func comp(_ i: Int) -> CGFloat? {
                if parts[i].hasSuffix("%") {
                    guard let v = Double(parts[i].dropLast()) else {
                        return nil
                    }
                    return CGFloat(min(100, max(0, v)) / 100)
                }
                guard let v = Double(parts[i]) else { return nil }
                return CGFloat(min(255, max(0, v)) / 255)
            }
            guard let r = comp(0), let g = comp(1), let b = comp(2)
            else { return nil }
            var a: CGFloat = 1
            if parts.count == 4 {
                if parts[3].hasSuffix("%") {
                    a = CGFloat((Double(parts[3].dropLast()) ?? 100) / 100)
                } else {
                    a = CGFloat(Double(parts[3]) ?? 1)
                }
                a = min(1, max(0, a))
            }
            return ZidoeizoColor(r: r, g: g, b: b, a: a)
        }
        return nil
    }
}

final class ZidoeizoGradient {
    enum Kind {
        case linear(x0: CGFloat, y0: CGFloat, x1: CGFloat, y1: CGFloat)
        case radial(x0: CGFloat, y0: CGFloat, r0: CGFloat,
                    x1: CGFloat, y1: CGFloat, r1: CGFloat)
    }
    let kind: Kind
    var stops: [(offset: CGFloat, color: ZidoeizoColor)] = []

    init(kind: Kind) { self.kind = kind }

    func draw(in ctx: CGContext) {
        guard !stops.isEmpty else { return }
        let sorted = stops.sorted { $0.offset < $1.offset }
        let colors = sorted.map { $0.color.cgColor } as CFArray
        let locations = sorted.map { min(1, max(0, $0.offset)) }
        guard let gradient = CGGradient(
            colorsSpace: CGColorSpaceCreateDeviceRGB(),
            colors: colors, locations: locations) else { return }
        let options: CGGradientDrawingOptions = [
            .drawsBeforeStartLocation, .drawsAfterEndLocation
        ]
        switch kind {
        case .linear(let x0, let y0, let x1, let y1):
            ctx.drawLinearGradient(
                gradient, start: CGPoint(x: x0, y: y0),
                end: CGPoint(x: x1, y: y1), options: options)
        case .radial(let x0, let y0, let r0, let x1, let y1, let r1):
            ctx.drawRadialGradient(
                gradient, startCenter: CGPoint(x: x0, y: y0),
                startRadius: max(0, r0),
                endCenter: CGPoint(x: x1, y: y1),
                endRadius: max(0, r1), options: options)
        }
    }
}

/// CGPattern の info として渡すタイル画像の箱
final class ZidoeizoPatternTileBox {
    let image: CGImage
    let w: CGFloat
    let h: CGFloat
    init(_ image: CGImage, _ w: CGFloat, _ h: CGFloat) {
        self.image = image
        self.w = w
        self.h = h
    }
}

final class ZidoeizoPattern {
    let tile: ZidoeizoSurface
    let repetition: String
    var transform = CGAffineTransform.identity

    init(tile: ZidoeizoSurface, repetition: String) {
        self.tile = tile
        self.repetition = repetition
    }

    /// 現在のクリップ内を指定矩形ぶんパターンで塗る。
    /// パターンはユーザー座標系原点基準（canvas 仕様）で、
    /// setTransform の行列がその上に掛かる。
    func fill(in ctx: CGContext, rect: CGRect, alpha: CGFloat) {
        guard let image = tile.snapshotImage() else { return }
        // タイル寸法はユーザー（論理）座標。画像自体は実ピクセルで、
        // この矩形へ描くときにスケールされる
        let w = CGFloat(tile.jsWidth)
        let h = CGFloat(tile.jsHeight)
        guard w > 0, h > 0 else { return }
        let box = ZidoeizoPatternTileBox(image, w, h)
        var callbacks = CGPatternCallbacks(
            version: 0,
            drawPattern: { info, patternCtx in
                guard let info else { return }
                let box = Unmanaged<ZidoeizoPatternTileBox>.fromOpaque(info)
                    .takeUnretainedValue()
                // パターン空間は y 上向き。タイルは左上原点なので反転する
                patternCtx.translateBy(x: 0, y: box.h)
                patternCtx.scaleBy(x: 1, y: -1)
                patternCtx.draw(
                    box.image,
                    in: CGRect(x: 0, y: 0, width: box.w, height: box.h))
            },
            releaseInfo: { info in
                guard let info else { return }
                Unmanaged<ZidoeizoPatternTileBox>.fromOpaque(info).release()
            })
        let big: CGFloat = 1_000_000
        let xStep = repetition == "repeat-y" || repetition == "no-repeat"
            ? big : w
        let yStep = repetition == "repeat-x" || repetition == "no-repeat"
            ? big : h
        guard let pattern = CGPattern(
            info: Unmanaged.passRetained(box).toOpaque(),
            bounds: CGRect(x: 0, y: 0, width: w, height: h),
            matrix: transform, xStep: xStep, yStep: yStep,
            tiling: .constantSpacing, isColored: true,
            callbacks: &callbacks) else { return }
        ctx.saveGState()
        if let space = CGColorSpace(patternBaseSpace: nil) {
            ctx.setFillColorSpace(space)
        }
        // パターンの alpha は component で渡すため CG alpha は 1 にする
        ctx.setAlpha(1)
        ctx.setFillPattern(pattern, colorComponents: [alpha])
        ctx.fill(rect)
        ctx.restoreGState()
    }
}

/// fillStyle / strokeStyle の値。グラデーション／パターンは JS オブジェクト
/// の同一性を保つため JSValueRef を protect して保持する。
final class ZidoeizoStyleBox {
    enum Style {
        case color(ZidoeizoColor)
        case gradient(ZidoeizoGradient)
        case pattern(ZidoeizoPattern)
    }
    let style: Style
    private let jsContext: JSContextRef?
    private let jsValue: JSValueRef?

    init(color: ZidoeizoColor) {
        style = .color(color)
        jsContext = nil
        jsValue = nil
    }

    init(style: Style, jsContext: JSContextRef, jsValue: JSValueRef) {
        self.style = style
        self.jsContext = jsContext
        self.jsValue = jsValue
        JSValueProtect(jsContext, jsValue)
    }

    deinit {
        if let jsContext, let jsValue {
            JSValueUnprotect(jsContext, jsValue)
        }
    }

    func jsValue(in ctx: JSContextRef) -> JSValueRef? {
        switch style {
        case .color(let c):
            return ZidoeizoJS.makeString(ctx, c.cssString)
        case .gradient, .pattern:
            return jsValue
        }
    }
}

// MARK: - canvas サーフェス

struct ZidoeizoParsedFont {
    var weight: Int
    var size: CGFloat
    var families: [String]
}

final class ZidoeizoSurface {
    /// 実ピクセル寸法（バッファの寸法）
    private(set) var width: Int
    private(set) var height: Int
    /// 論理寸法。指定時は JS からこの寸法の canvas に見える。
    /// nil なら論理＝実ピクセル（cover・オフスクリーン等）。
    private(set) var logicalWidth: Int?
    private(set) var logicalHeight: Int?
    let fonts: ZidoeizoFonts

    /// 正方形の論理辺長（非正方形・未指定なら nil）
    var logicalSize: Int? {
        guard let w = logicalWidth, w == logicalHeight else {
            return nil
        }
        return w
    }
    /// JS から見える寸法
    var jsWidth: Int { logicalWidth ?? width }
    var jsHeight: Int { logicalHeight ?? height }
    /// 論理座標→実ピクセルの倍率
    var scaleX: CGFloat {
        logicalWidth.map { CGFloat(width) / CGFloat($0) } ?? 1
    }
    var scaleY: CGFloat {
        logicalHeight.map { CGFloat(height) / CGFloat($0) } ?? 1
    }

    private var buffer: UnsafeMutablePointer<UInt8>
    private(set) var cgContext: CGContext
    private var cachedImage: CGImage?
    private var imageDirty = true

    /// 文字計測・CTLine キャッシュ（Miyoo版FASTTEXTの移植）。
    /// キーはフォント文字列＋色＋文字列。セッションは単一
    /// スレッド使用のためロックなし。肥大したら全消去する
    private var textCache: [String: (metrics: TextMetrics,
                                     line: CTLine)] = [:]

    /// 1フレームのテキスト描画面積予算（論理px²、Miyoo版の
    /// 面積上限の移植）。renderFrame 冒頭でセッション側が
    /// リセットする。超過分はそのフレーム描かない
    static var textAreaBudget: Double = 900_000
    static var textAreaUsed: Double = 0
    static func beginTextBudget(_ budget: Double) {
        textAreaBudget = budget
        textAreaUsed = 0
    }

    struct State {
        var transform = CGAffineTransform.identity
        var fill = ZidoeizoStyleBox(
            color: ZidoeizoColor(r: 0, g: 0, b: 0, a: 1))
        var stroke = ZidoeizoStyleBox(
            color: ZidoeizoColor(r: 0, g: 0, b: 0, a: 1))
        var globalAlpha: CGFloat = 1
        var composite = "source-over"
        var lineWidth: CGFloat = 1
        var lineCap = "butt"
        var lineJoin = "miter"
        var miterLimit: CGFloat = 10
        var lineDash: [CGFloat] = []
        var fontString = "10px sans-serif"
        var font = ZidoeizoParsedFont(
            weight: 400, size: 10, families: ["sans-serif"])
        var textAlign = "start"
        var textBaseline = "alphabetic"
        var smoothing = true
    }

    var state = State()
    private var stateStack: [State] = []
    private var path = CGMutablePath()
    private var pathHasPoint = false
    /// クリップ列（特異行列からの復旧時に再適用する）
    private var clipStack: [(path: CGPath, evenOdd: Bool,
                              transform: CGAffineTransform)] = []
    private var clipCounts: [Int] = []

    /// JS ラッパーの同一性保持用（protect しない。finalize で消す）
    var canvasJSObject: JSObjectRef?
    var contextJSObject: JSObjectRef?

    /// width / height は実ピクセル寸法。logicalSize（正方形）または
    /// logicalWidth/Height を渡すと JS 座標系はその寸法になり、
    /// 描画は実ピクセルへスケールされる。
    init(width: Int, height: Int, fonts: ZidoeizoFonts,
         logicalSize: Int? = nil,
         logicalWidth: Int? = nil, logicalHeight: Int? = nil) {
        self.width = max(1, width)
        self.height = max(1, height)
        if let logicalSize, logicalSize > 0 {
            self.logicalWidth = logicalSize
            self.logicalHeight = logicalSize
        } else {
            if let logicalWidth, logicalWidth > 0 {
                self.logicalWidth = logicalWidth
            }
            if let logicalHeight, logicalHeight > 0 {
                self.logicalHeight = logicalHeight
            }
        }
        self.fonts = fonts
        buffer = UnsafeMutablePointer<UInt8>.allocate(
            capacity: self.width * self.height * 4)
        buffer.initialize(
            repeating: 0, count: self.width * self.height * 4)
        let sx = self.logicalWidth.map { lw in
            CGFloat(width) / CGFloat(lw)
        } ?? 1
        let sy = self.logicalHeight.map { lh in
            CGFloat(height) / CGFloat(lh)
        } ?? 1
        cgContext = Self.makeContext(
            buffer: buffer, width: self.width, height: self.height,
            scaleX: sx, scaleY: sy)
    }

    deinit {
        buffer.deallocate()
    }

    private static func makeContext(
        buffer: UnsafeMutablePointer<UInt8>, width: Int, height: Int,
        scaleX: CGFloat = 1, scaleY: CGFloat = 1
    ) -> CGContext {
        let space = CGColorSpaceCreateDeviceRGB()
        let info = CGImageAlphaInfo.premultipliedLast.rawValue
            | CGBitmapInfo.byteOrder32Big.rawValue
        // 失敗時は 1x1 の代替（実質到達しない）
        let ctx = CGContext(
            data: buffer, width: width, height: height,
            bitsPerComponent: 8, bytesPerRow: width * 4,
            space: space, bitmapInfo: info)
            ?? CGContext(
                data: nil, width: 1, height: 1, bitsPerComponent: 8,
                bytesPerRow: 4, space: space, bitmapInfo: info)!
        // canvas 座標系（左上原点・y 下向き）へ反転し、論理座標→
        // 実ピクセルのスケールを初期 CTM に入れる。以後のユーザー変換
        // （追跡行列 U）はこの内側に concat されるため、U は論理座標の
        // まま保たれる（getTransform 等にスケールは現れない）
        ctx.translateBy(x: 0, y: CGFloat(height))
        ctx.scaleBy(x: 1, y: -1)
        if scaleX != 1 || scaleY != 1 {
            ctx.scaleBy(x: scaleX, y: scaleY)
        }
        ctx.setShouldAntialias(true)
        return ctx
    }

    /// width / height 設定時のリセット（canvas 仕様: 状態も初期化）。
    /// 引数は JS から見える（論理）寸法。論理寸法を持つサーフェスでは
    /// 現在の倍率を保ったまま実ピクセル寸法を換算するので、
    /// canvas.width = 1080 のような再設定でもスケールは壊れない。
    func resize(width newWidth: Int, height newHeight: Int) {
        let logicalW = max(1, newWidth)
        let logicalH = max(1, newHeight)
        if logicalWidth != nil || logicalHeight != nil {
            let sx = scaleX
            let sy = scaleY
            logicalWidth = logicalW
            logicalHeight = logicalH
            width = max(1, Int((CGFloat(logicalW) * sx).rounded()))
            height = max(1, Int((CGFloat(logicalH) * sy).rounded()))
        } else {
            width = logicalW
            height = logicalH
        }
        buffer.deallocate()
        buffer = UnsafeMutablePointer<UInt8>.allocate(
            capacity: width * height * 4)
        buffer.initialize(repeating: 0, count: width * height * 4)
        cgContext = Self.makeContext(
            buffer: buffer, width: width, height: height,
            scaleX: scaleX, scaleY: scaleY)
        state = State()
        stateStack.removeAll()
        path = CGMutablePath()
        pathHasPoint = false
        clipStack.removeAll()
        clipCounts.removeAll()
        imageDirty = true
        cachedImage = nil
    }

    private func mutated() { imageDirty = true }

    func flush() { cgContext.flush() }

    /// 直近フレームの実ピクセルバッファを渡す。
    /// 形式は premultiplied RGBA（byteOrder32Big、premultipliedLast）、
    /// pitch は 1 行のバイト数（width * 4）。ポインタは body の間だけ有効。
    func withPixelBuffer<T>(
        _ body: (UnsafePointer<UInt8>, Int, Int, Int) throws -> T
    ) rethrows -> T {
        cgContext.flush()
        return try body(
            UnsafePointer(buffer), width, height, width * 4)
    }

    /// 現在の絵の CGImage（キャッシュ付き）。drawImage / 縮小用。
    func snapshotImage() -> CGImage? {
        if !imageDirty, let cachedImage { return cachedImage }
        cgContext.flush()
        cachedImage = cgContext.makeImage()
        imageDirty = false
        return cachedImage
    }

    /// 自分自身への drawImage 用にピクセルを複写した画像を作る
    private func copiedImage() -> CGImage? {
        cgContext.flush()
        let count = width * height * 4
        let data = Data(bytes: buffer, count: count)
        guard let provider = CGDataProvider(data: data as CFData)
        else { return snapshotImage() }
        let info = CGBitmapInfo(
            rawValue: CGImageAlphaInfo.premultipliedLast.rawValue
                | CGBitmapInfo.byteOrder32Big.rawValue)
        return CGImage(
            width: width, height: height, bitsPerComponent: 8,
            bitsPerPixel: 32, bytesPerRow: width * 4,
            space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: info,
            provider: provider, decode: nil, shouldInterpolate: true,
            intent: .defaultIntent)
    }

    // MARK: 状態

    func save() {
        cgContext.saveGState()
        stateStack.append(state)
        clipCounts.append(clipStack.count)
    }

    func restore() {
        guard let previous = stateStack.popLast() else { return }
        cgContext.restoreGState()
        state = previous
        let count = clipCounts.popLast() ?? clipStack.count
        if clipStack.count > count {
            clipStack.removeLast(clipStack.count - count)
        }
    }

    // MARK: 変換
    // 追跡行列 U はユーザー座標→canvas 座標。CG 側 CTM は反転 ∘ U。
    // 新しい変換 M の適用は U := U ∘ M（点には M が先に効く）。

    func translate(_ x: CGFloat, _ y: CGFloat) {
        cgContext.translateBy(x: x, y: y)
        let m = CGAffineTransform(translationX: x, y: y)
        state.transform = m.concatenating(state.transform)
    }

    func rotate(_ angle: CGFloat) {
        cgContext.rotate(by: angle)
        let m = CGAffineTransform(rotationAngle: angle)
        state.transform = m.concatenating(state.transform)
    }

    func scale(_ x: CGFloat, _ y: CGFloat) {
        cgContext.scaleBy(x: x, y: y)
        let m = CGAffineTransform(scaleX: x, y: y)
        state.transform = m.concatenating(state.transform)
    }

    func transform(_ m: CGAffineTransform) {
        cgContext.concatenate(m)
        state.transform = m.concatenating(state.transform)
    }

    func setTransform(_ d: CGAffineTransform) {
        let u = state.transform
        let det = u.a * u.d - u.b * u.c
        if abs(det) > 1e-12 {
            // delta = U^-1 ∘ D（行列では D * U^-1）
            let delta = d.concatenating(u.inverted())
            cgContext.concatenate(delta)
            state.transform = d
        } else {
            rebuildContext(transform: d)
        }
    }

    /// 特異行列で差分 concat ができない場合の復旧:
    /// バッファ（絵）はそのままに context を作り直し、クリップ列を
    /// canvas 座標へ変換して再適用する。save スタックの中身は現在状態で
    /// 近似する（特異行列を経た場合のみの非常経路）。
    private func rebuildContext(transform d: CGAffineTransform) {
        // makeContext が反転＋論理スケールを入れ直す。クリップ列の
        // transform は論理座標の U なので、そのまま再適用できる
        cgContext = Self.makeContext(
            buffer: buffer, width: width, height: height,
            scaleX: scaleX, scaleY: scaleY)
        for _ in stateStack { cgContext.saveGState() }
        for clip in clipStack {
            var t = clip.transform
            if let transformed = clip.path.copy(using: &t) {
                cgContext.addPath(transformed)
                cgContext.clip(
                    using: clip.evenOdd ? .evenOdd : .winding)
            }
        }
        cgContext.concatenate(d)
        state.transform = d
        imageDirty = true
    }

    // MARK: パス

    func beginPath() {
        path = CGMutablePath()
        pathHasPoint = false
    }

    func moveTo(_ x: CGFloat, _ y: CGFloat) {
        path.move(to: CGPoint(x: x, y: y))
        pathHasPoint = true
    }

    func lineTo(_ x: CGFloat, _ y: CGFloat) {
        if !pathHasPoint { moveTo(x, y); return }
        path.addLine(to: CGPoint(x: x, y: y))
    }

    func quadraticCurveTo(_ cpx: CGFloat, _ cpy: CGFloat,
                          _ x: CGFloat, _ y: CGFloat) {
        if !pathHasPoint { moveTo(cpx, cpy) }
        path.addQuadCurve(
            to: CGPoint(x: x, y: y), control: CGPoint(x: cpx, y: cpy))
        pathHasPoint = true
    }

    func bezierCurveTo(_ cp1x: CGFloat, _ cp1y: CGFloat,
                       _ cp2x: CGFloat, _ cp2y: CGFloat,
                       _ x: CGFloat, _ y: CGFloat) {
        if !pathHasPoint { moveTo(cp1x, cp1y) }
        path.addCurve(
            to: CGPoint(x: x, y: y),
            control1: CGPoint(x: cp1x, y: cp1y),
            control2: CGPoint(x: cp2x, y: cp2y))
        pathHasPoint = true
    }

    func arc(_ x: CGFloat, _ y: CGFloat, _ radius: CGFloat,
             _ start: CGFloat, _ end: CGFloat, _ anticlockwise: Bool) {
        let r = abs(radius)
        if r == 0 { lineTo(x, y); return }
        var sweep = end - start
        let twoPi = CGFloat.pi * 2
        if !anticlockwise {
            while sweep < 0 { sweep += twoPi }
            if sweep >= twoPi {
                // 全円: 半円2つに分ける（CG の全周 arc の扱いを避ける）
                path.addArc(
                    center: CGPoint(x: x, y: y), radius: r,
                    startAngle: start, endAngle: start + .pi,
                    clockwise: false)
                path.addArc(
                    center: CGPoint(x: x, y: y), radius: r,
                    startAngle: start + .pi, endAngle: start + twoPi,
                    clockwise: false)
                pathHasPoint = true
                return
            }
        } else {
            while sweep > 0 { sweep -= twoPi }
            if sweep <= -twoPi {
                path.addArc(
                    center: CGPoint(x: x, y: y), radius: r,
                    startAngle: start, endAngle: start - .pi,
                    clockwise: true)
                path.addArc(
                    center: CGPoint(x: x, y: y), radius: r,
                    startAngle: start - .pi, endAngle: start - twoPi,
                    clockwise: true)
                pathHasPoint = true
                return
            }
        }
        if sweep == 0 {
            lineTo(x + r * cos(start), y + r * sin(start))
            return
        }
        path.addArc(
            center: CGPoint(x: x, y: y), radius: r,
            startAngle: start, endAngle: start + sweep,
            clockwise: anticlockwise)
        pathHasPoint = true
    }

    func arcTo(_ x1: CGFloat, _ y1: CGFloat,
               _ x2: CGFloat, _ y2: CGFloat, _ radius: CGFloat) {
        if !pathHasPoint { moveTo(x1, y1); return }
        path.addArc(
            tangent1End: CGPoint(x: x1, y: y1),
            tangent2End: CGPoint(x: x2, y: y2), radius: abs(radius))
        pathHasPoint = true
    }

    func ellipse(_ x: CGFloat, _ y: CGFloat,
                 _ rx: CGFloat, _ ry: CGFloat, _ rotation: CGFloat,
                 _ start: CGFloat, _ end: CGFloat,
                 _ anticlockwise: Bool) {
        let cosR = cos(rotation)
        let sinR = sin(rotation)
        let m = CGAffineTransform(
            a: cosR * abs(rx), b: sinR * abs(rx),
            c: -sinR * abs(ry), d: cosR * abs(ry), tx: x, ty: y)
        var sweep = end - start
        let twoPi = CGFloat.pi * 2
        if !anticlockwise {
            while sweep < 0 { sweep += twoPi }
            if sweep >= twoPi { sweep = twoPi }
        } else {
            while sweep > 0 { sweep -= twoPi }
            if sweep <= -twoPi { sweep = -twoPi }
        }
        if abs(sweep) >= twoPi - 1e-9 {
            path.addArc(
                center: .zero, radius: 1, startAngle: start,
                endAngle: start + .pi * (anticlockwise ? -1 : 1),
                clockwise: anticlockwise, transform: m)
            path.addArc(
                center: .zero, radius: 1,
                startAngle: start + .pi * (anticlockwise ? -1 : 1),
                endAngle: start + sweep,
                clockwise: anticlockwise, transform: m)
        } else {
            path.addArc(
                center: .zero, radius: 1, startAngle: start,
                endAngle: start + sweep,
                clockwise: anticlockwise, transform: m)
        }
        pathHasPoint = true
    }

    func rect(_ x: CGFloat, _ y: CGFloat,
              _ w: CGFloat, _ h: CGFloat) {
        path.addRect(CGRect(x: x, y: y, width: w, height: h))
        pathHasPoint = true
    }

    func roundRect(_ x: CGFloat, _ y: CGFloat,
                   _ w: CGFloat, _ h: CGFloat, _ radii: [CGFloat]) {
        let r = radii.first ?? 0
        let rect = CGRect(x: x, y: y, width: w, height: h)
        if r <= 0 {
            path.addRect(rect)
        } else {
            path.addRoundedRect(
                in: rect,
                cornerWidth: min(r, abs(w) / 2),
                cornerHeight: min(r, abs(h) / 2))
        }
        pathHasPoint = true
    }

    func closePath() {
        path.closeSubpath()
    }

    // MARK: 描画共通

    private var blendMode: CGBlendMode {
        switch state.composite {
        case "destination-out": return .destinationOut
        case "destination-in": return .destinationIn
        case "destination-over": return .destinationOver
        case "source-in": return .sourceIn
        case "source-out": return .sourceOut
        case "xor": return .xor
        case "copy": return .copy
        case "lighter": return .plusLighter
        default: return .normal
        }
    }

    private func applyCommon() {
        cgContext.setAlpha(min(1, max(0, state.globalAlpha)))
        cgContext.setBlendMode(blendMode)
        cgContext.interpolationQuality = state.smoothing ? .low : .none
        cgContext.setShouldAntialias(true)
    }

    private func applyLine() {
        cgContext.setLineWidth(state.lineWidth)
        switch state.lineCap {
        case "round": cgContext.setLineCap(.round)
        case "square": cgContext.setLineCap(.square)
        default: cgContext.setLineCap(.butt)
        }
        switch state.lineJoin {
        case "round": cgContext.setLineJoin(.round)
        case "bevel": cgContext.setLineJoin(.bevel)
        default: cgContext.setLineJoin(.miter)
        }
        cgContext.setMiterLimit(state.miterLimit)
        cgContext.setLineDash(phase: 0, lengths: state.lineDash)
    }

    /// パスを style で塗る（fill / fillRect 共通）
    private func fillPath(_ p: CGPath, style: ZidoeizoStyleBox,
                          evenOdd: Bool) {
        applyCommon()
        switch style.style {
        case .color(let c):
            cgContext.setFillColor(c.cgColor)
            cgContext.addPath(p)
            cgContext.fillPath(using: evenOdd ? .evenOdd : .winding)
        case .gradient(let g):
            cgContext.saveGState()
            cgContext.addPath(p)
            cgContext.clip(using: evenOdd ? .evenOdd : .winding)
            g.draw(in: cgContext)
            cgContext.restoreGState()
        case .pattern(let pat):
            let bbox = p.boundingBoxOfPath
            guard !bbox.isNull, !bbox.isInfinite else { return }
            cgContext.saveGState()
            cgContext.addPath(p)
            cgContext.clip(using: evenOdd ? .evenOdd : .winding)
            pat.fill(
                in: cgContext, rect: bbox,
                alpha: min(1, max(0, state.globalAlpha)))
            cgContext.restoreGState()
        }
        mutated()
    }

    private func strokePath(_ p: CGPath, style: ZidoeizoStyleBox) {
        applyCommon()
        applyLine()
        switch style.style {
        case .color(let c):
            cgContext.setStrokeColor(c.cgColor)
            cgContext.addPath(p)
            cgContext.strokePath()
        case .gradient(let g):
            cgContext.saveGState()
            cgContext.addPath(p)
            cgContext.replacePathWithStrokedPath()
            cgContext.clip()
            g.draw(in: cgContext)
            cgContext.restoreGState()
        case .pattern(let pat):
            let bbox = p.boundingBoxOfPath.insetBy(
                dx: -state.lineWidth, dy: -state.lineWidth)
            guard !bbox.isNull, !bbox.isInfinite else { return }
            cgContext.saveGState()
            cgContext.addPath(p)
            cgContext.replacePathWithStrokedPath()
            cgContext.clip()
            pat.fill(
                in: cgContext, rect: bbox,
                alpha: min(1, max(0, state.globalAlpha)))
            cgContext.restoreGState()
        }
        mutated()
    }

    func fill(evenOdd: Bool) {
        fillPath(path, style: state.fill, evenOdd: evenOdd)
    }

    func stroke() {
        strokePath(path, style: state.stroke)
    }

    func clip(evenOdd: Bool) {
        cgContext.addPath(path)
        cgContext.clip(using: evenOdd ? .evenOdd : .winding)
        clipStack.append(
            (path: path.copy(using: nil) ?? path, evenOdd: evenOdd,
             transform: state.transform))
    }

    func fillRect(_ x: CGFloat, _ y: CGFloat,
                  _ w: CGFloat, _ h: CGFloat) {
        // 高速経路: 全面・単色・source-in（engine のレイヤー再着色）。
        // CG のマスク合成を通さず、premultiplied バッファを直接
        // 書き換える。結果色 = 指定色、α = 元α × 指定α × globalAlpha
        if state.composite == "source-in",
           case .color(let c) = state.fill.style,
           state.transform == .identity,
           clipStack.isEmpty,
           x <= 0, y <= 0,
           x + w >= CGFloat(jsWidth), y + h >= CGFloat(jsHeight) {
            cgContext.flush()
            let ga = Double(min(1, max(0, state.globalAlpha)))
            let sr = Double(c.r), sg = Double(c.g), sb = Double(c.b)
            let sa = Double(c.a) * ga
            let count = width * height
            for i in 0..<count {
                let o = i * 4
                let da = Double(buffer[o + 3]) / 255
                if da == 0 { continue }
                let outA = da * sa
                buffer[o] = UInt8(min(255, sr * outA * 255))
                buffer[o + 1] = UInt8(min(255, sg * outA * 255))
                buffer[o + 2] = UInt8(min(255, sb * outA * 255))
                buffer[o + 3] = UInt8(min(255, outA * 255))
            }
            mutated()
            return
        }
        let p = CGMutablePath()
        p.addRect(CGRect(x: x, y: y, width: w, height: h))
        fillPath(p, style: state.fill, evenOdd: false)
    }

    func strokeRect(_ x: CGFloat, _ y: CGFloat,
                    _ w: CGFloat, _ h: CGFloat) {
        let p = CGMutablePath()
        p.addRect(CGRect(x: x, y: y, width: w, height: h))
        strokePath(p, style: state.stroke)
    }

    func clearRect(_ x: CGFloat, _ y: CGFloat,
                   _ w: CGFloat, _ h: CGFloat) {
        cgContext.clear(CGRect(x: x, y: y, width: w, height: h))
        mutated()
    }

    // MARK: drawImage

    func drawImage(source: ZidoeizoSurface,
                   sx: CGFloat, sy: CGFloat, sw: CGFloat, sh: CGFloat,
                   dx: CGFloat, dy: CGFloat, dw: CGFloat, dh: CGFloat) {
        guard sw != 0, sh != 0, dw != 0, dh != 0 else { return }
        // ソース矩形はソースの論理座標で来る。切り取りは実ピクセル
        // 画像に対して行うため換算する（描画先は自前の CTM が処理する）
        let psx = sx * source.scaleX
        let psy = sy * source.scaleY
        let psw = sw * source.scaleX
        let psh = sh * source.scaleY
        var image = source === self
            ? copiedImage() : source.snapshotImage()
        guard image != nil else { return }
        // ソース矩形で切り取る（負の sw/sh は反転として扱う）
        var srcRect = CGRect(x: psx, y: psy, width: psw, height: psh)
        var flipX = false
        var flipY = false
        if srcRect.width < 0 {
            srcRect.origin.x += srcRect.width
            srcRect.size.width = -srcRect.width
            flipX.toggle()
        }
        if srcRect.height < 0 {
            srcRect.origin.y += srcRect.height
            srcRect.size.height = -srcRect.height
            flipY.toggle()
        }
        let full = CGRect(
            x: 0, y: 0, width: source.width, height: source.height)
        if srcRect != full {
            let clipped = srcRect.intersection(full)
            guard !clipped.isNull, clipped.width > 0,
                  clipped.height > 0 else { return }
            // 切り取りで欠けた分だけ描画先も比例して縮める
            let scaleX = dw / psw
            let scaleY = dh / psh
            let ndx = dx + (clipped.origin.x - srcRect.origin.x)
                * abs(scaleX) * (dw < 0 ? -1 : 1)
            let ndy = dy + (clipped.origin.y - srcRect.origin.y)
                * abs(scaleY) * (dh < 0 ? -1 : 1)
            let ndw = clipped.width * abs(scaleX) * (dw < 0 ? -1 : 1)
            let ndh = clipped.height * abs(scaleY) * (dh < 0 ? -1 : 1)
            image = image?.cropping(to: clipped)
            guard image != nil else { return }
            drawCGImage(
                image!, dx: ndx, dy: ndy, dw: ndw, dh: ndh,
                flipX: flipX, flipY: flipY)
            return
        }
        drawCGImage(
            image!, dx: dx, dy: dy, dw: dw, dh: dh,
            flipX: flipX, flipY: flipY)
    }

    private func drawCGImage(_ image: CGImage,
                             dx: CGFloat, dy: CGFloat,
                             dw: CGFloat, dh: CGFloat,
                             flipX: Bool, flipY: Bool) {
        applyCommon()
        var rect = CGRect(x: dx, y: dy, width: dw, height: dh)
        var fx = flipX
        // CGContext.draw(image) は y 上向き前提で画像を置くため、
        // 反転済みCTM（canvas座標系）では上下が逆になる。
        // 常に1回余分に反転して正立させる（2026-12-19 実機指摘:
        // 天地逆。位置の左右は保たれ上下だけ逆だった）
        var fy = !flipY
        if rect.width < 0 {
            rect.origin.x += rect.width
            rect.size.width = -rect.width
            fx.toggle()
        }
        if rect.height < 0 {
            rect.origin.y += rect.height
            rect.size.height = -rect.height
            fy.toggle()
        }
        if fx || fy {
            cgContext.saveGState()
            cgContext.translateBy(
                x: fx ? rect.origin.x * 2 + rect.width : 0,
                y: fy ? rect.origin.y * 2 + rect.height : 0)
            cgContext.scaleBy(x: fx ? -1 : 1, y: fy ? -1 : 1)
            cgContext.draw(image, in: rect)
            cgContext.restoreGState()
        } else {
            cgContext.draw(image, in: rect)
        }
        mutated()
    }

    /// ネイティブ側（カバー画像の取り込み等）から CGImage を描く
    func drawNativeImage(_ image: CGImage, in rect: CGRect) {
        cgContext.setAlpha(1)
        cgContext.setBlendMode(.normal)
        cgContext.interpolationQuality = .high
        // drawCGImage と同じ上下補正（反転CTM下で正立させる）
        cgContext.saveGState()
        cgContext.translateBy(x: 0, y: rect.origin.y * 2 + rect.height)
        cgContext.scaleBy(x: 1, y: -1)
        cgContext.draw(image, in: rect)
        cgContext.restoreGState()
        mutated()
    }

    // MARK: テキスト

    static func parseFont(_ s: String) -> ZidoeizoParsedFont? {
        // "weight px family, fallback..." / "italic weight px family"
        guard let pxRange = s.range(of: "px") else { return nil }
        let before = String(s[s.startIndex..<pxRange.lowerBound])
        let after = String(s[pxRange.upperBound...])
        let tokens = before.split(separator: " ").map(String.init)
        guard let sizeToken = tokens.last,
              let size = Double(sizeToken), size > 0 else { return nil }
        var weight = 400
        for token in tokens.dropLast() {
            switch token.lowercased() {
            case "bold", "bolder": weight = 700
            case "normal", "lighter": weight = 400
            case "italic", "oblique": break
            default:
                if let w = Int(token) { weight = w }
            }
        }
        let families = after.split(separator: ",").map {
            $0.trimmingCharacters(in: .whitespaces)
                .trimmingCharacters(
                    in: CharacterSet(charactersIn: "\"'"))
        }.filter { !$0.isEmpty }
        guard !families.isEmpty else { return nil }
        return ZidoeizoParsedFont(
            weight: weight, size: CGFloat(size), families: families)
    }

    func setFont(_ s: String) {
        if let parsed = Self.parseFont(s) {
            state.fontString = s
            state.font = parsed
        }
    }

    private func ctFont() -> CTFont {
        fonts.font(
            families: state.font.families, weight: state.font.weight,
            size: state.font.size)
    }

    private func makeLine(_ text: String, color: CGColor?) -> CTLine {
        var attrs: [NSAttributedString.Key: Any] = [
            NSAttributedString.Key(kCTFontAttributeName as String):
                ctFont()
        ]
        if let color {
            attrs[NSAttributedString.Key(
                kCTForegroundColorAttributeName as String)] = color
        }
        let attr = NSAttributedString(string: text, attributes: attrs)
        return CTLineCreateWithAttributedString(attr as CFAttributedString)
    }

    struct TextMetrics {
        var width: CGFloat
        var ascent: CGFloat
        var descent: CGFloat
        var left: CGFloat
        var right: CGFloat
        var typoAscent: CGFloat = 0
        var typoDescent: CGFloat = 0
    }

    /// 計測＋CTLine をキャッシュ付きで返す。colorKey は色の
    /// 識別子（計測のみ・stroke は空文字）。同じ文字列の再描画・
    /// 再計測でグリフ走査を繰り返さない
    private func cachedLine(
        _ text: String, color: CGColor?, colorKey: String
    ) -> (metrics: TextMetrics, line: CTLine) {
        let key = state.fontString + "\u{1}" + colorKey + "\u{1}" + text
        if let hit = textCache[key] { return hit }
        let line = makeLine(text, color: color)
        var ascent: CGFloat = 0
        var descent: CGFloat = 0
        var leading: CGFloat = 0
        let width = CGFloat(CTLineGetTypographicBounds(
            line, &ascent, &descent, &leading))
        let bounds = CTLineGetBoundsWithOptions(
            line, .useGlyphPathBounds)
        let metrics: TextMetrics
        if bounds.isNull || bounds.isEmpty {
            metrics = TextMetrics(
                width: width, ascent: ascent, descent: descent,
                left: 0, right: width,
                typoAscent: ascent, typoDescent: descent)
        } else {
            metrics = TextMetrics(
                width: width,
                ascent: bounds.maxY, descent: -bounds.minY,
                left: -bounds.minX, right: bounds.maxX,
                typoAscent: ascent, typoDescent: descent)
        }
        if textCache.count > 1024 { textCache.removeAll() }
        textCache[key] = (metrics, line)
        return (metrics, line)
    }

    func measureText(_ text: String) -> TextMetrics {
        cachedLine(text, color: nil, colorKey: "").metrics
    }

    private func drawText(_ text: String, x: CGFloat, y: CGFloat,
                          stroke: Bool) {
        guard !text.isEmpty else { return }
        // 面積予算（論理px²）。超過分はこのフレーム描かない。
        // メイン要素が先に描かれるため、落ちるのは主に重ね要素
        let probe = cachedLine(text, color: nil, colorKey: "")
        let area = Double(probe.metrics.width * state.font.size)
        if Self.textAreaUsed + area > Self.textAreaBudget,
           Self.textAreaUsed > 0 {
            return
        }
        Self.textAreaUsed += area
        applyCommon()
        // 基準点（textAlign / textBaseline を解決した左端・ベースライン）。
        let width = probe.metrics.width
        let ascent = probe.metrics.typoAscent
        let descent = probe.metrics.typoDescent
        var originX = x
        switch state.textAlign {
        case "center": originX = x - width / 2
        case "right", "end": originX = x - width
        default: break // left / start
        }
        var baselineY = y
        switch state.textBaseline {
        case "top", "hanging": baselineY = y + ascent
        case "middle": baselineY = y + (ascent - descent) / 2
        case "bottom", "ideographic": baselineY = y - descent
        default: break // alphabetic
        }

        let style = stroke ? state.stroke : state.fill
        let color: CGColor
        let colorKey: String
        switch style.style {
        case .color(let c):
            color = c.cgColor
            colorKey = c.cssString
        case .gradient, .pattern:
            // グラデーション／パターン文字は zidoeizo では使われない。
            // 黒で代替する
            color = CGColor(red: 0, green: 0, blue: 0, alpha: 1)
            colorKey = "#000000"
        }
        let line = stroke
            ? probe.line
            : cachedLine(text, color: color, colorKey: colorKey).line
        cgContext.saveGState()
        if stroke {
            cgContext.setStrokeColor(color)
            cgContext.setLineWidth(state.lineWidth)
            cgContext.setLineJoin(.round)
            cgContext.setTextDrawingMode(.stroke)
        } else {
            cgContext.setFillColor(color)
            cgContext.setTextDrawingMode(.fill)
        }
        // テキスト空間（y 上向き・ベースライン原点）→ ユーザー座標。
        // CTM 側の反転と合わせて正立する
        cgContext.textMatrix = CGAffineTransform(
            a: 1, b: 0, c: 0, d: -1, tx: originX, ty: baselineY)
        CTLineDraw(line, cgContext)
        cgContext.restoreGState()
        mutated()
    }

    func fillText(_ text: String, x: CGFloat, y: CGFloat) {
        drawText(text, x: x, y: y, stroke: false)
    }

    func strokeText(_ text: String, x: CGFloat, y: CGFloat) {
        drawText(text, x: x, y: y, stroke: true)
    }

    // MARK: ピクセル入出力（非 premultiplied RGBA）

    /// getImageData: 範囲外は透明。戻り値は w*h*4 バイト。
    /// 座標は論理座標。論理寸法を持つ場合は最近傍で実ピクセルへ写す
    /// （メイン画面への getImageData は現行 JS では使われていない）。
    func readPixels(x: Int, y: Int, w: Int, h: Int) -> [UInt8] {
        cgContext.flush()
        var out = [UInt8](repeating: 0, count: max(0, w * h * 4))
        guard w > 0, h > 0 else { return out }
        let sxScale = Double(scaleX)
        let syScale = Double(scaleY)
        for row in 0..<h {
            let ly = y + row
            if ly < 0 || ly >= jsHeight { continue }
            let sy = min(height - 1, Int(Double(ly) * syScale))
            for col in 0..<w {
                let lx = x + col
                if lx < 0 || lx >= jsWidth { continue }
                let sx = min(width - 1, Int(Double(lx) * sxScale))
                let si = (sy * width + sx) * 4
                let di = (row * w + col) * 4
                let a = buffer[si + 3]
                if a == 0 { continue }
                if a == 255 {
                    out[di] = buffer[si]
                    out[di + 1] = buffer[si + 1]
                    out[di + 2] = buffer[si + 2]
                    out[di + 3] = 255
                } else {
                    let af = Int(a)
                    out[di] = UInt8(min(255, Int(buffer[si]) * 255 / af))
                    out[di + 1] = UInt8(
                        min(255, Int(buffer[si + 1]) * 255 / af))
                    out[di + 2] = UInt8(
                        min(255, Int(buffer[si + 2]) * 255 / af))
                    out[di + 3] = a
                }
            }
        }
        return out
    }

    /// putImageData: 変換・クリップ・alpha・合成を無視して直接書く。
    /// 座標・寸法は論理座標。論理寸法を持つ場合は実ピクセル側を走査し
    /// 最近傍で写すので、倍率が 1 でなくても穴や取りこぼしが出ない。
    func writePixels(_ pixels: UnsafePointer<UInt8>, count: Int,
                     x: Int, y: Int, w: Int, h: Int) {
        guard w > 0, h > 0, count >= w * h * 4 else { return }
        if logicalWidth == nil && logicalHeight == nil {
            writePixelsPhysical(
                pixels, count: count, x: x, y: y, w: w, h: h)
            return
        }
        let sxScale = Double(scaleX)
        let syScale = Double(scaleY)
        let px0 = max(0, Int((Double(x) * sxScale).rounded(.down)))
        let py0 = max(0, Int((Double(y) * syScale).rounded(.down)))
        let px1 = min(
            width, Int((Double(x + w) * sxScale).rounded(.up)))
        let py1 = min(
            height, Int((Double(y + h) * syScale).rounded(.up)))
        guard px1 > px0, py1 > py0 else { return }
        for dy in py0..<py1 {
            let row = min(
                h - 1, max(0, Int(Double(dy) / syScale) - y))
            for dx in px0..<px1 {
                let col = min(
                    w - 1, max(0, Int(Double(dx) / sxScale) - x))
                let si = (row * w + col) * 4
                let di = (dy * width + dx) * 4
                let a = pixels[si + 3]
                if a == 255 || a == 0 {
                    buffer[di] = a == 0 ? 0 : pixels[si]
                    buffer[di + 1] = a == 0 ? 0 : pixels[si + 1]
                    buffer[di + 2] = a == 0 ? 0 : pixels[si + 2]
                    buffer[di + 3] = a
                } else {
                    let af = Int(a)
                    buffer[di] = UInt8(Int(pixels[si]) * af / 255)
                    buffer[di + 1] = UInt8(
                        Int(pixels[si + 1]) * af / 255)
                    buffer[di + 2] = UInt8(
                        Int(pixels[si + 2]) * af / 255)
                    buffer[di + 3] = a
                }
            }
        }
        mutated()
    }

    private func writePixelsPhysical(
        _ pixels: UnsafePointer<UInt8>, count: Int,
        x: Int, y: Int, w: Int, h: Int
    ) {
        for row in 0..<h {
            let dy = y + row
            if dy < 0 || dy >= height { continue }
            for col in 0..<w {
                let dx = x + col
                if dx < 0 || dx >= width { continue }
                let si = (row * w + col) * 4
                let di = (dy * width + dx) * 4
                let a = pixels[si + 3]
                if a == 255 || a == 0 {
                    buffer[di] = a == 0 ? 0 : pixels[si]
                    buffer[di + 1] = a == 0 ? 0 : pixels[si + 1]
                    buffer[di + 2] = a == 0 ? 0 : pixels[si + 2]
                    buffer[di + 3] = a
                } else {
                    let af = Int(a)
                    buffer[di] = UInt8(Int(pixels[si]) * af / 255)
                    buffer[di + 1] = UInt8(Int(pixels[si + 1]) * af / 255)
                    buffer[di + 2] = UInt8(Int(pixels[si + 2]) * af / 255)
                    buffer[di + 3] = a
                }
            }
        }
        mutated()
    }
}

// MARK: - JavaScriptCore バインディング

/// JS オブジェクトの private data。クラスごとに使う欄が違う。
final class ZidoeizoJSBox {
    var surface: ZidoeizoSurface?
    var gradient: ZidoeizoGradient?
    var pattern: ZidoeizoPattern?
    var imageData: ZidoeizoImageDataBox?
    var matrix = CGAffineTransform.identity
    init() {}
}

final class ZidoeizoImageDataBox {
    let width: Int
    let height: Int
    /// Uint8ClampedArray（protect 保持）
    let dataValue: JSValueRef
    private let jsContext: JSContextRef

    init(width: Int, height: Int,
         jsContext: JSContextRef, dataValue: JSValueRef) {
        self.width = width
        self.height = height
        self.jsContext = jsContext
        self.dataValue = dataValue
        JSValueProtect(jsContext, dataValue)
    }

    deinit { JSValueUnprotect(jsContext, dataValue) }
}

enum ZidoeizoJS {
    // クラス定義は一度だけ作って全コンテキストで共有する
    static var canvasClass: JSClassRef?
    static var contextClass: JSClassRef?
    static var gradientClass: JSClassRef?
    static var patternClass: JSClassRef?
    static var imageDataClass: JSClassRef?
    static var matrixClass: JSClassRef?
    static var plainClass: JSClassRef?
    /// install 時に渡されるフォントレジストリ（生成は直列化前提）
    static var fonts: ZidoeizoFonts?

    // MARK: 値変換ヘルパー

    static func makeString(_ ctx: JSContextRef,
                           _ s: String) -> JSValueRef? {
        guard let js = JSStringCreateWithUTF8CString(s) else { return nil }
        defer { JSStringRelease(js) }
        return JSValueMakeString(ctx, js)
    }

    static func toString(_ ctx: JSContextRef,
                         _ value: JSValueRef?) -> String? {
        guard let value, !JSValueIsUndefined(ctx, value),
              !JSValueIsNull(ctx, value),
              let js = JSValueToStringCopy(ctx, value, nil)
        else { return nil }
        defer { JSStringRelease(js) }
        let size = JSStringGetMaximumUTF8CStringSize(js)
        var buf = [CChar](repeating: 0, count: size)
        _ = JSStringGetUTF8CString(js, &buf, size)
        return String(cString: buf)
    }

    static func arg(_ args: UnsafePointer<JSValueRef?>?,
                    _ count: Int, _ i: Int) -> JSValueRef? {
        guard let args, i < count else { return nil }
        return args[i]
    }

    static func num(_ ctx: JSContextRef?,
                    _ args: UnsafePointer<JSValueRef?>?,
                    _ count: Int, _ i: Int,
                    _ fallback: Double = 0) -> Double {
        guard let ctx, let v = arg(args, count, i) else { return fallback }
        let n = JSValueToNumber(ctx, v, nil)
        return n.isFinite ? n : fallback
    }

    static func cg(_ ctx: JSContextRef?,
                   _ args: UnsafePointer<JSValueRef?>?,
                   _ count: Int, _ i: Int,
                   _ fallback: Double = 0) -> CGFloat {
        CGFloat(num(ctx, args, count, i, fallback))
    }

    static func str(_ ctx: JSContextRef?,
                    _ args: UnsafePointer<JSValueRef?>?,
                    _ count: Int, _ i: Int) -> String? {
        guard let ctx else { return nil }
        return toString(ctx, arg(args, count, i))
    }

    static func boolean(_ ctx: JSContextRef?,
                        _ args: UnsafePointer<JSValueRef?>?,
                        _ count: Int, _ i: Int) -> Bool {
        guard let ctx, let v = arg(args, count, i) else { return false }
        return JSValueToBoolean(ctx, v)
    }

    static func box(_ object: JSObjectRef?) -> ZidoeizoJSBox? {
        guard let object, let raw = JSObjectGetPrivate(object)
        else { return nil }
        return Unmanaged<ZidoeizoJSBox>.fromOpaque(raw)
            .takeUnretainedValue()
    }

    static func surface(_ object: JSObjectRef?) -> ZidoeizoSurface? {
        box(object)?.surface
    }

    static func surface(from value: JSValueRef?,
                        ctx: JSContextRef) -> ZidoeizoSurface? {
        guard let value, JSValueIsObject(ctx, value),
              let object = JSValueToObject(ctx, value, nil)
        else { return nil }
        return surface(object)
    }

    static func setProperty(_ ctx: JSContextRef, _ object: JSObjectRef,
                            _ name: String, _ value: JSValueRef?) {
        guard let js = JSStringCreateWithUTF8CString(name) else { return }
        defer { JSStringRelease(js) }
        JSObjectSetProperty(ctx, object, js, value, 0, nil)
    }

    static func getProperty(_ ctx: JSContextRef, _ object: JSObjectRef,
                            _ name: String) -> JSValueRef? {
        guard let js = JSStringCreateWithUTF8CString(name) else {
            return nil
        }
        defer { JSStringRelease(js) }
        return JSObjectGetProperty(ctx, object, js, nil)
    }

    static func plainObject(_ ctx: JSContextRef) -> JSObjectRef? {
        ensureClasses()
        let box = ZidoeizoJSBox()
        return JSObjectMake(
            ctx, plainClass, Unmanaged.passRetained(box).toOpaque())
    }

    /// Uint8ClampedArray を作る（コンストラクタ経由。型付き配列の
    /// C enum を Swift から直接触らないため）
    static func makeUint8ClampedArray(_ ctx: JSContextRef,
                                      length: Int) -> JSValueRef? {
        let global = JSContextGetGlobalObject(ctx)
        guard let global,
              let ctorValue = getProperty(ctx, global, "Uint8ClampedArray"),
              JSValueIsObject(ctx, ctorValue),
              let ctor = JSValueToObject(ctx, ctorValue, nil)
        else { return nil }
        var args: [JSValueRef?] = [JSValueMakeNumber(ctx, Double(length))]
        return JSObjectCallAsConstructor(ctx, ctor, 1, &args, nil)
    }

    static func typedArrayBytes(_ ctx: JSContextRef,
                                _ value: JSValueRef)
        -> (UnsafeMutablePointer<UInt8>, Int)? {
        guard JSValueIsObject(ctx, value),
              let object = JSValueToObject(ctx, value, nil),
              let ptr = JSObjectGetTypedArrayBytesPtr(ctx, object, nil)
        else { return nil }
        let length = JSObjectGetTypedArrayLength(ctx, object, nil)
        return (ptr.assumingMemoryBound(to: UInt8.self), length)
    }

    // MARK: オブジェクト生成

    static func wrapCanvas(_ ctx: JSContextRef,
                           _ surface: ZidoeizoSurface) -> JSObjectRef? {
        if let existing = surface.canvasJSObject { return existing }
        ensureClasses()
        let box = ZidoeizoJSBox()
        box.surface = surface
        let object = JSObjectMake(
            ctx, canvasClass, Unmanaged.passRetained(box).toOpaque())
        surface.canvasJSObject = object
        return object
    }

    static func wrapContext(_ ctx: JSContextRef,
                            _ surface: ZidoeizoSurface) -> JSObjectRef? {
        if let existing = surface.contextJSObject { return existing }
        ensureClasses()
        let box = ZidoeizoJSBox()
        box.surface = surface
        let object = JSObjectMake(
            ctx, contextClass, Unmanaged.passRetained(box).toOpaque())
        surface.contextJSObject = object
        return object
    }

    static func wrapGradient(_ ctx: JSContextRef,
                             _ gradient: ZidoeizoGradient)
        -> JSObjectRef? {
        ensureClasses()
        let box = ZidoeizoJSBox()
        box.gradient = gradient
        return JSObjectMake(
            ctx, gradientClass, Unmanaged.passRetained(box).toOpaque())
    }

    static func wrapPattern(_ ctx: JSContextRef,
                            _ pattern: ZidoeizoPattern) -> JSObjectRef? {
        ensureClasses()
        let box = ZidoeizoJSBox()
        box.pattern = pattern
        return JSObjectMake(
            ctx, patternClass, Unmanaged.passRetained(box).toOpaque())
    }

    static func wrapImageData(_ ctx: JSContextRef,
                              _ imageData: ZidoeizoImageDataBox)
        -> JSObjectRef? {
        ensureClasses()
        let box = ZidoeizoJSBox()
        box.imageData = imageData
        return JSObjectMake(
            ctx, imageDataClass, Unmanaged.passRetained(box).toOpaque())
    }

    static func wrapMatrix(_ ctx: JSContextRef,
                           _ matrix: CGAffineTransform) -> JSObjectRef? {
        ensureClasses()
        let box = ZidoeizoJSBox()
        box.matrix = matrix
        return JSObjectMake(
            ctx, matrixClass, Unmanaged.passRetained(box).toOpaque())
    }

    /// fillStyle / strokeStyle への代入を解釈する
    static func styleFromValue(_ ctx: JSContextRef,
                               _ value: JSValueRef?)
        -> ZidoeizoStyleBox? {
        guard let value else { return nil }
        if JSValueIsString(ctx, value) {
            guard let s = toString(ctx, value),
                  let color = ZidoeizoColor.parse(s) else { return nil }
            return ZidoeizoStyleBox(color: color)
        }
        if JSValueIsObject(ctx, value),
           let object = JSValueToObject(ctx, value, nil),
           let box = box(object) {
            if let gradient = box.gradient {
                return ZidoeizoStyleBox(
                    style: .gradient(gradient),
                    jsContext: ctx, jsValue: value)
            }
            if let pattern = box.pattern {
                return ZidoeizoStyleBox(
                    style: .pattern(pattern),
                    jsContext: ctx, jsValue: value)
            }
        }
        return nil
    }

    // MARK: クラス定義

    private static func staticFunctions(
        _ entries: [(String, JSObjectCallAsFunctionCallback)]
    ) -> UnsafePointer<JSStaticFunction> {
        let buffer = UnsafeMutableBufferPointer<JSStaticFunction>
            .allocate(capacity: entries.count + 1)
        for (i, entry) in entries.enumerated() {
            buffer[i] = JSStaticFunction(
                name: strdup(entry.0), callAsFunction: entry.1,
                attributes: 0)
        }
        buffer[entries.count] = JSStaticFunction(
            name: nil, callAsFunction: nil, attributes: 0)
        return UnsafePointer(buffer.baseAddress!)
    }

    private static func staticValues(
        _ entries: [(String, JSObjectGetPropertyCallback?,
                      JSObjectSetPropertyCallback?)]
    ) -> UnsafePointer<JSStaticValue> {
        let buffer = UnsafeMutableBufferPointer<JSStaticValue>
            .allocate(capacity: entries.count + 1)
        for (i, entry) in entries.enumerated() {
            buffer[i] = JSStaticValue(
                name: strdup(entry.0), getProperty: entry.1,
                setProperty: entry.2, attributes: 0)
        }
        buffer[entries.count] = JSStaticValue(
            name: nil, getProperty: nil, setProperty: nil,
            attributes: 0)
        return UnsafePointer(buffer.baseAddress!)
    }

    private static func makeClass(
        name: String,
        functions: [(String, JSObjectCallAsFunctionCallback)] = [],
        values: [(String, JSObjectGetPropertyCallback?,
                  JSObjectSetPropertyCallback?)] = [],
        constructor: JSObjectCallAsConstructorCallback? = nil
    ) -> JSClassRef? {
        var def = kJSClassDefinitionEmpty
        def.className = UnsafePointer(strdup(name))
        def.finalize = zidoeizoJSFinalize
        if !functions.isEmpty {
            def.staticFunctions = staticFunctions(functions)
        }
        if !values.isEmpty {
            def.staticValues = staticValues(values)
        }
        def.callAsConstructor = constructor
        return JSClassCreate(&def)
    }

    static func ensureClasses() {
        guard canvasClass == nil else { return }
        plainClass = makeClass(name: "ZidoeizoPlain")
        canvasClass = makeClass(
            name: "OffscreenCanvas",
            functions: [("getContext", zidoeizoCanvasGetContext)],
            values: [
                ("width", zidoeizoCanvasGetWidth,
                 zidoeizoCanvasSetWidth),
                ("height", zidoeizoCanvasGetHeight,
                 zidoeizoCanvasSetHeight),
            ],
            constructor: zidoeizoCanvasConstructor)
        contextClass = makeClass(
            name: "CanvasRenderingContext2D",
            functions: [
                ("save", zidoeizoCtxSave),
                ("restore", zidoeizoCtxRestore),
                ("beginPath", zidoeizoCtxBeginPath),
                ("closePath", zidoeizoCtxClosePath),
                ("moveTo", zidoeizoCtxMoveTo),
                ("lineTo", zidoeizoCtxLineTo),
                ("quadraticCurveTo", zidoeizoCtxQuadraticCurveTo),
                ("bezierCurveTo", zidoeizoCtxBezierCurveTo),
                ("arc", zidoeizoCtxArc),
                ("arcTo", zidoeizoCtxArcTo),
                ("ellipse", zidoeizoCtxEllipse),
                ("rect", zidoeizoCtxRect),
                ("roundRect", zidoeizoCtxRoundRect),
                ("fill", zidoeizoCtxFill),
                ("stroke", zidoeizoCtxStroke),
                ("clip", zidoeizoCtxClip),
                ("fillRect", zidoeizoCtxFillRect),
                ("strokeRect", zidoeizoCtxStrokeRect),
                ("clearRect", zidoeizoCtxClearRect),
                ("translate", zidoeizoCtxTranslate),
                ("rotate", zidoeizoCtxRotate),
                ("scale", zidoeizoCtxScale),
                ("transform", zidoeizoCtxTransform),
                ("setTransform", zidoeizoCtxSetTransform),
                ("getTransform", zidoeizoCtxGetTransform),
                ("drawImage", zidoeizoCtxDrawImage),
                ("createLinearGradient",
                 zidoeizoCtxCreateLinearGradient),
                ("createRadialGradient",
                 zidoeizoCtxCreateRadialGradient),
                ("createPattern", zidoeizoCtxCreatePattern),
                ("createImageData", zidoeizoCtxCreateImageData),
                ("getImageData", zidoeizoCtxGetImageData),
                ("putImageData", zidoeizoCtxPutImageData),
                ("measureText", zidoeizoCtxMeasureText),
                ("fillText", zidoeizoCtxFillText),
                ("strokeText", zidoeizoCtxStrokeText),
                ("setLineDash", zidoeizoCtxSetLineDash),
                ("getLineDash", zidoeizoCtxGetLineDash),
            ],
            values: [
                ("canvas", zidoeizoCtxGetCanvas, nil),
                ("fillStyle", zidoeizoCtxGetFillStyle,
                 zidoeizoCtxSetFillStyle),
                ("strokeStyle", zidoeizoCtxGetStrokeStyle,
                 zidoeizoCtxSetStrokeStyle),
                ("globalAlpha", zidoeizoCtxGetGlobalAlpha,
                 zidoeizoCtxSetGlobalAlpha),
                ("globalCompositeOperation",
                 zidoeizoCtxGetComposite, zidoeizoCtxSetComposite),
                ("lineWidth", zidoeizoCtxGetLineWidth,
                 zidoeizoCtxSetLineWidth),
                ("lineCap", zidoeizoCtxGetLineCap,
                 zidoeizoCtxSetLineCap),
                ("lineJoin", zidoeizoCtxGetLineJoin,
                 zidoeizoCtxSetLineJoin),
                ("miterLimit", zidoeizoCtxGetMiterLimit,
                 zidoeizoCtxSetMiterLimit),
                ("font", zidoeizoCtxGetFont, zidoeizoCtxSetFont),
                ("textAlign", zidoeizoCtxGetTextAlign,
                 zidoeizoCtxSetTextAlign),
                ("textBaseline", zidoeizoCtxGetTextBaseline,
                 zidoeizoCtxSetTextBaseline),
                ("imageSmoothingEnabled", zidoeizoCtxGetSmoothing,
                 zidoeizoCtxSetSmoothing),
            ])
        gradientClass = makeClass(
            name: "CanvasGradient",
            functions: [("addColorStop", zidoeizoGradientAddColorStop)])
        patternClass = makeClass(
            name: "CanvasPattern",
            functions: [("setTransform", zidoeizoPatternSetTransform)])
        imageDataClass = makeClass(
            name: "ImageData",
            values: [
                ("width", zidoeizoImageDataGetWidth, nil),
                ("height", zidoeizoImageDataGetHeight, nil),
                ("data", zidoeizoImageDataGetData, nil),
            ],
            constructor: zidoeizoImageDataConstructor)
        matrixClass = makeClass(
            name: "DOMMatrix",
            functions: [
                ("translateSelf", zidoeizoMatrixTranslateSelf),
                ("rotateSelf", zidoeizoMatrixRotateSelf),
                ("scaleSelf", zidoeizoMatrixScaleSelf),
                ("multiplySelf", zidoeizoMatrixMultiplySelf),
                ("invertSelf", zidoeizoMatrixInvertSelf),
                ("translate", zidoeizoMatrixTranslate),
                ("rotate", zidoeizoMatrixRotate),
                ("scale", zidoeizoMatrixScale),
            ],
            values: [
                ("a", zidoeizoMatrixGetA, zidoeizoMatrixSetA),
                ("b", zidoeizoMatrixGetB, zidoeizoMatrixSetB),
                ("c", zidoeizoMatrixGetC, zidoeizoMatrixSetC),
                ("d", zidoeizoMatrixGetD, zidoeizoMatrixSetD),
                ("e", zidoeizoMatrixGetE, zidoeizoMatrixSetE),
                ("f", zidoeizoMatrixGetF, zidoeizoMatrixSetF),
            ],
            constructor: zidoeizoMatrixConstructor)
    }

    /// グローバルへ OffscreenCanvas / DOMMatrix / ImageData を置く
    static func install(into ctx: JSGlobalContextRef,
                        fonts: ZidoeizoFonts) {
        self.fonts = fonts
        ensureClasses()
        guard let global = JSContextGetGlobalObject(ctx) else { return }
        for (name, cls) in [
            ("OffscreenCanvas", canvasClass),
            ("DOMMatrix", matrixClass),
            ("ImageData", imageDataClass),
        ] {
            let box = ZidoeizoJSBox()
            if let object = JSObjectMake(
                ctx, cls, Unmanaged.passRetained(box).toOpaque()) {
                setProperty(ctx, global, name, object)
            }
        }
    }
}

// MARK: - JS コールバック
// 全て @convention(c) 互換のトップレベル関数。捕捉はしない。

private typealias JSFnArgs = UnsafePointer<JSValueRef?>?
private typealias JSExc = UnsafeMutablePointer<JSValueRef?>?

private func zidoeizoJSFinalize(_ object: JSObjectRef?) {
    guard let object, let raw = JSObjectGetPrivate(object) else { return }
    let box = Unmanaged<ZidoeizoJSBox>.fromOpaque(raw)
        .takeRetainedValue()
    // サーフェス側の弱い参照を消す（同一性保持用ポインタの dangling 防止）
    if let surface = box.surface {
        if surface.canvasJSObject == object {
            surface.canvasJSObject = nil
        }
        if surface.contextJSObject == object {
            surface.contextJSObject = nil
        }
    }
}

// MARK: OffscreenCanvas

private func zidoeizoCanvasConstructor(
    _ ctx: JSContextRef?, _ constructor: JSObjectRef?,
    _ count: Int, _ args: JSFnArgs, _ exception: JSExc
) -> JSObjectRef? {
    guard let ctx, let fonts = ZidoeizoJS.fonts else { return nil }
    let w = max(1, Int(ZidoeizoJS.num(ctx, args, count, 0, 300)))
    let h = max(1, Int(ZidoeizoJS.num(ctx, args, count, 1, 150)))
    // 実ピクセル上限（Miyoo版が395x395で回していた知見の移植）。
    // JS には論理寸法（1080等）のまま見せ、実描画は上限へ縮める。
    // 2色グラフィック主体のため表示拡大の甘さは目立ちにくい
    let cap = 576
    let surface: ZidoeizoSurface
    if max(w, h) > cap {
        let scale = Double(cap) / Double(max(w, h))
        surface = ZidoeizoSurface(
            width: max(1, Int((Double(w) * scale).rounded())),
            height: max(1, Int((Double(h) * scale).rounded())),
            fonts: fonts, logicalWidth: w, logicalHeight: h)
    } else {
        surface = ZidoeizoSurface(width: w, height: h, fonts: fonts)
    }
    return ZidoeizoJS.wrapCanvas(ctx, surface)
}

private func zidoeizoCanvasGetContext(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    guard let ctx, let surface = ZidoeizoJS.surface(thisObject)
    else { return nil }
    guard ZidoeizoJS.str(ctx, args, count, 0) == "2d" else {
        return JSValueMakeNull(ctx)
    }
    return ZidoeizoJS.wrapContext(ctx, surface)
}

private func zidoeizoCanvasGetWidth(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? {
    guard let ctx, let s = ZidoeizoJS.surface(object) else { return nil }
    return JSValueMakeNumber(ctx, Double(s.jsWidth))
}

private func zidoeizoCanvasSetWidth(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?, _ value: JSValueRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> Bool {
    guard let ctx, let s = ZidoeizoJS.surface(object), let value
    else { return false }
    let w = Int(JSValueToNumber(ctx, value, nil))
    if w > 0 { s.resize(width: w, height: s.jsHeight) }
    return true
}

private func zidoeizoCanvasGetHeight(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? {
    guard let ctx, let s = ZidoeizoJS.surface(object) else { return nil }
    return JSValueMakeNumber(ctx, Double(s.jsHeight))
}

private func zidoeizoCanvasSetHeight(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?, _ value: JSValueRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> Bool {
    guard let ctx, let s = ZidoeizoJS.surface(object), let value
    else { return false }
    let h = Int(JSValueToNumber(ctx, value, nil))
    if h > 0 { s.resize(width: s.jsWidth, height: h) }
    return true
}

// MARK: Context2D メソッド

private func ctxSurface(_ thisObject: JSObjectRef?)
    -> ZidoeizoSurface? {
    ZidoeizoJS.surface(thisObject)
}

private func zidoeizoCtxSave(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    ctxSurface(thisObject)?.save()
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxRestore(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    ctxSurface(thisObject)?.restore()
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxBeginPath(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    ctxSurface(thisObject)?.beginPath()
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxClosePath(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    ctxSurface(thisObject)?.closePath()
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxMoveTo(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    ctxSurface(thisObject)?.moveTo(
        ZidoeizoJS.cg(ctx, args, count, 0),
        ZidoeizoJS.cg(ctx, args, count, 1))
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxLineTo(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    ctxSurface(thisObject)?.lineTo(
        ZidoeizoJS.cg(ctx, args, count, 0),
        ZidoeizoJS.cg(ctx, args, count, 1))
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxQuadraticCurveTo(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    ctxSurface(thisObject)?.quadraticCurveTo(
        ZidoeizoJS.cg(ctx, args, count, 0),
        ZidoeizoJS.cg(ctx, args, count, 1),
        ZidoeizoJS.cg(ctx, args, count, 2),
        ZidoeizoJS.cg(ctx, args, count, 3))
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxBezierCurveTo(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    ctxSurface(thisObject)?.bezierCurveTo(
        ZidoeizoJS.cg(ctx, args, count, 0),
        ZidoeizoJS.cg(ctx, args, count, 1),
        ZidoeizoJS.cg(ctx, args, count, 2),
        ZidoeizoJS.cg(ctx, args, count, 3),
        ZidoeizoJS.cg(ctx, args, count, 4),
        ZidoeizoJS.cg(ctx, args, count, 5))
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxArc(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    ctxSurface(thisObject)?.arc(
        ZidoeizoJS.cg(ctx, args, count, 0),
        ZidoeizoJS.cg(ctx, args, count, 1),
        ZidoeizoJS.cg(ctx, args, count, 2),
        ZidoeizoJS.cg(ctx, args, count, 3),
        ZidoeizoJS.cg(ctx, args, count, 4),
        ZidoeizoJS.boolean(ctx, args, count, 5))
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxArcTo(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    ctxSurface(thisObject)?.arcTo(
        ZidoeizoJS.cg(ctx, args, count, 0),
        ZidoeizoJS.cg(ctx, args, count, 1),
        ZidoeizoJS.cg(ctx, args, count, 2),
        ZidoeizoJS.cg(ctx, args, count, 3),
        ZidoeizoJS.cg(ctx, args, count, 4))
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxEllipse(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    ctxSurface(thisObject)?.ellipse(
        ZidoeizoJS.cg(ctx, args, count, 0),
        ZidoeizoJS.cg(ctx, args, count, 1),
        ZidoeizoJS.cg(ctx, args, count, 2),
        ZidoeizoJS.cg(ctx, args, count, 3),
        ZidoeizoJS.cg(ctx, args, count, 4),
        ZidoeizoJS.cg(ctx, args, count, 5),
        ZidoeizoJS.cg(ctx, args, count, 6),
        ZidoeizoJS.boolean(ctx, args, count, 7))
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxRect(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    ctxSurface(thisObject)?.rect(
        ZidoeizoJS.cg(ctx, args, count, 0),
        ZidoeizoJS.cg(ctx, args, count, 1),
        ZidoeizoJS.cg(ctx, args, count, 2),
        ZidoeizoJS.cg(ctx, args, count, 3))
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxRoundRect(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    guard let ctx else { return nil }
    var radii: [CGFloat] = []
    if let v = ZidoeizoJS.arg(args, count, 4) {
        if JSValueIsNumber(ctx, v) {
            radii = [CGFloat(JSValueToNumber(ctx, v, nil))]
        } else if JSValueIsObject(ctx, v),
                  let object = JSValueToObject(ctx, v, nil) {
            // 配列または {x, y} 形式。先頭要素／x を半径として使う
            if let first = ZidoeizoJS.getProperty(ctx, object, "0"),
               JSValueIsNumber(ctx, first) {
                radii = [CGFloat(JSValueToNumber(ctx, first, nil))]
            } else if let x = ZidoeizoJS.getProperty(ctx, object, "x"),
                      JSValueIsNumber(ctx, x) {
                radii = [CGFloat(JSValueToNumber(ctx, x, nil))]
            }
        }
    }
    ctxSurface(thisObject)?.roundRect(
        ZidoeizoJS.cg(ctx, args, count, 0),
        ZidoeizoJS.cg(ctx, args, count, 1),
        ZidoeizoJS.cg(ctx, args, count, 2),
        ZidoeizoJS.cg(ctx, args, count, 3), radii)
    return JSValueMakeUndefined(ctx)
}

private func zidoeizoCtxFill(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    let evenOdd = ZidoeizoJS.str(ctx, args, count, 0) == "evenodd"
    ctxSurface(thisObject)?.fill(evenOdd: evenOdd)
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxStroke(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    ctxSurface(thisObject)?.stroke()
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxClip(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    let evenOdd = ZidoeizoJS.str(ctx, args, count, 0) == "evenodd"
    ctxSurface(thisObject)?.clip(evenOdd: evenOdd)
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxFillRect(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    ctxSurface(thisObject)?.fillRect(
        ZidoeizoJS.cg(ctx, args, count, 0),
        ZidoeizoJS.cg(ctx, args, count, 1),
        ZidoeizoJS.cg(ctx, args, count, 2),
        ZidoeizoJS.cg(ctx, args, count, 3))
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxStrokeRect(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    ctxSurface(thisObject)?.strokeRect(
        ZidoeizoJS.cg(ctx, args, count, 0),
        ZidoeizoJS.cg(ctx, args, count, 1),
        ZidoeizoJS.cg(ctx, args, count, 2),
        ZidoeizoJS.cg(ctx, args, count, 3))
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxClearRect(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    ctxSurface(thisObject)?.clearRect(
        ZidoeizoJS.cg(ctx, args, count, 0),
        ZidoeizoJS.cg(ctx, args, count, 1),
        ZidoeizoJS.cg(ctx, args, count, 2),
        ZidoeizoJS.cg(ctx, args, count, 3))
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxTranslate(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    ctxSurface(thisObject)?.translate(
        ZidoeizoJS.cg(ctx, args, count, 0),
        ZidoeizoJS.cg(ctx, args, count, 1))
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxRotate(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    ctxSurface(thisObject)?.rotate(
        ZidoeizoJS.cg(ctx, args, count, 0))
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxScale(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    ctxSurface(thisObject)?.scale(
        ZidoeizoJS.cg(ctx, args, count, 0),
        ZidoeizoJS.cg(ctx, args, count, 1))
    return ctx.map { JSValueMakeUndefined($0) }
}

private func matrixFromArgs(
    _ ctx: JSContextRef?, _ args: JSFnArgs, _ count: Int
) -> CGAffineTransform {
    CGAffineTransform(
        a: ZidoeizoJS.cg(ctx, args, count, 0, 1),
        b: ZidoeizoJS.cg(ctx, args, count, 1),
        c: ZidoeizoJS.cg(ctx, args, count, 2),
        d: ZidoeizoJS.cg(ctx, args, count, 3, 1),
        tx: ZidoeizoJS.cg(ctx, args, count, 4),
        ty: ZidoeizoJS.cg(ctx, args, count, 5))
}

private func zidoeizoCtxTransform(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    // transform(matrixObj) 形式にも対応する
    if count == 1, let ctx,
       let m = matrixFromValue(ctx, ZidoeizoJS.arg(args, count, 0)) {
        ctxSurface(thisObject)?.transform(m)
    } else {
        ctxSurface(thisObject)?.transform(
            matrixFromArgs(ctx, args, count))
    }
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxSetTransform(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    if count == 0 {
        ctxSurface(thisObject)?.setTransform(.identity)
    } else if count == 1, let ctx,
              let m = matrixFromValue(
                ctx, ZidoeizoJS.arg(args, count, 0)) {
        ctxSurface(thisObject)?.setTransform(m)
    } else {
        ctxSurface(thisObject)?.setTransform(
            matrixFromArgs(ctx, args, count))
    }
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxGetTransform(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    guard let ctx, let s = ctxSurface(thisObject) else { return nil }
    return ZidoeizoJS.wrapMatrix(ctx, s.state.transform)
}

/// DOMMatrix オブジェクトまたは {a,b,c,d,e,f} から行列を読む
private func matrixFromValue(_ ctx: JSContextRef,
                             _ value: JSValueRef?)
    -> CGAffineTransform? {
    guard let value, JSValueIsObject(ctx, value),
          let object = JSValueToObject(ctx, value, nil)
    else { return nil }
    if let box = ZidoeizoJS.box(object), box.gradient == nil,
       box.pattern == nil, box.surface == nil, box.imageData == nil {
        return box.matrix
    }
    func comp(_ name: String, _ fallback: Double) -> CGFloat {
        guard let v = ZidoeizoJS.getProperty(ctx, object, name),
              JSValueIsNumber(ctx, v) else { return CGFloat(fallback) }
        return CGFloat(JSValueToNumber(ctx, v, nil))
    }
    return CGAffineTransform(
        a: comp("a", 1), b: comp("b", 0), c: comp("c", 0),
        d: comp("d", 1), tx: comp("e", 0), ty: comp("f", 0))
}

private func zidoeizoCtxDrawImage(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    guard let ctx, let dest = ctxSurface(thisObject),
          let source = ZidoeizoJS.surface(
            from: ZidoeizoJS.arg(args, count, 0), ctx: ctx)
    else { return ctx.map { JSValueMakeUndefined($0) } }
    // 既定のソース／描画先サイズはソースの論理寸法
    let sw = CGFloat(source.jsWidth)
    let sh = CGFloat(source.jsHeight)
    switch count {
    case 3:
        dest.drawImage(
            source: source, sx: 0, sy: 0, sw: sw, sh: sh,
            dx: ZidoeizoJS.cg(ctx, args, count, 1),
            dy: ZidoeizoJS.cg(ctx, args, count, 2), dw: sw, dh: sh)
    case 5:
        dest.drawImage(
            source: source, sx: 0, sy: 0, sw: sw, sh: sh,
            dx: ZidoeizoJS.cg(ctx, args, count, 1),
            dy: ZidoeizoJS.cg(ctx, args, count, 2),
            dw: ZidoeizoJS.cg(ctx, args, count, 3),
            dh: ZidoeizoJS.cg(ctx, args, count, 4))
    default:
        dest.drawImage(
            source: source,
            sx: ZidoeizoJS.cg(ctx, args, count, 1),
            sy: ZidoeizoJS.cg(ctx, args, count, 2),
            sw: ZidoeizoJS.cg(ctx, args, count, 3),
            sh: ZidoeizoJS.cg(ctx, args, count, 4),
            dx: ZidoeizoJS.cg(ctx, args, count, 5),
            dy: ZidoeizoJS.cg(ctx, args, count, 6),
            dw: ZidoeizoJS.cg(ctx, args, count, 7),
            dh: ZidoeizoJS.cg(ctx, args, count, 8))
    }
    return JSValueMakeUndefined(ctx)
}

private func zidoeizoCtxCreateLinearGradient(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    guard let ctx else { return nil }
    let gradient = ZidoeizoGradient(kind: .linear(
        x0: ZidoeizoJS.cg(ctx, args, count, 0),
        y0: ZidoeizoJS.cg(ctx, args, count, 1),
        x1: ZidoeizoJS.cg(ctx, args, count, 2),
        y1: ZidoeizoJS.cg(ctx, args, count, 3)))
    return ZidoeizoJS.wrapGradient(ctx, gradient)
}

private func zidoeizoCtxCreateRadialGradient(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    guard let ctx else { return nil }
    let gradient = ZidoeizoGradient(kind: .radial(
        x0: ZidoeizoJS.cg(ctx, args, count, 0),
        y0: ZidoeizoJS.cg(ctx, args, count, 1),
        r0: ZidoeizoJS.cg(ctx, args, count, 2),
        x1: ZidoeizoJS.cg(ctx, args, count, 3),
        y1: ZidoeizoJS.cg(ctx, args, count, 4),
        r1: ZidoeizoJS.cg(ctx, args, count, 5)))
    return ZidoeizoJS.wrapGradient(ctx, gradient)
}

private func zidoeizoCtxCreatePattern(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    guard let ctx,
          let tile = ZidoeizoJS.surface(
            from: ZidoeizoJS.arg(args, count, 0), ctx: ctx)
    else { return ctx.map { JSValueMakeNull($0) } }
    let repetition = ZidoeizoJS.str(ctx, args, count, 1) ?? "repeat"
    return ZidoeizoJS.wrapPattern(
        ctx, ZidoeizoPattern(tile: tile, repetition: repetition))
}

private func makeImageDataObject(
    _ ctx: JSContextRef, width: Int, height: Int,
    pixels: [UInt8]?
) -> JSValueRef? {
    let w = max(1, width)
    let h = max(1, height)
    guard let data = ZidoeizoJS.makeUint8ClampedArray(
        ctx, length: w * h * 4) else { return nil }
    if let pixels, let (ptr, length) = ZidoeizoJS.typedArrayBytes(
        ctx, data) {
        let n = min(length, pixels.count)
        pixels.withUnsafeBufferPointer { src in
            if let base = src.baseAddress {
                ptr.update(from: base, count: n)
            }
        }
    }
    let box = ZidoeizoImageDataBox(
        width: w, height: h, jsContext: ctx, dataValue: data)
    return ZidoeizoJS.wrapImageData(ctx, box)
}

private func zidoeizoCtxCreateImageData(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    guard let ctx else { return nil }
    // createImageData(imageData) 形式
    if count == 1, let v = ZidoeizoJS.arg(args, count, 0),
       JSValueIsObject(ctx, v),
       let object = JSValueToObject(ctx, v, nil),
       let imageData = ZidoeizoJS.box(object)?.imageData {
        return makeImageDataObject(
            ctx, width: imageData.width, height: imageData.height,
            pixels: nil)
    }
    let w = abs(Int(ZidoeizoJS.num(ctx, args, count, 0)))
    let h = abs(Int(ZidoeizoJS.num(ctx, args, count, 1)))
    return makeImageDataObject(ctx, width: w, height: h, pixels: nil)
}

private func zidoeizoCtxGetImageData(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    guard let ctx, let s = ctxSurface(thisObject) else { return nil }
    var x = Int(ZidoeizoJS.num(ctx, args, count, 0))
    var y = Int(ZidoeizoJS.num(ctx, args, count, 1))
    var w = Int(ZidoeizoJS.num(ctx, args, count, 2))
    var h = Int(ZidoeizoJS.num(ctx, args, count, 3))
    if w < 0 { x += w; w = -w }
    if h < 0 { y += h; h = -h }
    let pixels = s.readPixels(x: x, y: y, w: w, h: h)
    return makeImageDataObject(
        ctx, width: w, height: h, pixels: pixels)
}

private func zidoeizoCtxPutImageData(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    guard let ctx, let s = ctxSurface(thisObject),
          let v = ZidoeizoJS.arg(args, count, 0),
          JSValueIsObject(ctx, v),
          let object = JSValueToObject(ctx, v, nil),
          let imageData = ZidoeizoJS.box(object)?.imageData,
          let (ptr, length) = ZidoeizoJS.typedArrayBytes(
            ctx, imageData.dataValue)
    else { return ctx.map { JSValueMakeUndefined($0) } }
    let dx = Int(ZidoeizoJS.num(ctx, args, count, 1))
    let dy = Int(ZidoeizoJS.num(ctx, args, count, 2))
    s.writePixels(
        ptr, count: length, x: dx, y: dy,
        w: imageData.width, h: imageData.height)
    return JSValueMakeUndefined(ctx)
}

private func zidoeizoCtxMeasureText(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    guard let ctx, let s = ctxSurface(thisObject),
          let object = ZidoeizoJS.plainObject(ctx)
    else { return nil }
    let text = ZidoeizoJS.str(ctx, args, count, 0) ?? ""
    let m = s.measureText(text)
    func set(_ name: String, _ value: CGFloat) {
        ZidoeizoJS.setProperty(
            ctx, object, name,
            JSValueMakeNumber(ctx, Double(value)))
    }
    set("width", m.width)
    set("actualBoundingBoxAscent", m.ascent)
    set("actualBoundingBoxDescent", m.descent)
    set("actualBoundingBoxLeft", m.left)
    set("actualBoundingBoxRight", m.right)
    return object
}

private func zidoeizoCtxFillText(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    let text = ZidoeizoJS.str(ctx, args, count, 0) ?? ""
    ctxSurface(thisObject)?.fillText(
        text, x: ZidoeizoJS.cg(ctx, args, count, 1),
        y: ZidoeizoJS.cg(ctx, args, count, 2))
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxStrokeText(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    let text = ZidoeizoJS.str(ctx, args, count, 0) ?? ""
    ctxSurface(thisObject)?.strokeText(
        text, x: ZidoeizoJS.cg(ctx, args, count, 1),
        y: ZidoeizoJS.cg(ctx, args, count, 2))
    return ctx.map { JSValueMakeUndefined($0) }
}

private func zidoeizoCtxSetLineDash(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    guard let ctx, let s = ctxSurface(thisObject) else {
        return ctx.map { JSValueMakeUndefined($0) }
    }
    var dash: [CGFloat] = []
    if let v = ZidoeizoJS.arg(args, count, 0),
       JSValueIsObject(ctx, v),
       let object = JSValueToObject(ctx, v, nil),
       let lengthValue = ZidoeizoJS.getProperty(ctx, object, "length"),
       JSValueIsNumber(ctx, lengthValue) {
        let n = Int(JSValueToNumber(ctx, lengthValue, nil))
        for i in 0..<max(0, n) {
            if let item = JSObjectGetPropertyAtIndex(
                ctx, object, UInt32(i), nil),
               JSValueIsNumber(ctx, item) {
                dash.append(CGFloat(JSValueToNumber(ctx, item, nil)))
            }
        }
    }
    // 奇数個は繰り返して偶数個にする（canvas 仕様）
    if dash.count % 2 == 1 { dash += dash }
    s.state.lineDash = dash.filter { $0 >= 0 }
    return JSValueMakeUndefined(ctx)
}

private func zidoeizoCtxGetLineDash(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    guard let ctx, let s = ctxSurface(thisObject) else { return nil }
    var values: [JSValueRef?] = s.state.lineDash.map {
        JSValueMakeNumber(ctx, Double($0))
    }
    return JSObjectMakeArray(ctx, values.count, &values, nil)
}

// MARK: Context2D プロパティ

private func zidoeizoCtxGetCanvas(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? {
    guard let ctx, let s = ctxSurface(object) else { return nil }
    return ZidoeizoJS.wrapCanvas(ctx, s)
}

private func zidoeizoCtxGetFillStyle(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? {
    guard let ctx, let s = ctxSurface(object) else { return nil }
    return s.state.fill.jsValue(in: ctx)
}

private func zidoeizoCtxSetFillStyle(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?, _ value: JSValueRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> Bool {
    guard let ctx, let s = ctxSurface(object) else { return false }
    if let style = ZidoeizoJS.styleFromValue(ctx, value) {
        s.state.fill = style
    }
    return true
}

private func zidoeizoCtxGetStrokeStyle(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? {
    guard let ctx, let s = ctxSurface(object) else { return nil }
    return s.state.stroke.jsValue(in: ctx)
}

private func zidoeizoCtxSetStrokeStyle(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?, _ value: JSValueRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> Bool {
    guard let ctx, let s = ctxSurface(object) else { return false }
    if let style = ZidoeizoJS.styleFromValue(ctx, value) {
        s.state.stroke = style
    }
    return true
}

private func zidoeizoCtxGetGlobalAlpha(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? {
    guard let ctx, let s = ctxSurface(object) else { return nil }
    return JSValueMakeNumber(ctx, Double(s.state.globalAlpha))
}

private func zidoeizoCtxSetGlobalAlpha(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?, _ value: JSValueRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> Bool {
    guard let ctx, let s = ctxSurface(object), let value
    else { return false }
    let a = JSValueToNumber(ctx, value, nil)
    if a.isFinite, a >= 0, a <= 1 { s.state.globalAlpha = CGFloat(a) }
    return true
}

private func zidoeizoCtxGetComposite(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? {
    guard let ctx, let s = ctxSurface(object) else { return nil }
    return ZidoeizoJS.makeString(ctx, s.state.composite)
}

private func zidoeizoCtxSetComposite(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?, _ value: JSValueRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> Bool {
    guard let ctx, let s = ctxSurface(object),
          let v = ZidoeizoJS.toString(ctx, value) else { return false }
    let known = [
        "source-over", "source-in", "source-out", "source-atop",
        "destination-over", "destination-in", "destination-out",
        "destination-atop", "lighter", "copy", "xor",
    ]
    if known.contains(v) { s.state.composite = v }
    return true
}

private func zidoeizoCtxGetLineWidth(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? {
    guard let ctx, let s = ctxSurface(object) else { return nil }
    return JSValueMakeNumber(ctx, Double(s.state.lineWidth))
}

private func zidoeizoCtxSetLineWidth(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?, _ value: JSValueRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> Bool {
    guard let ctx, let s = ctxSurface(object), let value
    else { return false }
    let w = JSValueToNumber(ctx, value, nil)
    if w.isFinite, w > 0 { s.state.lineWidth = CGFloat(w) }
    return true
}

private func zidoeizoCtxGetLineCap(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? {
    guard let ctx, let s = ctxSurface(object) else { return nil }
    return ZidoeizoJS.makeString(ctx, s.state.lineCap)
}

private func zidoeizoCtxSetLineCap(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?, _ value: JSValueRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> Bool {
    guard let ctx, let s = ctxSurface(object),
          let v = ZidoeizoJS.toString(ctx, value) else { return false }
    if ["butt", "round", "square"].contains(v) { s.state.lineCap = v }
    return true
}

private func zidoeizoCtxGetLineJoin(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? {
    guard let ctx, let s = ctxSurface(object) else { return nil }
    return ZidoeizoJS.makeString(ctx, s.state.lineJoin)
}

private func zidoeizoCtxSetLineJoin(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?, _ value: JSValueRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> Bool {
    guard let ctx, let s = ctxSurface(object),
          let v = ZidoeizoJS.toString(ctx, value) else { return false }
    if ["miter", "round", "bevel"].contains(v) { s.state.lineJoin = v }
    return true
}

private func zidoeizoCtxGetMiterLimit(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? {
    guard let ctx, let s = ctxSurface(object) else { return nil }
    return JSValueMakeNumber(ctx, Double(s.state.miterLimit))
}

private func zidoeizoCtxSetMiterLimit(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?, _ value: JSValueRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> Bool {
    guard let ctx, let s = ctxSurface(object), let value
    else { return false }
    let v = JSValueToNumber(ctx, value, nil)
    if v.isFinite, v > 0 { s.state.miterLimit = CGFloat(v) }
    return true
}

private func zidoeizoCtxGetFont(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? {
    guard let ctx, let s = ctxSurface(object) else { return nil }
    return ZidoeizoJS.makeString(ctx, s.state.fontString)
}

private func zidoeizoCtxSetFont(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?, _ value: JSValueRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> Bool {
    guard let ctx, let s = ctxSurface(object),
          let v = ZidoeizoJS.toString(ctx, value) else { return false }
    s.setFont(v)
    return true
}

private func zidoeizoCtxGetTextAlign(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? {
    guard let ctx, let s = ctxSurface(object) else { return nil }
    return ZidoeizoJS.makeString(ctx, s.state.textAlign)
}

private func zidoeizoCtxSetTextAlign(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?, _ value: JSValueRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> Bool {
    guard let ctx, let s = ctxSurface(object),
          let v = ZidoeizoJS.toString(ctx, value) else { return false }
    if ["left", "right", "center", "start", "end"].contains(v) {
        s.state.textAlign = v
    }
    return true
}

private func zidoeizoCtxGetTextBaseline(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? {
    guard let ctx, let s = ctxSurface(object) else { return nil }
    return ZidoeizoJS.makeString(ctx, s.state.textBaseline)
}

private func zidoeizoCtxSetTextBaseline(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?, _ value: JSValueRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> Bool {
    guard let ctx, let s = ctxSurface(object),
          let v = ZidoeizoJS.toString(ctx, value) else { return false }
    let known = [
        "alphabetic", "top", "hanging", "middle", "ideographic",
        "bottom",
    ]
    if known.contains(v) { s.state.textBaseline = v }
    return true
}

private func zidoeizoCtxGetSmoothing(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? {
    guard let ctx, let s = ctxSurface(object) else { return nil }
    return JSValueMakeBoolean(ctx, s.state.smoothing)
}

private func zidoeizoCtxSetSmoothing(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?, _ value: JSValueRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> Bool {
    guard let ctx, let s = ctxSurface(object), let value
    else { return false }
    s.state.smoothing = JSValueToBoolean(ctx, value)
    return true
}

// MARK: Gradient / Pattern

private func zidoeizoGradientAddColorStop(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    guard let ctx,
          let gradient = ZidoeizoJS.box(thisObject)?.gradient,
          let colorString = ZidoeizoJS.str(ctx, args, count, 1),
          let color = ZidoeizoColor.parse(colorString)
    else { return ctx.map { JSValueMakeUndefined($0) } }
    gradient.stops.append((
        offset: ZidoeizoJS.cg(ctx, args, count, 0), color: color))
    return JSValueMakeUndefined(ctx)
}

private func zidoeizoPatternSetTransform(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    guard let ctx,
          let pattern = ZidoeizoJS.box(thisObject)?.pattern
    else { return ctx.map { JSValueMakeUndefined($0) } }
    if count == 0 {
        pattern.transform = .identity
    } else if let m = matrixFromValue(
        ctx, ZidoeizoJS.arg(args, count, 0)) {
        pattern.transform = m
    }
    return JSValueMakeUndefined(ctx)
}

// MARK: ImageData

private func zidoeizoImageDataConstructor(
    _ ctx: JSContextRef?, _ constructor: JSObjectRef?,
    _ count: Int, _ args: JSFnArgs, _ exception: JSExc
) -> JSObjectRef? {
    guard let ctx else { return nil }
    // new ImageData(data, width[, height]) / new ImageData(width, height)
    if count >= 2, let first = ZidoeizoJS.arg(args, count, 0),
       JSValueIsObject(ctx, first),
       let (ptr, length) = ZidoeizoJS.typedArrayBytes(ctx, first) {
        let w = max(1, Int(ZidoeizoJS.num(ctx, args, count, 1)))
        let h = count >= 3
            ? max(1, Int(ZidoeizoJS.num(ctx, args, count, 2)))
            : max(1, length / (w * 4))
        var pixels = [UInt8](repeating: 0, count: w * h * 4)
        let n = min(length, pixels.count)
        for i in 0..<n { pixels[i] = ptr[i] }
        return makeImageDataObject(
            ctx, width: w, height: h, pixels: pixels)
            .flatMap { JSValueToObject(ctx, $0, nil) }
    }
    let w = abs(Int(ZidoeizoJS.num(ctx, args, count, 0)))
    let h = abs(Int(ZidoeizoJS.num(ctx, args, count, 1)))
    return makeImageDataObject(ctx, width: w, height: h, pixels: nil)
        .flatMap { JSValueToObject(ctx, $0, nil) }
}

private func zidoeizoImageDataGetWidth(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? {
    guard let ctx,
          let imageData = ZidoeizoJS.box(object)?.imageData
    else { return nil }
    return JSValueMakeNumber(ctx, Double(imageData.width))
}

private func zidoeizoImageDataGetHeight(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? {
    guard let ctx,
          let imageData = ZidoeizoJS.box(object)?.imageData
    else { return nil }
    return JSValueMakeNumber(ctx, Double(imageData.height))
}

private func zidoeizoImageDataGetData(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? {
    ZidoeizoJS.box(object)?.imageData?.dataValue
}

// MARK: DOMMatrix
// 行列は canvas 変換と同じ規約（x' = a x + c y + e, y' = b x + d y + f）。
// translateSelf 等は現在の行列に後置する: M := M ∘ T

private func matrixBox(_ object: JSObjectRef?) -> ZidoeizoJSBox? {
    ZidoeizoJS.box(object)
}

private func zidoeizoMatrixConstructor(
    _ ctx: JSContextRef?, _ constructor: JSObjectRef?,
    _ count: Int, _ args: JSFnArgs, _ exception: JSExc
) -> JSObjectRef? {
    guard let ctx else { return nil }
    var matrix = CGAffineTransform.identity
    if count == 1, let v = ZidoeizoJS.arg(args, count, 0) {
        if JSValueIsObject(ctx, v),
           let object = JSValueToObject(ctx, v, nil) {
            // 配列 [a,b,c,d,e,f] または {a..f}
            if let lengthValue = ZidoeizoJS.getProperty(
                ctx, object, "length"),
               JSValueIsNumber(ctx, lengthValue),
               Int(JSValueToNumber(ctx, lengthValue, nil)) >= 6 {
                func item(_ i: Int, _ fallback: Double) -> CGFloat {
                    guard let item = JSObjectGetPropertyAtIndex(
                        ctx, object, UInt32(i), nil),
                          JSValueIsNumber(ctx, item)
                    else { return CGFloat(fallback) }
                    return CGFloat(JSValueToNumber(ctx, item, nil))
                }
                matrix = CGAffineTransform(
                    a: item(0, 1), b: item(1, 0), c: item(2, 0),
                    d: item(3, 1), tx: item(4, 0), ty: item(5, 0))
            } else if let m = matrixFromValue(ctx, v) {
                matrix = m
            }
        }
    }
    return ZidoeizoJS.wrapMatrix(ctx, matrix)
}

private func matrixSelf(
    _ ctx: JSContextRef?, _ thisObject: JSObjectRef?,
    _ op: (CGAffineTransform) -> CGAffineTransform
) -> JSValueRef? {
    guard let box = matrixBox(thisObject) else { return thisObject }
    box.matrix = op(box.matrix)
    return thisObject
}

private func zidoeizoMatrixTranslateSelf(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    let t = CGAffineTransform(
        translationX: ZidoeizoJS.cg(ctx, args, count, 0),
        y: ZidoeizoJS.cg(ctx, args, count, 1))
    return matrixSelf(ctx, thisObject) { t.concatenating($0) }
}

private func zidoeizoMatrixRotateSelf(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    // DOMMatrix.rotateSelf は度数
    let degrees = ZidoeizoJS.num(ctx, args, count, 0)
    let r = CGAffineTransform(
        rotationAngle: CGFloat(degrees * .pi / 180))
    return matrixSelf(ctx, thisObject) { r.concatenating($0) }
}

private func zidoeizoMatrixScaleSelf(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    let sx = ZidoeizoJS.cg(ctx, args, count, 0, 1)
    let sy = count > 1 ? ZidoeizoJS.cg(ctx, args, count, 1) : sx
    let s = CGAffineTransform(scaleX: sx, y: sy)
    return matrixSelf(ctx, thisObject) { s.concatenating($0) }
}

private func zidoeizoMatrixMultiplySelf(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    guard let ctx,
          let other = matrixFromValue(
            ctx, ZidoeizoJS.arg(args, count, 0))
    else { return thisObject }
    return matrixSelf(ctx, thisObject) { other.concatenating($0) }
}

private func zidoeizoMatrixInvertSelf(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    matrixSelf(ctx, thisObject) { $0.inverted() }
}

private func matrixDerived(
    _ ctx: JSContextRef?, _ thisObject: JSObjectRef?,
    _ op: (CGAffineTransform) -> CGAffineTransform
) -> JSValueRef? {
    guard let ctx, let box = matrixBox(thisObject) else { return nil }
    return ZidoeizoJS.wrapMatrix(ctx, op(box.matrix))
}

private func zidoeizoMatrixTranslate(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    let t = CGAffineTransform(
        translationX: ZidoeizoJS.cg(ctx, args, count, 0),
        y: ZidoeizoJS.cg(ctx, args, count, 1))
    return matrixDerived(ctx, thisObject) { t.concatenating($0) }
}

private func zidoeizoMatrixRotate(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    let degrees = ZidoeizoJS.num(ctx, args, count, 0)
    let r = CGAffineTransform(
        rotationAngle: CGFloat(degrees * .pi / 180))
    return matrixDerived(ctx, thisObject) { r.concatenating($0) }
}

private func zidoeizoMatrixScale(
    _ ctx: JSContextRef?, _ function: JSObjectRef?,
    _ thisObject: JSObjectRef?, _ count: Int, _ args: JSFnArgs,
    _ exception: JSExc
) -> JSValueRef? {
    let sx = ZidoeizoJS.cg(ctx, args, count, 0, 1)
    let sy = count > 1 ? ZidoeizoJS.cg(ctx, args, count, 1) : sx
    let s = CGAffineTransform(scaleX: sx, y: sy)
    return matrixDerived(ctx, thisObject) { s.concatenating($0) }
}

private func matrixGet(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ keyPath: KeyPath<CGAffineTransform, CGFloat>
) -> JSValueRef? {
    guard let ctx, let box = matrixBox(object) else { return nil }
    return JSValueMakeNumber(ctx, Double(box.matrix[keyPath: keyPath]))
}

private func matrixSet(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ value: JSValueRef?,
    _ keyPath: WritableKeyPath<CGAffineTransform, CGFloat>
) -> Bool {
    guard let ctx, let box = matrixBox(object), let value
    else { return false }
    box.matrix[keyPath: keyPath] = CGFloat(
        JSValueToNumber(ctx, value, nil))
    return true
}

private func zidoeizoMatrixGetA(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? { matrixGet(ctx, object, \.a) }

private func zidoeizoMatrixSetA(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?, _ value: JSValueRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> Bool { matrixSet(ctx, object, value, \.a) }

private func zidoeizoMatrixGetB(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? { matrixGet(ctx, object, \.b) }

private func zidoeizoMatrixSetB(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?, _ value: JSValueRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> Bool { matrixSet(ctx, object, value, \.b) }

private func zidoeizoMatrixGetC(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? { matrixGet(ctx, object, \.c) }

private func zidoeizoMatrixSetC(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?, _ value: JSValueRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> Bool { matrixSet(ctx, object, value, \.c) }

private func zidoeizoMatrixGetD(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? { matrixGet(ctx, object, \.d) }

private func zidoeizoMatrixSetD(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?, _ value: JSValueRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> Bool { matrixSet(ctx, object, value, \.d) }

private func zidoeizoMatrixGetE(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? { matrixGet(ctx, object, \.tx) }

private func zidoeizoMatrixSetE(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?, _ value: JSValueRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> Bool { matrixSet(ctx, object, value, \.tx) }

private func zidoeizoMatrixGetF(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> JSValueRef? { matrixGet(ctx, object, \.ty) }

private func zidoeizoMatrixSetF(
    _ ctx: JSContextRef?, _ object: JSObjectRef?,
    _ name: JSStringRef?, _ value: JSValueRef?,
    _ exception: UnsafeMutablePointer<JSValueRef?>?
) -> Bool { matrixSet(ctx, object, value, \.ty) }
