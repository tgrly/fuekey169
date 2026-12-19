import CoreText
import SwiftUI

/// 全画面アイコン化（2026-12-09 本人承認）の共通部品。
///
/// アイコンは Google Fonts の Material Symbols Outlined
/// （Apache License 2.0）を、使うグリフだけにサブセット化した
/// フォントで単色描画する（= 2値化。色は JuiceTheme のトークン
/// を呼び出し側が foregroundStyle で付ける）。
/// フォントは FILL 0 / FILL 1 の静的インスタンス2本を .app の
/// Resources に同梱し（tools/iconfont/README.md）、FILL の切替は
/// フォント自体の切り替えで行う（★の塗り／輪郭など）。
/// 生成中チップ等の回転は呼び出し側で rotationEffect を付ける。
enum MSFont {
    static let regularName = "MaterialSymbolsOutlined"
    static let filledName = "MaterialSymbolsOutlined-Filled"

    private static var didRegister = false

    /// 同梱フォントをプロセスへ登録する（初回だけ）
    static func registerIfNeeded() {
        guard !didRegister else { return }
        didRegister = true
        for name in [regularName, filledName] {
            if let url = Bundle.main.url(forResource: name,
                                         withExtension: "ttf") {
                CTFontManagerRegisterFontsForURL(
                    url as CFURL, .process, nil)
            }
        }
    }

    /// グリフ名 → コードポイント（PUA）。
    /// 正本は assets/mock/icon-design/fonts/codepoints.txt と
    /// tools/iconfont/make_subset.py の GLYPHS で、3者を揃える
    static let codepoints: [String: UInt32] = [
        "add": 0xE145, "arrow_back": 0xE5C4, "arrow_forward": 0xE5C8,
        "auto_awesome": 0xE65F, "auto_fix_high": 0xE663,
        "bolt": 0xEA0B, "cancel": 0xE888,
        "check_circle": 0xF0BE, "chevron_left": 0xE5CB,
        "chevron_right": 0xE5CC, "close": 0xE5CD, "contrast": 0xEB37,
        "dark_mode": 0xE51C, "delete": 0xE92E, "edit": 0xF097,
        "emoji_events": 0xEA23, "error": 0xF8B6,
        "fast_rewind": 0xE020, "folder": 0xE2C7,
        "folder_open": 0xE2C8, "keyboard": 0xE312,
        "keyboard_arrow_down": 0xE313, "keyboard_arrow_up": 0xE316,
        "language": 0xEA07,
        "library_add": 0xE03C, "library_music": 0xE030,
        "menu_book": 0xEA19,
        "more_horiz": 0xE5D3, "play_arrow": 0xE037,
        "playlist_add": 0xE03B, "queue_music": 0xE03D,
        "replay": 0xE042, "restart_alt": 0xF053, "schedule": 0xEFD6,
        "search": 0xEF7A,
        "settings": 0xE8B8, "smart_display": 0xF06A, "speed": 0xE9E4,
        "sports_esports": 0xEA28, "star": 0xF09A, "stop": 0xE047,
        "storage": 0xE1DB,
        "sync": 0xE627, "visibility": 0xE8F4, "volume_up": 0xE050,
        "warning": 0xF083,
    ]
}

/// Material Symbols のグリフ1つを単色で描くビュー。
/// 色は foregroundStyle（未指定なら環境の文字色）に従う。
struct MSIcon: View {
    let name: String
    var size: CGFloat = 16
    var filled: Bool = false

    var body: some View {
        MSFont.registerIfNeeded()
        let scalar = UnicodeScalar(MSFont.codepoints[name] ?? 0xE8B8)!
        return Text(String(Character(scalar)))
            .font(.custom(filled ? MSFont.filledName
                                 : MSFont.regularName,
                          size: size))
    }
}

/// 列数の図形化（本人の指定例）: 列の本数そのままの縦線。
/// 選曲画面の列数セグメントと設定画面のタイル列数で共用する
///
/// 線幅の均一化（2026-12-09 本人承認）: 線幅 2.6pt・ピッチ
/// 6.1pt はデバイスピクセルに対して端数（@2x で 5.2px／
/// 12.2px）で、RoundedRectangle を HStack で並べる旧実装では
/// LaneFigure と同じ位相依存（バーの位相ごとに画素カバレッジ
/// が変わり太さがバラつく）があった。対策も LaneFigure と
/// 同じで、バーの矩形は ColumnStripShape が displayScale で
/// デバイスピクセル格子へスナップしてから描く。幅がピクセル
/// 整数（@2x で 5px、@1x で 3px）に揃うため、図形全体の
/// 原点が端数位置にあっても等価幅は全バーで一致する。
/// 名目の寸法（線幅 2.6・間隔 3.5・高さ 15）は従来どおり。
struct ColumnFigure: View {
    let count: Int

