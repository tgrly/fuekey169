import AppKit
import SwiftUI

/// タイトル画面（Juice B / Editorial 風）。
/// 純白基調・巨大見出し・ピル型 CTA のタイポグラフィ中心。
/// リズムマシンのモチーフ装飾は 2026-12-07 本人指示で一旦撤廃
/// （デザイン判断は保留中。新しい装飾は足さない）。
struct ContentView: View {
    /// 「Press Enter — Start」で選曲画面へ遷移する（RootView が差し込む）
    var onOpenLibrary: () -> Void = {}
    /// 「Settings」で設定画面へ遷移する（RootView が差し込む）
    var onOpenSettings: () -> Void = {}
    /// ライブラリ等の初期化が進行中か（RootView が差し込む。
    /// 設定 auto_open_library が ON なら完了次第 RootView が
    /// 自動で選曲画面へ遷移する。既定 OFF では留まる）
    var isLoading = false
    /// ロゴのライト／ダーク切替用。設定の dark_mode の鏡像を
    /// 購読し、トグル変更と同時にロゴ画像も切り替わる
    /// （2026-12-10 本人指示）
    @ObservedObject private var appearance = AppearanceState.shared

    var body: some View {
        ZStack {
            Color.juiceBackground
                .ignoresSafeArea()

            // 背景動画レイヤー（2026-12-10 本人指示）: 生成済み
            // プレビュー GIF を全面に流し、CRT を重ねる。
            // GIF が無ければ何も描かれず現行の見た目のまま
            TitleBackgroundView()
                .ignoresSafeArea()

            HStack(alignment: .center, spacing: 48) {
                VStack(alignment: .leading, spacing: 24) {
                    // ロゴ＋大見出しの組（2026-12-10 本人決定）:
                    // 小見出しテキストを透明背景版アイコン v3
                    // （横幅160pt）に差し替えた。素材の左余白は 0 で
                    // オレンジ線の左端＝素材左端のため、組の左端
                    // （左カラムの配置原点）に置けばオレンジ線と
                    // 大見出しの左端が一致する。
                    // 縦の間隔 17.5pt は「インク間」で合わせた値。
                    // 実機 SF 64pt bold では見出しの行間（1行目の
                    // インク下端→2行目のインク上端）が 32.0pt、
                    // 見出し先頭のインク上余白が 14.5pt あるため、
                    // 配置間隔は 32.0 − 14.5 = 17.5pt とした
                    // （ImageRenderer 実測、2026-12-10）
                    VStack(alignment: .leading, spacing: 17.5) {
                        titleLogo

                        // 大見出しは文言案3（2026-12-10 本人決定）
                        VStack(alignment: .leading, spacing: 2) {
                            Text("Timeless charts.")
                            Text("Modern keys.")
                        }
                        .font(.system(size: 64, weight: .bold))
                        .foregroundStyle(Color.juiceInk)
                        .lineSpacing(0)
                    }

                    // 説明文は本人の添削済み文言・改行位置指定どおり
                    // 3行固定（2026-12-10 本人決定）
                    Text(L("FUEKEYは、不易流行の不易(FUEKI)とキーボードのキー(KEY)を掛け合わせた造語。\nFUEKEY169は、無印版のコアを受け継ぎ、16:9の画面に合わせて生まれた、\nApple Silicon Mac向けのBMS / bmsonプレイヤーです。"))
                        .font(.system(size: 15))
                        .foregroundStyle(Color.juiceMuted)

                    HStack(spacing: 16) {
                        Button(action: onOpenLibrary) {
                            HStack(spacing: 8) {
                                MSIcon(name: "play_arrow", size: 19)
                                Text("Press Enter — Start")
                                    .font(.system(size: 15, weight: .semibold))
                            }
                            .padding(.horizontal, 22)
                            .padding(.vertical, 11)
                        }
                        .buttonStyle(.plain)
                        .background(Color.juiceInk)
                        .foregroundStyle(Color.juiceOnInk)
                        .clipShape(Capsule())
                        .juiceHover(cornerRadius: 999)
                        .keyboardShortcut(.return, modifiers: [])

                        // 「See the library」は Start と同じ遷移先の
                        // 重複導線のため撤廃（2026-12-10 本人決定）

                        // 設定は歯車アイコンのみ（2026-12-09 本人
                        // 指定例）。意味はツールチップで補う
                        Button(action: onOpenSettings) {
                            MSIcon(name: "settings", size: 20)
                                .padding(.horizontal, 10)
                                .padding(.vertical, 6)
                                .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        .foregroundStyle(Color.juiceMuted)
                        .juiceHover(cornerRadius: 999)
                        .help(L("設定"))
                    }
                    .padding(.top, 8)

                    if isLoading {
                        // 読み込み中表示（選曲画面の「読み込み中…」と
                        // 同じ流儀）。完了したら表示は消える（自動遷移
                        // するかは設定 auto_open_library 次第）
                        HStack(spacing: 8) {
                            ProgressView()
                                .controlSize(.small)
                            Text(L("読み込み中…"))
                                .font(.system(size: 13))
                                .foregroundStyle(Color.juiceMuted)
                        }
                    }

                    Text("\(CoreInfo.version)  ·  lanes \(CoreInfo.laneCount) / max \(CoreInfo.laneCountMax)")
                        .font(.system(size: 11, weight: .regular, design: .monospaced))
                        .foregroundStyle(Color.juiceFaint)
                        .padding(.top, 24)
                }

                Spacer(minLength: 0)
            }
            .padding(.horizontal, 72)
            .padding(.vertical, 48)
        }
    }

    /// タイトル画面のロゴ（透明背景版アイコン v3、横幅160pt。
    /// 2026-12-10 本人決定）。ダークモードでは白版
    /// （TitleIcon-Dark.png、墨色要素を大見出しのダーク時
    /// 文字色 #F5F2ED に置換。寸法・配置はライト版と同一）に
    /// 切り替える（2026-12-10 本人指示）。同梱 PNG が無い環境
    /// （プレビュー等）では従来のテキスト表記に落とす。
    @ViewBuilder
    private var titleLogo: some View {
        if let image = TitleLogoImage.image(darkMode: appearance.darkMode) {
            Image(nsImage: image)
                .resizable()
                .interpolation(.high)
                // 素材は 1668×1222（縦は横幅 × 1222/1668）
                .frame(width: 160, height: 160 * 1222 / 1668)
                .accessibilityLabel("FUEKEY169")
        } else {
            Text("FUEKEY169")
                .font(.system(size: 15, weight: .semibold, design: .monospaced))
                .tracking(4)
                .foregroundStyle(Color.juiceAccentText)
        }
    }
}

/// タイトルロゴの同梱 PNG の読み込み。ライト＝TitleIcon.png
/// （墨版）、ダーク＝TitleIcon-Dark.png（白版）。AppDockIcon と
/// 同じ流儀で Bundle.main から引く。白版が欠けた環境では
/// ライト版へ落とす。
private enum TitleLogoImage {
    private static let lightImage = loadImage(named: "TitleIcon")
    private static let darkImage = loadImage(named: "TitleIcon-Dark")

    static func image(darkMode: Bool) -> NSImage? {
        darkMode ? (darkImage ?? lightImage) : lightImage
    }

    private static func loadImage(named name: String) -> NSImage? {
        guard let url = Bundle.main.url(forResource: name,
                                        withExtension: "png") else {
            return nil
        }
        return NSImage(contentsOf: url)
    }
}

#Preview {
    ContentView()
}
