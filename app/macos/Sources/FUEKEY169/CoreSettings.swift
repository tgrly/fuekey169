import AppKit
import CFuekeyCore
import Combine
import Foundation

/// 設定画面向けの AppSettings 拡張と、ベストスコアのラッパ。
/// 設定の正本は C コア config（~/Library/Application Support/
/// FUEKEY169/fuekey169.cfg）で、setter はどれも即保存される。
/// ベストスコアの正本も C 側（同フォルダの scores.txt）にある。
extension AppSettings {
    // MARK: 表示

    /// 表示言語（LANG_*: 0=English / 1=简体中文 / 2=日本語（既定） /
    /// 3=한국어。Miyoo版と同じ値体系・並び）
    static var language: Int {
        Int(fuekey169_config_language())
    }

    static func setLanguage(_ lang: Int) {
        fuekey169_config_set_language(Int32(lang))
        // 保存と i18n 反映と同時に観測状態へも流し、切り替えた
        // 瞬間にアプリ全体の文言が切り替わるようにする
        // （AppearanceState のダークモード即時反映と同じ作法）
        LanguageState.shared.update(language: lang)
    }

    static var darkMode: Bool {
        fuekey169_config_dark_mode() != 0
    }

    static func setDarkMode(_ on: Bool) {
        fuekey169_config_set_dark_mode(on ? 1 : 0)
        // 保存と同時に外観状態へも流し、設定画面のトグルが変わった
        // 瞬間にアプリ全体の配色が切り替わるようにする
        // （2026-12-10 本人指示。即時反映）
        AppearanceState.shared.update(darkMode: on)
    }

    /// ロード完了で選曲画面へ自動遷移するか（既定 OFF。
    /// OFF でもタイトル画面での先行読み込みは行い、遷移だけを
    /// 止める。Start（Enter）で選曲画面へ進む）
    static var autoOpenLibrary: Bool {
        fuekey169_config_auto_open_library() != 0
    }

    static func setAutoOpenLibrary(_ on: Bool) {
        fuekey169_config_set_auto_open_library(on ? 1 : 0)
    }

    /// BGA 無し譜面への生成映像（zidoeizo）の表示（既定 ON。
    /// ON のとき土台 BGA が無い譜面は、プレイ中にリアルタイム
    /// 描画した映像を疑似土台 BGA として表示する。描画は
    /// GenBgaLiveController、失敗時は従来表示にフォールバック）
    static var genBga: Bool {
        fuekey169_config_gen_bga() != 0
    }

    static func setGenBga(_ on: Bool) {
        fuekey169_config_gen_bga_set(on ? 1 : 0)
    }

    /// プレイ動画（BGA 動画再生、既定 ON）。OFF では動画 BGA
    /// を再生せず黒表示になる。静止画 BGA と生成映像は別設定
    static var playMovie: Bool {
        fuekey169_config_play_movie() != 0
    }

    static func setPlayMovie(_ on: Bool) {
        fuekey169_config_set_play_movie(on ? 1 : 0)
    }

    /// FAST/SLOW ジャッジ表示（既定 ON）。OFF では判定
    /// ポップアップ脇の FAST / SLOW を出さない
    static var showFastSlow: Bool {
        fuekey169_config_show_fast_slow() != 0
    }

    static func setShowFastSlow(_ on: Bool) {
        fuekey169_config_set_show_fast_slow(on ? 1 : 0)
    }

    /// BGA 余白モード（0=従来 / 1=オレンジ / 2=柑橘グラデ /
    /// 3=外観追従（ライト白/ダーク黒） / 4=ぼかし拡散）
    static var bgaMarginMode: Int {
        Int(fuekey169_config_bga_margin_mode())
    }

    static func setBgaMarginMode(_ mode: Int) {
        fuekey169_config_set_bga_margin_mode(Int32(mode))
    }

    /// 旧プレイ画面ヘッダー表示（0=A/1=B）。キーモード・難易度
    /// 表示の撤廃（2026-12-12）で意味を失い、設定 UI も撤去。
    /// config キー互換のため読み書きだけ残す
    static var headerMode: Int {
        Int(fuekey169_config_header_mode())
    }

    static func setHeaderMode(_ mode: Int) {
        fuekey169_config_set_header_mode(Int32(mode))
    }

    /// オートプレイ（選曲画面のトグル。ON で開始したプレイは
    /// オートプレイになり、結果はベストスコアに記録されない）
    static var autoplay: Bool {
        fuekey169_config_autoplay() != 0
    }