    @Environment(\.displayScale) private var displayScale

    static let barWidth: CGFloat = 2.6
    static let barSpacing: CGFloat = 3.5
    static let barHeight: CGFloat = 15
    static let barRadius: CGFloat = 1.1

    /// スナップ後の全体幅（Shape の描画と一致させる）
    private var stripWidth: CGFloat {
        let s = max(displayScale, 1)
        func snap(_ v: CGFloat) -> CGFloat { (v * s).rounded() / s }
        guard count > 0 else { return 0 }
        let lastX = snap(CGFloat(count - 1)
                         * (Self.barWidth + Self.barSpacing))
        return lastX + snap(Self.barWidth)
    }

    var body: some View {
        // Shape をそのまま置くと foregroundStyle の色で塗られる
        ColumnStripShape(count: count, scale: displayScale)
            .frame(width: stripWidth, height: Self.barHeight)
    }
}

/// ColumnFigure のバーをデバイスピクセル格子へスナップして
/// 描く Shape（LaneStripShape と同じ方式）。
private struct ColumnStripShape: Shape {
    let count: Int
    let scale: CGFloat

    func path(in rect: CGRect) -> Path {
        let s = max(scale, 1)
        func snap(_ v: CGFloat) -> CGFloat { (v * s).rounded() / s }
        let w = snap(ColumnFigure.barWidth)
        let h = snap(ColumnFigure.barHeight)
        var path = Path()
        for i in 0..<max(count, 0) {
            let x = snap(CGFloat(i)
                         * (ColumnFigure.barWidth
                            + ColumnFigure.barSpacing))
            let r = CGRect(x: rect.minX + x, y: rect.minY,
                           width: w, height: h)
            path.addRoundedRect(
                in: r,
                cornerSize: CGSize(width: ColumnFigure.barRadius,
                                   height: ColumnFigure.barRadius))
        }
        return path
    }
}

/// キーフィルタの図形化: レーン配置そのままの縦線＋小さな数字の
/// 併記（本数が多いと数えにくいため数字を残す）。
///
/// 最終仕様（2026-12-09 本人確定、FIGURE-PROPOSAL-1-VLINES v4）:
/// 線は全て同じ長さにし、意味は縦位置で表す。白鍵＝下の帯、
/// 黒鍵＝上の帯、スクラッチ＝中央・オレンジ（#F97316）。
/// 寸法は現行コードの実値が正: 図形の高さ 13（従来の線の高さ
/// そのまま）、線幅 1.8・間隔 2。線の長さは高さ比 15/26 を
/// 当てた 7.5 で、白鍵の帯は下端揃え（上オフセット 5.5）、
/// 黒鍵は上端揃え（0）、スクラッチは中央（2.75）。
/// 選択中（地がオレンジ）だけスクラッチ線は on-accent 色にし、
/// 色の区別が外れても中央配置と端の位置は残る。
/// スクラッチ線の左右は、5/7keys ではプレイ画面のスクラッチ
/// 位置設定に連動する（scratchRight、2026-12-10 追加）。
/// 既定は左端で、右端設定のときだけ右端に描く。
/// 線の列は実際のレーン順（SP: スクラッチ→白1→黒1→…、
/// PMS: 白黒交互・スクラッチなし、DP: SP 2組で右側は鏡像＝
/// スクラッチが外側）。
///
/// 線幅の均一化（2026-12-09 本人指摘で修正）: 線幅 1.8pt・
/// ピッチ 3.8pt はデバイスピクセルに対して端数（@2x で
/// 3.6px／7.6px）で、RoundedRectangle を並べる旧実装では
/// 各バーの画素カバレッジがバーの位相ごとに変わり、実寸
/// レンダリング実測で等価幅が @2x で 3px と 4px に交互に
/// 分かれた（@1x では 1px と 2px）。対策として、バーの
/// 矩形は LaneStripShape が displayScale でデバイスピクセル
/// 格子へスナップしてから描く。幅がピクセル整数（@2x で
/// 4px、@1x で 2px）に揃うため、図形全体の原点が端数位置
/// にあっても等価幅は全バーで一致する。名目の寸法（線幅
/// 1.8・間隔 2・長さ 7.5・高さ 13）は従来どおり。
struct LaneFigure: View {
    let count: Int
    /// 選択中（地がアクセント色）かどうか。スクラッチ線の色を
    /// 切り替えるために呼び出し側が渡す
    var selected: Bool = false
    /// スクラッチ線を右端に描くかどうか（5/7keys のみ意味を
    /// 持つ）。プレイ画面のスクラッチ位置設定
    /// （scratch_pos_5 / scratch_pos_7）に連動させるため、
    /// 呼び出し側が最新の設定値を渡す（2026-12-10 本人指示）。
    /// 9keys（スクラッチなし）と 10/14keys（両外側）では無効
    var scratchRight: Bool = false

