import AppKit
import CFuekeyCore
import SwiftUI

/// キーコンフィグ節（設定画面の一部）。
/// 割り当ての正本は C コア config の key_bind（SDL キー名文字列）で、
/// 変更はブリッジ経由で即保存され、次回プレイ開始時に game.c へ
/// 渡される。キー名は SDL_GetKeyName 表記に揃える（keycfg.c が
/// SDL_GetKeyFromName で解決するため）。
struct KeyConfigSection: View {
    @State private var keyMode = 7
    @State private var scratchPos = 0
    @State private var binds: [Int: String] = [:]
    @State private var capturingLane: Int?
    @State private var warning: String?
    @StateObject private var capture = KeyCaptureModel()

    private let ink = Color.juiceInk
    private let muted = Color.juiceMuted

    private var modes: [Int] { KeyBindings.modes }
    private var lanes: [Int] { KeyBindings.usedLanes(keyMode) }

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            sectionTitle("KEY CONFIG")
            modeRow
            if keyMode == 5 || keyMode == 7 {
                scratchRow
            }
            laneDiagram
            captureHint
            if let warning {
                Text(warning)
                    .font(.system(size: 13, weight: .semibold))
                    .foregroundStyle(Color.juiceDanger)
            }
            footerRow
        }
        .onAppear(perform: reload)
        .onDisappear { endCapture() }
        .onChange(of: capture.lastKeyName) { name in
            if let name { applyCaptured(name) }
        }
        .onChange(of: capture.didCancel) { cancelled in
            if cancelled { capturingLane = nil }
        }
    }

    // MARK: - 部品

    private func sectionTitle(_ title: String) -> some View {
        HStack(spacing: 7) {
            MSIcon(name: "keyboard", size: 16)
            Text(title)
                .font(.system(size: 13, weight: .semibold,
                              design: .monospaced))
                .tracking(3)
        }
        .foregroundStyle(Color.juiceAccentText)
    }

    private var modeRow: some View {
        HStack(alignment: .center, spacing: 24) {
            VStack(alignment: .leading, spacing: 2) {
                Text(L("キー数モード"))
                    .font(.system(size: 15, weight: .semibold))
                    .foregroundStyle(ink)
                Text(L("モードごとに割り当てを保持します"))
                    .font(.system(size: 12))
                    .foregroundStyle(muted)
                    // 説明文は全文表示を保証する
                    // （SettingsView.row と同じ作法、2026-12-09）
                    .fixedSize(horizontal: false, vertical: true)
            }
            .frame(width: 260, alignment: .leading)
            Picker("", selection: $keyMode) {
                ForEach(modes, id: \.self) { m in
                    Text(m == 9 ? "9 KEYS (PMS)" : "\(m) KEYS").tag(m)
                }
            }
            .pickerStyle(.segmented)
            .frame(width: 460)
            .onChange(of: keyMode) { _ in
                endCapture()
                warning = nil
                reload()
            }
            Spacer(minLength: 0)
        }
    }

    /// スクラッチ位置（5/7keys のみ）。鍵レーンの並びとキー
    /// 割り当ては変えず、プレイ画面でスクラッチレーンを置く
    /// 側だけを選ぶ。モードごとに保持する（config の
    /// scratch_pos_5 / scratch_pos_7）
    private var scratchRow: some View {
        HStack(alignment: .center, spacing: 24) {
            VStack(alignment: .leading, spacing: 2) {
                Text(L("スクラッチ位置"))
                    .font(.system(size: 15, weight: .semibold))
                    .foregroundStyle(ink)
                Text(L("プレイ画面でスクラッチを置く側（このモードのみ）"))
                    .font(.system(size: 12))
                    .foregroundStyle(muted)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .frame(width: 260, alignment: .leading)
            Picker("", selection: $scratchPos) {
                Text(L("左端")).tag(0)
                Text(L("右端")).tag(1)
            }
            .pickerStyle(.segmented)
            .frame(width: 180)
            .onChange(of: scratchPos) { pos in
                AppSettings.setScratchPos(pos, keyMode: keyMode)
            }
            Spacer(minLength: 0)
        }
    }

    // MARK: - レーン図（案D'-2、2026-12-10 本人決定）
    //
    // アプリアイコンの縦線図形を大きくした形。線の文法は
    // LaneFigure のまま（全線同じ長さ、白鍵は下の帯・黒鍵は
    // 上の帯・スクラッチは中央オレンジ）で、キーキャップは
    // 下で一列に揃える。列の並びはプレイ画面のレーン順
    // （DP は 2P が鏡像でスクラッチが外側）。スクラッチ位置
    // 設定を切り替えるとオレンジ線とキャップが端へ移る。
    // 9keys の線色は PMS のレーン色ではなく墨色のままにする
    // （アイコン／キー数フィルタと同じ図形言語を保つため。
    // PMS 色の白・黄はライト地で消える問題もある）

    private enum LaneKind { case scratch, white, black }

    /// プレイ画面のレーン順（左→右）に並べた表示用レーン列
    private var displayLanes: [Int] {
        let used = Set(lanes)
        if keyMode == 9 { return lanes }
        let spOrder = [5, 0, 1, 2, 3, 4, 6, 7]
        let n = (keyMode == 5 || keyMode == 10) ? 6 : 8
        let sp = Array(spOrder.prefix(n)).filter { used.contains($0) }
        if keyMode >= 10 {
            return sp + sp.reversed().map { $0 + 9 }
                .filter { used.contains($0) }
        }
        if scratchPos == 1, sp.contains(5) {
            return sp.filter { $0 != 5 } + [5]
        }
        return sp
    }

    private func laneKind(_ lane: Int) -> LaneKind {
        if keyMode == 9 { return lane % 2 == 0 ? .white : .black }
        let base = lane >= 9 ? lane - 9 : lane
        if base == 5 { return .scratch }
        return [0, 2, 4, 7].contains(base) ? .white : .black
    }

    /// 列の上の短いレーン名。DP は列が細いのでスクラッチだけ
    /// 略記にする（モック案D' の 14keys 帯と同じ表記）
    private func shortLaneLabel(_ lane: Int) -> String {
        if keyMode >= 10 {
            let base = lane >= 9 ? lane - 9 : lane
            let side = lane >= 9 ? "2P" : "1P"
            if base == 5 { return "\(side)\(L("スク"))" }
            return "\(side)\(KeyBindings.laneLabel(mode: 7, lane: base))"
        }
        return KeyBindings.laneLabel(mode: keyMode, lane: lane)
    }

    /// キャップ表示名。DP（12/16列）は列幅が細いため
    /// 長いキー名を略記にする（正式名はツールチップで出す）
    private func capName(_ name: String) -> String {
        guard displayLanes.count > 9 else { return name }
        let abbrev = [
            "Left Shift": "LS", "Right Shift": "RS",
            "Left Ctrl": "LCtrl", "Right Ctrl": "RCtrl",
            "Left Alt": "LAlt", "Right Alt": "RAlt",
            "Left GUI": "LGUI", "Right GUI": "RGUI",
            "CapsLock": "Caps", "Backspace": "BS",
            "Escape": "Esc", "Delete": "Del",
            "PageUp": "PgUp", "PageDown": "PgDn",
            "Return": "Ret", "Keypad Enter": "KPEnt",
        ]
        if let a = abbrev[name] { return a }
        if name.hasPrefix("Keypad ") {
            return "KP" + name.dropFirst("Keypad ".count)
        }
        return name
    }

    private var laneDiagram: some View {
        HStack(alignment: .top,
               spacing: displayLanes.count > 9 ? 4 : 8) {
            ForEach(displayLanes, id: \.self) { lane in
                laneColumn(lane)
            }
        }
        // スクラッチ位置の切替で列が滑って移る
        .animation(.easeOut(duration: 0.25), value: displayLanes)
    }

    private func laneColumn(_ lane: Int) -> some View {
        let capturing = capturingLane == lane
        let kind = laneKind(lane)
        let bind = binds[lane] ?? ""
        return Button(action: { beginCapture(lane) }) {
            VStack(spacing: 10) {
                Text(shortLaneLabel(lane))
                    .font(.system(size: 12, weight: .semibold))
                    .foregroundStyle(capturing
                                     ? Color.juiceAccentText : muted)
                    .lineLimit(1)
                    .minimumScaleFactor(0.75)
                ZStack(alignment: kind == .white ? .bottom
                        : kind == .black ? .top : .center) {
                    Color.clear.frame(height: 108)
                    Capsule()
                        .fill(kind == .scratch
                              ? Color.juiceAccent : ink)
                        .frame(width: 10, height: 62)
                }
                keycap(bind, active: capturing)
            }
            .padding(.vertical, 10)
            .padding(.horizontal, 4)
            .frame(maxWidth: .infinity)
            .background(
                RoundedRectangle(cornerRadius: 12)
                    .fill(capturing ? Color.juiceAccentSoft
                          : Color.clear))
            .overlay(
                RoundedRectangle(cornerRadius: 12)
                    .stroke(capturing ? Color.juiceAccent
                            : Color.clear, lineWidth: 1.5))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .juiceHover(cornerRadius: 12)
        .help("\(KeyBindings.laneLabel(mode: keyMode, lane: lane)): \(bind.isEmpty ? "—" : bind)")
        .accessibilityLabel(
            "\(KeyBindings.laneLabel(mode: keyMode, lane: lane)) \(bind)")
    }

    private func keycap(_ name: String, active: Bool) -> some View {
        let dense = displayLanes.count > 9
        return Text(name.isEmpty ? "—" : capName(name))
            .font(.system(size: dense ? 11 : 13, weight: .bold,
                          design: .monospaced))
            .foregroundStyle(active ? Color.juiceAccentText : ink)
            .lineLimit(1)
            .minimumScaleFactor(0.7)
            .padding(.horizontal, 8)
            .padding(.vertical, 6)
            .frame(maxWidth: dense ? 58 : 118, alignment: .center)
            .background(
                RoundedRectangle(cornerRadius: 6)
                    .fill(active ? Color.juiceAccentSoft
                                 : Color.juiceSurface))
            .overlay(
                RoundedRectangle(cornerRadius: 6)
                    .stroke(active ? Color.juiceAccent : Color.juiceHairlineStrong, lineWidth: 1))
    }

    /// 帯の下の案内。入力待ち中は押下案内に差し替わる
    /// （高さ固定でレイアウトが跳ねないようにする）
    private var captureHint: some View {
        Group {
            if capturingLane != nil {
                Text(L("キーを押してください…（Escで中止）"))
                    .font(.system(size: 13, weight: .semibold))
                    .foregroundStyle(Color.juiceAccentText)
            } else {
                Text(L("列をクリックすると割り当てを変更できます"))
                    .font(.system(size: 12))
                    .foregroundStyle(muted)
            }
        }
        .frame(height: 18, alignment: .leading)
    }

    private var footerRow: some View {
        HStack(alignment: .center, spacing: 24) {
            Text(L("変更は即保存され、次回プレイから効きます"))
                .font(.system(size: 12))
                .foregroundStyle(muted)
                .fixedSize(horizontal: false, vertical: true)
                .frame(width: 260, alignment: .leading)
            Button(action: {
                endCapture()
                KeyBindings.reset(mode: keyMode)
                warning = nil
                reload()
            }) {
                HStack(spacing: 6) {
                    MSIcon(name: "restart_alt", size: 16)
                    Text(L("このモードを既定に戻す"))
                        .font(.system(size: 14, weight: .semibold))
                }
                .padding(.horizontal, 8)
                .padding(.vertical, 5)
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .foregroundStyle(Color.juiceAccentText)
            .juiceHover(cornerRadius: 999)
            Spacer(minLength: 0)
        }
    }

    // MARK: - 動作

    private func reload() {
        AppSettings.loadConfig()
        binds = KeyBindings.allBinds(keyMode)
        scratchPos = AppSettings.scratchPos(keyMode: keyMode)
    }

    private func beginCapture(_ lane: Int) {
        warning = nil
        capturingLane = lane
        capture.start()
    }

    private func endCapture() {
        capture.stop()
        capturingLane = nil
    }

    private func applyCaptured(_ name: String) {
        guard let lane = capturingLane else { return }
        capturingLane = nil
        // 同じモード内の他レーンで使用中なら警告して割り当てない
        if let other = binds.first(where: { $0.key != lane && $0.value == name }) {
            warning = Lf("「%@」は %@ で使用中です", name,
                         KeyBindings.laneLabel(mode: keyMode, lane: other.key))
            return
        }
        warning = nil
        KeyBindings.setBind(mode: keyMode, lane: lane, name: name)
        binds[lane] = name
    }
}

/// Cブリッジ key_bind API のラッパ。
enum KeyBindings {
    /// 対応するキー数モード一覧（5/7/9/10/14）
    static var modes: [Int] {
        (0..<Int(fuekey169_config_key_mode_count())).compactMap {
            let m = Int(fuekey169_config_key_mode_at(Int32($0)))
            return m > 0 ? m : nil
        }
    }

    /// そのモードで使うレーン番号の一覧（表示順は設定リストの
    /// 文法: 両側ともスクラッチ→白1→黒1→白2→黒2→白3→黒3→白4
    /// のレーン順。playview.c の SP_ORDER と同じ並びを 1P/2P
    /// それぞれに適用する。プレイ画面では 2P 側が鏡像配置
    /// （スクラッチが右端）だが、リストでは 2P も鏡像にせず
    /// 1P と同じ順で並べる（2026-12-09 本人指摘: 2P だけ逆順で
    /// スクラッチが最後に来るのは他モードと文法が揃わない）。
    /// PMS は番号順）
    static func usedLanes(_ mode: Int) -> [Int] {
        let used = (0..<18).filter {
            fuekey169_config_key_lane_used(Int32(mode), Int32($0)) != 0
        }
        if mode == 9 { return used }
        let spOrder = [5, 0, 1, 2, 3, 4, 6, 7]
        var order: [Int] = []
        if mode >= 10 {
            let n = mode == 14 ? 8 : 6
            order += spOrder.prefix(n)
            order += spOrder.prefix(n).map { $0 + 9 }
        } else {
            order = spOrder
        }
        let usedSet = Set(used)
        var out = order.filter { usedSet.contains($0) }
        out += used.filter { !order.contains($0) }
        return out
    }

    static func bind(mode: Int, lane: Int) -> String {
        guard let c = fuekey169_config_key_bind(Int32(mode), Int32(lane))
        else { return "" }
        return String(cString: c)
    }

    static func allBinds(_ mode: Int) -> [Int: String] {
        var out: [Int: String] = [:]
        for lane in usedLanes(mode) { out[lane] = bind(mode: mode, lane: lane) }
        return out
    }

    static func setBind(mode: Int, lane: Int, name: String) {
        fuekey169_config_set_key_bind(Int32(mode), Int32(lane), name)
    }

    static func reset(mode: Int) {
        fuekey169_config_reset_key_binds(Int32(mode))
    }

    /// レーンの表示名。番号体系は bms.h / config.c と同じ
    /// （SP 0..7、PMS 0..8、DP 2P は +9）
    static func laneLabel(mode: Int, lane: Int) -> String {
        if mode == 9 { return "K\(lane + 1)" }
        let sp = ["白1", "黒1", "白2", "黒2", "白3", "スクラッチ", "黒3", "白4"]
            .map { L($0) }
        if lane >= 0 && lane < sp.count {
            return mode >= 10 ? "1P \(sp[lane])" : sp[lane]
        }
        if lane >= 9 && lane - 9 < sp.count {
            return "2P \(sp[lane - 9])"
        }
        return Lf("レーン%d", Int32(lane))
    }
}

/// 次のキー押下を1回だけ拾うキャプチャ。
/// keyDown だけでなく、Shift 等の修飾キー単体も拾えるよう
/// flagsChanged も監視する。キャプチャ中の keyDown は飲み込む
/// （ボタン誤作動や他 UI への入力漏れを防ぐ）。
final class KeyCaptureModel: ObservableObject {
    @Published var lastKeyName: String?
    @Published var didCancel = false

    private var keyMonitor: Any?
    private var flagsMonitor: Any?

    func start() {
        stop()
        lastKeyName = nil
        didCancel = false
        keyMonitor = NSEvent.addLocalMonitorForEvents(matching: .keyDown) {
            [weak self] event in
            guard let self else { return event }
            if event.keyCode == 53 { // Escape = 中止
                self.didCancel = true
                self.stop()
                return nil
            }
            if event.isARepeat { return nil }
            if let name = KeyNaming.sdlName(forKeyDown: event) {
                self.lastKeyName = name
                self.stop()
            }
            return nil
        }
        flagsMonitor = NSEvent.addLocalMonitorForEvents(matching: .flagsChanged) {
            [weak self] event in
            guard let self else { return event }
            if let name = KeyNaming.sdlName(forFlagsChanged: event) {
                self.lastKeyName = name
                self.stop()
                return nil
            }
            return event // 離す側のイベントは素通し
        }
    }

    func stop() {
        if let keyMonitor { NSEvent.removeMonitor(keyMonitor) }
        if let flagsMonitor { NSEvent.removeMonitor(flagsMonitor) }
        keyMonitor = nil
        flagsMonitor = nil
    }

    deinit { stop() }
}

/// NSEvent → SDL_GetKeyName 表記の変換。
/// ゲーム側は SDL のイベントで動き、keycfg.c が SDL_GetKeyFromName で
/// 解決するので、保存名は SDL の表記に正確に合わせる必要がある。
enum KeyNaming {
    static func sdlName(forKeyDown event: NSEvent) -> String? {
        if let name = specialKeyNames[event.keyCode] { return name }
        guard let chars = event.charactersIgnoringModifiers,
              let ch = chars.first else { return nil }
        let s = String(ch)
        return ch.isLetter ? s.uppercased() : s
    }

    static func sdlName(forFlagsChanged event: NSEvent) -> String? {
        if event.keyCode == 57 { // Caps Lock（SDL 表記は "CapsLock"）
            return event.modifierFlags.contains(.capsLock) ? "CapsLock" : nil
        }
        guard let entry = modifierKeyNames[event.keyCode] else { return nil }
        // デバイス依存マスクが立っている = 押した側のイベント
        return event.modifierFlags.rawValue & entry.mask != 0 ? entry.name : nil
    }

    /// flagsChanged から（SDL キー名, 押下中か）を返す版。
    /// 演奏中のキー注入（PlaySession）が Shift 等の解放も必要とする
    /// ため、押下だけでなく解放側も名前を返す。
    static func sdlModifierChange(for event: NSEvent)
        -> (name: String, down: Bool)? {
        if event.keyCode == 57 { // Caps Lock
            return ("CapsLock", event.modifierFlags.contains(.capsLock))
        }
        guard let entry = modifierKeyNames[event.keyCode] else { return nil }
        return (entry.name, event.modifierFlags.rawValue & entry.mask != 0)
    }

    /// keyCode → SDL キー名（特殊キーとキーパッド）
    private static let specialKeyNames: [UInt16: String] = [
        36: "Return", 48: "Tab", 49: "Space", 51: "Backspace",
        53: "Escape",
        117: "Delete", 115: "Home", 119: "End",
        116: "PageUp", 121: "PageDown",
        123: "Left", 124: "Right", 125: "Down", 126: "Up",
        122: "F1", 120: "F2", 99: "F3", 118: "F4", 96: "F5", 97: "F6",
        98: "F7", 100: "F8", 101: "F9", 109: "F10", 103: "F11", 111: "F12",
        65: "Keypad .", 67: "Keypad *", 69: "Keypad +", 75: "Keypad /",
        76: "Keypad Enter", 78: "Keypad -", 81: "Keypad =",
        82: "Keypad 0", 83: "Keypad 1", 84: "Keypad 2", 85: "Keypad 3",
        86: "Keypad 4", 87: "Keypad 5", 88: "Keypad 6", 89: "Keypad 7",
        91: "Keypad 8", 92: "Keypad 9",
    ]

    /// keyCode →（SDL キー名, デバイス依存マスク）
    /// マスクは NSEvent.ModifierFlags のデバイス依存ビット
    private static let modifierKeyNames: [UInt16: (name: String, mask: UInt)] = [
        59: ("Left Ctrl", 0x0001),
        56: ("Left Shift", 0x0002),
        60: ("Right Shift", 0x0004),
        55: ("Left GUI", 0x0008),
        54: ("Right GUI", 0x0010),
        58: ("Left Alt", 0x0020),
        61: ("Right Alt", 0x0040),
        62: ("Right Ctrl", 0x2000),
    ]
}