    static func setAutoplay(_ on: Bool) {
        fuekey169_config_set_autoplay(on ? 1 : 0)
    }

    // MARK: プレイ

    static var hispeed: Double {
        fuekey169_config_hispeed()
    }

    static func setHispeed(_ hs: Double) {
        fuekey169_config_set_hispeed(hs)
    }

    /// HS方式（0=倍率（旧式）/ 1=表示時間（新基準））
    static var hsMode: Int {
        Int(fuekey169_config_hs_mode())
    }

    static func setHsMode(_ mode: Int) {
        fuekey169_config_set_hs_mode(Int32(mode))
    }

    /// 新基準のノーツ表示時間（ms、250〜3000）
    static var displayTimeMs: Int {
        Int(fuekey169_config_display_time_ms())
    }

    static func setDisplayTimeMs(_ ms: Int) {
        fuekey169_config_set_display_time_ms(Int32(ms))
    }

    /// 倍率 → 表示時間 ms（設定画面の換算表示用）
    static func displayMs(forHispeed hs: Double) -> Int {
        Int(fuekey169_hs_display_ms_for_hispeed(hs))
    }

    /// 表示時間 ms → 倍率（設定画面の換算表示用）
    static func hispeed(forDisplayMs ms: Int) -> Double {
        fuekey169_hs_hispeed_for_display_ms(Int32(ms))
    }

    /// 判定オフセット（ms、-200〜+200）
    static var offsetMs: Int {
        Int(fuekey169_config_offset_ms())
    }

    static func setOffsetMs(_ ms: Int) {
        fuekey169_config_set_offset_ms(Int32(ms))
    }

    /// 判定表示の縦位置オフセット（px、-120〜+120。+ が下方向）
    static var judgeYOffset: Int {
        Int(fuekey169_config_judge_y_offset())
    }

    static func setJudgeYOffset(_ px: Int) {
        fuekey169_config_set_judge_y_offset(Int32(px))
    }

    /// スクラッチの画面位置（0=左端 / 1=右端、既定 0）。
    /// 対象は 5/7keys のみ（それ以外は常に 0 が返る）
    static func scratchPos(keyMode: Int) -> Int {
        Int(fuekey169_config_scratch_pos(Int32(keyMode)))
    }

    static func setScratchPos(_ pos: Int, keyMode: Int) {
        fuekey169_config_set_scratch_pos(Int32(keyMode), Int32(pos))
    }

    /// マスターボリューム（%、10〜100）
    static var masterVolume: Int {
        Int(fuekey169_config_master_volume())
    }

    static func setMasterVolume(_ pct: Int) {
        fuekey169_config_set_master_volume(Int32(pct))
    }

    // MARK: アップスケール

    /// AIアップスケール（0=OFF / 2=×2 / 4=×4）
    static var upscaleMode: Int {
        Int(fuekey169_config_upscale_mode())
    }

    static func setUpscaleMode(_ mode: Int) {
        fuekey169_config_set_upscale_mode(Int32(mode))
    }

    /// アップスケールモデル（0=animevideov3 / 1=x4plus-anime /
    /// 2=x4plus）
    static var upscaleModel: Int {
        Int(fuekey169_config_upscale_model())
    }

    static func setUpscaleModel(_ model: Int) {
        fuekey169_config_set_upscale_model(Int32(model))
    }
}

/// ダークモードの即時反映のための観測可能な外観状態。
/// 正本は C コア config（AppSettings.darkMode）で、これはその
/// SwiftUI 購読用の鏡像。AppSettings.setDarkMode が保存と同時に
/// ここへも流すため、RootView の preferredColorScheme がトグル
/// 変更と同時に切り替わり、設定画面自身を含むアプリ全体へ
/// その場で反映される（2026-12-10 本人指示）。
final class AppearanceState: ObservableObject {
    static let shared = AppearanceState()

    @Published private(set) var darkMode: Bool

    private init() {
        darkMode = AppSettings.darkMode
    }

    func update(darkMode: Bool) {
        if self.darkMode != darkMode {
            self.darkMode = darkMode
        }
        // Dock アイコンも同じタイミングで切り替える
        // （ライト=AG／ダーク=BA、2026-12-10 本人決定）
        AppDockIcon.apply(darkMode: darkMode)
    }

    /// config の現在値へ寄せる（起動時・画面遷移時など、
    /// config が他の経路で変わり得るタイミングの再読み込み用）
    func reload() {
        update(darkMode: AppSettings.darkMode)
    }
}