    @Environment(\.displayScale) private var displayScale

    enum Kind { case scratch, white, black }

    static let figureHeight: CGFloat = 13
    static let barLength: CGFloat = 7.5
    static let barWidth: CGFloat = 1.8
    static let barSpacing: CGFloat = 2
    static let barRadius: CGFloat = 0.9

    private var kinds: [Kind] {
        switch count {
        case 9:
            return (0..<9).map { $0 % 2 == 0 ? .white : .black }
        case 10:
            let sp = Self.spKinds(5)
            return sp + sp.reversed()
        case 14:
            let sp = Self.spKinds(7)
            return sp + sp.reversed()
        default:
            let sp = Self.spKinds(count)
            // 5/7keys でスクラッチ右端設定のときは、先頭の
            // スクラッチ線を末尾へ移す（白鍵＝下の帯・黒鍵＝
            // 上の帯・スクラッチ＝中央という文法はそのまま）
            if scratchRight && (count == 5 || count == 7),
               sp.first == .scratch {
                return Array(sp.dropFirst()) + [.scratch]
            }
            return sp
        }
    }

    /// SP のレーン列: スクラッチ＋白黒交互（白始まり）
    private static func spKinds(_ keys: Int) -> [Kind] {
        [.scratch] + (0..<max(keys, 0)).map { $0 % 2 == 0 ? .white : .black }
    }

    /// 線の上オフセット（白鍵＝下の帯／黒鍵＝上の帯／
    /// スクラッチ＝中央）
    static func topOffset(_ kind: Kind) -> CGFloat {
        switch kind {
        case .black: return 0
        case .white: return figureHeight - barLength
        case .scratch: return (figureHeight - barLength) / 2
        }
    }

    private var stripWidth: CGFloat {
        let n = kinds.count
        return CGFloat(n) * Self.barWidth
            + CGFloat(max(n - 1, 0)) * Self.barSpacing
    }

    var body: some View {
        HStack(spacing: 6) {
            ZStack {
                // スクラッチ以外は環境の foregroundStyle で塗る
                LaneStripShape(kinds: kinds, scratchOnly: false,
                               scale: displayScale)
                LaneStripShape(kinds: kinds, scratchOnly: true,
                               scale: displayScale)
                    .fill(selected ? Color.juiceOnAccent
                                   : Color.juiceAccent)
            }
            .frame(width: stripWidth, height: Self.figureHeight)
            Text("\(count)")
                .font(.system(size: 13, weight: .semibold))
        }
    }
}

/// LaneFigure のバーをデバイスピクセル格子へスナップして描く
/// Shape。scratchOnly で描く線種を切り替える（色の付け分け用
/// に2層に分け、スクラッチ以外は呼び出し側の foregroundStyle
/// に従う）。
private struct LaneStripShape: Shape {
    let kinds: [LaneFigure.Kind]
    let scratchOnly: Bool
    let scale: CGFloat

    func path(in rect: CGRect) -> Path {
        let s = max(scale, 1)
        func snap(_ v: CGFloat) -> CGFloat { (v * s).rounded() / s }
        let w = snap(LaneFigure.barWidth)
        let h = snap(LaneFigure.barLength)
        // スナップ後のバーが図形の高さをはみ出さないよう上限
        let maxY = snap(LaneFigure.figureHeight) - h
        var path = Path()
        for (i, kind) in kinds.enumerated() {
            if (kind == .scratch) != scratchOnly { continue }
            let x = snap(CGFloat(i)
                         * (LaneFigure.barWidth + LaneFigure.barSpacing))
            let y = min(snap(LaneFigure.topOffset(kind)), maxY)
            let r = CGRect(x: rect.minX + x, y: rect.minY + y,
                           width: w, height: h)
            path.addRoundedRect(
                in: r,
                cornerSize: CGSize(width: LaneFigure.barRadius,
                                   height: LaneFigure.barRadius))
        }
        return path
    }
}

