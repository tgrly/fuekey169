import AppKit
import SwiftUI

/// Juice B の配色をライト／ダーク両対応にした共通パレット。
///
/// NSColor のダイナミックプロバイダで解決するため、RootView の
/// preferredColorScheme（config の dark_mode）にそのまま追従する。
/// ライトは従来どおり純白基調（Juice B の本人決定どおり）。
/// ダークは tryjuice.ai の暗色面（地 #0E0B0A／面 #1A1512／
/// 文字 #F5F2ED）に寄せ、アクセント #F97316 は両モード共通。
extension Color {
    private static func juice(light: (Double, Double, Double),
                              dark: (Double, Double, Double)) -> Color {
        Color(nsColor: NSColor(name: nil, dynamicProvider: { appearance in
            let rgb = appearance.bestMatch(from: [.darkAqua, .vibrantDark]) != nil
                ? dark : light
            return NSColor(srgbRed: rgb.0, green: rgb.1, blue: rgb.2,
                           alpha: 1.0)
        }))
    }

    /// 画面の地（ライト: 純白 / ダーク: #0E0B0A）
    static let juiceBackground = juice(light: (1, 1, 1),
                                       dark: (0.055, 0.043, 0.039))
    /// 主文字（ライト: white 0.08 / ダーク: #F5F2ED）
    static let juiceInk = juice(light: (0.08, 0.08, 0.08),
                                dark: (0.961, 0.949, 0.929))
    /// ink 地の上の文字（ライト: 白 / ダーク: ほぼ黒）
    static let juiceOnInk = juice(light: (1, 1, 1),
                                  dark: (0.08, 0.065, 0.055))
    /// 副文字（ライト: white 0.45 / ダーク: クリーム寄りグレー）
    static let juiceMuted = juice(light: (0.45, 0.45, 0.45),
                                  dark: (0.66, 0.63, 0.60))
    /// 第三文字（ライト: 0.46 / ダーク: 控えめなグレー）
    /// ライト 0.58 は白地で 3.0:1 しかなく 11pt の仕様テキストで
    /// 4.5:1 を割っていたため 0.46（4.6:1）に是正（2026-12-06 監査）。
    static let juiceFaint = juice(light: (0.46, 0.46, 0.46),
                                  dark: (0.50, 0.47, 0.45))
    /// アクセント #F97316（塗り・図形・ゲージ等のグラフィック用。両モード共通）
    static let juiceAccent = juice(light: (0.976, 0.451, 0.086),
                                   dark: (0.976, 0.451, 0.086))
    /// アクセントの文字用（ライト: #C2410C = 白地 5.2:1 / ダーク: #F97316
    /// = 暗地 7.0:1）。#F97316 のまま小さい文字に使うと白地で 2.8:1 と
    /// 4.5:1 を大きく割るため、文字ではこちらを使う（2026-12-06 監査）。
    static let juiceAccentText = juice(light: (0.761, 0.255, 0.047),
                                       dark: (0.976, 0.451, 0.086))
    /// 導線ボタンの文字（ライト／ダークとも主文字 juiceInk と同値）。
    /// 「フォルダを選ぶ」はダークでオレンジ文字にせず白にする
    /// （2026-12-09 本人指示）、ライトは隣の設定アイコンと同じ色にする
    /// （2026-12-09 本人指示）。結果として両モードとも主文字色に一致する。
    /// アイコンにも同じ色が乗る。
    static let juiceLinkText = juice(light: (0.08, 0.08, 0.08),
                                     dark: (0.961, 0.949, 0.929))
    /// 警告・破壊的操作の文字（ライト: 白地 5.3:1 / ダーク: 暗地 6.8:1）。
    /// 従来は各画面で赤を直書きしており、片方は 4.4:1 と 4.5:1 を割っていた
    /// ためトークン化して是正（2026-12-06 監査）。
    static let juiceDanger = juice(light: (0.78, 0.20, 0.13),
                                   dark: (0.92, 0.45, 0.35))
    /// アクセント塗りの上の文字（#1A1512。#F97316 に対して 6.5:1。
    /// 白文字だと 2.8:1 で読めないため、選択チップ等はこちらを使う）
    static let juiceOnAccent = juice(light: (0.102, 0.082, 0.071),
                                     dark: (0.102, 0.082, 0.071))
    /// 色反転バッジの地（#F5F2ED。両モードとも固定の明色で、
    /// グリフは juiceOnAccent の濃色。「最近追加」バッジの
    /// 案2＋色反転（2026-12-09 本人決定）用。モードで反転させると
    /// ライト時に暗チップになってしまうため、意図的に両値同一）
    static let juiceChipPaper = juice(light: (0.961, 0.949, 0.929),
                                      dark: (0.961, 0.949, 0.929))
    /// 罫線（ライト: white 0.90 / ダーク: 地との差が出る程度）
    static let juiceHairline = juice(light: (0.90, 0.90, 0.90),
                                     dark: (0.17, 0.15, 0.135))
    /// 強めの罫線（検索欄の下線。ライト: white 0.80）
    static let juiceHairlineStrong = juice(light: (0.80, 0.80, 0.80),
                                           dark: (0.30, 0.27, 0.25))
    /// チップ／ピルの地（ライト: white 0.94 / ダーク: #1A1512）
    static let juiceSurface = juice(light: (0.94, 0.94, 0.94),
                                    dark: (0.102, 0.082, 0.071))
    /// サムネイル地・ゲージ溝（ライト: white 0.92〜0.93 / ダーク: #241D19）
    static let juiceSurfaceAlt = juice(light: (0.925, 0.925, 0.925),
                                       dark: (0.141, 0.114, 0.098))
    /// アクセントの淡い地（キーキャップのアクティブ表示等。
    /// ライト: #FFF2E6 / ダーク: #3A2415）
    static let juiceAccentSoft = juice(light: (1.0, 0.95, 0.90),
                                       dark: (0.227, 0.141, 0.082))
}