/// Dock アイコンのライト／ダーク切替（2026-12-10 本人決定）。
/// 同梱アイコン（Finder／Launchpad 表示、終了時の姿）は AG が
/// 既定で、実行中だけ dark_mode 設定に連動して差し替える:
/// ライト=AG（AppIcon-Light.png）／ダーク=BA（AppIcon-Dark.png）。
/// AppearanceState.update から呼ばれるため、起動時の reload と
/// 設定トグルの変更の両方でその場で切り替わる。終了すると
/// macOS の仕様どおり既定（AG）へ戻る。
enum AppDockIcon {
    private static var lightImage: NSImage?
    private static var darkImage: NSImage?
    private static var didLoad = false
    private static var appliedDark: Bool?

    static func apply(darkMode: Bool) {
        guard Thread.isMainThread else {
            DispatchQueue.main.async { apply(darkMode: darkMode) }
            return
        }
        if appliedDark == darkMode { return }
        if !didLoad {
            didLoad = true
            lightImage = loadImage(named: "AppIcon-Light")
            darkImage = loadImage(named: "AppIcon-Dark")
        }
        guard let image = darkMode ? darkImage : lightImage else { return }
        NSApp.applicationIconImage = image
        appliedDark = darkMode
        fuekey169_shell_log(darkMode
            ? "appicon: dock icon = dark (BA)"
            : "appicon: dock icon = light (AG)")
    }

    private static func loadImage(named name: String) -> NSImage? {
        guard let url = Bundle.main.url(forResource: name,
                                        withExtension: "png") else {
            return nil
        }
        return NSImage(contentsOf: url)
    }
}

/// ベストスコア（Cブリッジ FuekeyBestScore の Swift 表現）。
struct BestScore {
    let score: Int
    let exScore: Int
    let counts: [Int] // PGREAT, GREAT, GOOD, BAD, POOR, EMPTY_POOR
    let maxCombo: Int
    let cleared: Bool
    let fullCombo: Bool
    let playedAt: Date?

    /// "152,340" 形式
    var scoreText: String {
        let f = NumberFormatter()
        f.numberStyle = .decimal
        return f.string(from: NSNumber(value: score)) ?? "\(score)"
    }

    /// タイルやリストに出す短い表記（例: "BEST 152,340 · CLEAR"）
    var shortText: String {
        "BEST \(scoreText) · \(cleared ? "CLEAR" : "FAILED")"
    }

    var dateText: String? {
        guard let playedAt else { return nil }
        let f = DateFormatter()
        f.dateStyle = .short
        f.timeStyle = .none
        return f.string(from: playedAt)
    }
}

/// Cブリッジのベストスコア API ラッパ。初期化は遅延で一度だけ
/// （Library を開かずに直接プレイする開発経路でも記録できるように）。
enum CoreScores {
    private static var initialized = false

    static func initialize() {
        guard !initialized else { return }
        initialized = true
        fuekey169_scores_init(AppSettings.supportDir)
    }

    static func best(path: String) -> BestScore? {
        initialize()
        var out = FuekeyBestScore()
        guard fuekey169_score_best(path, &out) != 0 else { return nil }
        return BestScore(
            score: Int(out.score),
            exScore: Int(out.ex_score),
            counts: [Int(out.count.0), Int(out.count.1), Int(out.count.2),
                     Int(out.count.3), Int(out.count.4), Int(out.count.5)],
            maxCombo: Int(out.max_combo),
            cleared: out.cleared != 0,
            fullCombo: out.full_combo != 0,
            playedAt: out.played_at > 0
                ? Date(timeIntervalSince1970: TimeInterval(out.played_at))
                : nil)
    }

    /// プレイ結果を記録する。ベストが更新されたら true。
    /// オートプレイの結果は呼び出し側で除外すること。
    @discardableResult
    static func record(path: String, result: PlayResultData) -> Bool {
        initialize()
        var r = FuekeyPlayResult()
        r.score = Int32(result.score)
        r.ex_score = Int32(result.exScore)
        r.count.0 = Int32(result.counts[0])
        r.count.1 = Int32(result.counts[1])
        r.count.2 = Int32(result.counts[2])
        r.count.3 = Int32(result.counts[3])
        r.count.4 = Int32(result.counts[4])
        r.count.5 = Int32(result.counts[5])
        r.max_combo = Int32(result.maxCombo)
        r.cleared = result.cleared ? 1 : 0
        r.full_combo = result.fullCombo ? 1 : 0
        return fuekey169_score_record_result(path, &r) != 0
    }
}