/// 案2（2026-12-09 採用）: BGA余白モードの見た目そのものの
/// ミニチュア。16:9 枠の中央に 4:3 の絵を置き、余白の付き方を
/// モードごとに描き分ける。グラデーションとぼかし拡散は
/// 2値化できないため、実レンダラ（playview.c）の停止色その
/// ものの段調と、絵の拡散の段調で近似する。
struct MarginModeThumb: View {
    @Environment(\.colorScheme) private var colorScheme
    let mode: Int

    var body: some View {
        Canvas { ctx, size in
            draw(ctx, size)
        }
        .frame(width: 92, height: 52)
        .clipShape(RoundedRectangle(cornerRadius: 4))
        .overlay {
            RoundedRectangle(cornerRadius: 4)
                .strokeBorder(Color.juiceHairlineStrong, lineWidth: 1)
        }
    }

    /// 実レンダラのグラデーション停止色（playview.c と同じ値）
    private static let gradStops: [Color] = [
        Color(red: 1.0, green: 0.624, blue: 0.835),   // #FF9FD5
        Color(red: 0.647, green: 0.478, blue: 0.929),  // #A57AED
        Color.juiceAccent,                            // #F97316
        Color(red: 1.0, green: 0.733, blue: 0.271),    // #FFBB45
    ]

    private func draw(_ ctx: GraphicsContext, _ size: CGSize) {
        let frame = CGRect(origin: .zero, size: size)
        // 中央の絵（4:3、高さいっぱい）
        let pw = size.height * 4 / 3
        let pic = CGRect(x: (size.width - pw) / 2, y: 0,
                         width: pw, height: size.height)
        switch mode {
        case 0:
            // 従来: 絵を引き伸ばして枠いっぱい（余白なし）
            drawPicture(ctx, in: frame)
        case 1:
            // オレンジ単色
            ctx.fill(Path(frame), with: .color(.juiceAccent))
            drawPicture(ctx, in: pic)
        case 2:
            // グラデーション: 停止色の段調（8帯、各帯は停止色）
            let bands = 8
            for i in 0..<bands {
                let t = (Double(i) + 0.5) / Double(bands)
                let idx = min(Self.gradStops.count - 1,
                              Int(t * Double(Self.gradStops.count)))
                let r = CGRect(x: size.width * CGFloat(i) / CGFloat(bands),
                               y: 0,
                               width: size.width / CGFloat(bands) + 1,
                               height: size.height)
                ctx.fill(Path(r), with: .color(Self.gradStops[idx]))
            }
            drawPicture(ctx, in: pic)
        case 3:
            // 外観に追従: ライト=白 / ダーク=黒
            ctx.fill(Path(frame),
                     with: .color(colorScheme == .dark ? .black : .white))
            drawPicture(ctx, in: pic)
        default:
            // ぼかし拡散: 絵のモチーフを大きく薄く広げた段調の
            // 近似の上に、中央の絵を鮮明に置く
            ctx.fill(Path(frame), with: .color(.juiceSurfaceAlt))
            var clipCtx = ctx
            clipCtx.clip(to: Path(frame))
            drawMotif(clipCtx, in: CGRect(
                x: size.width / 2 - pw * 1.1, y: -size.height * 0.6,
                width: pw * 2.2, height: size.height * 2.2),
                      color: .juiceHairlineStrong)
            drawPicture(ctx, in: pic)
        }
    }

    /// 中央の絵: 地＋輪郭＋単純なモチーフ（モックと同じ文法）
    private func drawPicture(_ ctx: GraphicsContext, in rect: CGRect) {
        ctx.fill(Path(rect), with: .color(.juiceSurfaceAlt))
        ctx.stroke(Path(rect), with: .color(.juiceHairlineStrong),
                   lineWidth: 1)
        drawMotif(ctx, in: rect, color: .juiceInk)
    }

    /// 絵のモチーフ（太陽と山）。rect 基準の比率で描くため、
    /// 引き伸ばし時はそのまま歪む
    private func drawMotif(_ ctx: GraphicsContext, in rect: CGRect,
                           color: Color) {
        let sun = CGRect(x: rect.minX + rect.width * 0.16,
                         y: rect.minY + rect.height * 0.16,
                         width: rect.width * 0.24,
                         height: rect.height * 0.32)
        ctx.fill(Path(ellipseIn: sun), with: .color(color))
        var tri = Path()
        tri.move(to: CGPoint(x: rect.minX + rect.width * 0.42,
                             y: rect.maxY))
        tri.addLine(to: CGPoint(x: rect.minX + rect.width * 0.64,
                                y: rect.minY + rect.height * 0.36))
        tri.addLine(to: CGPoint(x: rect.minX + rect.width * 0.90,
                                y: rect.maxY))
        tri.closeSubpath()
        ctx.fill(tri, with: .color(color))
    }
}

/// 案3（2026-12-09 採用）: 音量＝棒の高さの階段。
/// 左から右へ高くなる5本の縦棒で、音量に応じて塗り本数が
/// 変わる（スライダに連動する動的な図形）。塗りはアクセント、
/// 未塗りは罫線色（モックの規則どおり: (i+1)/5 <= fraction）
struct VolumeBarsFigure: View {
    /// 0...1 の音量割合
    let fraction: Double

    var body: some View {
        HStack(alignment: .bottom, spacing: 3) {
            ForEach(0..<5, id: \.self) { i in
                RoundedRectangle(cornerRadius: 1)
                    .fill(Double(i + 1) / 5 <= fraction + 1e-9
                          ? Color.juiceAccent
                          : Color.juiceHairlineStrong)
                    .frame(width: 4, height: 6 + CGFloat(i) * 3)
            }
        }
        .frame(height: 18, alignment: .bottom)
    }
}

/// 案6（2026-12-09 採用）: 判定表示の位置＝レーン帯の中の
/// 判定バー。縦のレーン帯の中で、アクセントのバーの高さ
/// そのものが judge_y_offset（-120...+120、+で下）を表す。
/// 下部の固定線は判定ライン。数値併記は呼び出し側の従来表示
struct JudgePositionFigure: View {
    let offset: Int

    private static let stripWidth: CGFloat = 22
    private static let stripHeight: CGFloat = 40

    var body: some View {
        ZStack {
            RoundedRectangle(cornerRadius: 3)
                .fill(Color.juiceSurfaceAlt)
            RoundedRectangle(cornerRadius: 3)
                .strokeBorder(Color.juiceHairlineStrong, lineWidth: 1)
            // 判定ライン（帯の下部の固定線）
            Rectangle()
                .fill(Color.juiceInk)
                .frame(width: Self.stripWidth - 8, height: 2)
                .offset(y: Self.stripHeight / 2 - 6)
            // 判定ポップアップ位置のバー（帯より左右に張り出す）
            Rectangle()
                .fill(Color.juiceAccent)
                .frame(width: Self.stripWidth + 8, height: 3)
                .offset(y: barOffset)
        }
        .frame(width: Self.stripWidth + 8, height: Self.stripHeight)
    }

    /// バーの中心オフセット。±120px を帯の ±15pt に線形に写す
    private var barOffset: CGFloat {
        CGFloat(max(-120, min(120, offset))) / 120 * 15
    }
}

/// 案7（2026-12-09 採用、設定行のみ）: アップスケール＝
/// ドット格子の粗→細。「解像度が上がる」ことを格子の密度の
/// 対比そのもので描く。タイル上の小チップは格子が潰れるため
/// 現行の「AI ×2」表記のまま（ここは設定行専用）
struct UpscaleFigure: View {
    var body: some View {
        HStack(spacing: 7) {
            dotGrid(n: 3, dot: 5, gap: 4)
            MSIcon(name: "chevron_right", size: 14)
            dotGrid(n: 6, dot: 2.4, gap: 2.2)
            Text("×2")
                .font(.system(size: 13, weight: .bold, design: .monospaced))
        }
    }

    private func dotGrid(n: Int, dot: CGFloat, gap: CGFloat) -> some View {
        VStack(spacing: gap) {
            ForEach(0..<n, id: \.self) { _ in
                HStack(spacing: gap) {
                    ForEach(0..<n, id: \.self) { _ in
                        Circle().frame(width: dot, height: dot)
                    }
                }
            }
        }
    }
}
