import SwiftUI

/// About 画面に表示する固定情報の集約先。
enum AboutInfo {
    /// GitHub リポジトリの URL。
    static let githubURLString = "https://github.com/tgrly/fuekey169"

    static var githubURL: URL? {
        guard !githubURLString.isEmpty else { return nil }
        return URL(string: githubURLString)
    }
}

/// 「このアプリについて」画面 — Juice B（Editorial）準拠。
/// 選曲画面上部のタイトル「FUEKEY169」のクリックで、設定画面と
/// 同じ作法のオーバーレイとして開く。
/// 記載値は実データから引けるものは実値を出す。
struct AboutView: View {
    var onBack: () -> Void = {}

    private let ink = Color.juiceInk
    private let muted = Color.juiceMuted

    /// バージョンは Info.plist（CFBundleShortVersionString /
    /// CFBundleVersion）の実値を表示する
    private var versionText: String {
        let info = Bundle.main.infoDictionary
        let short = info?["CFBundleShortVersionString"] as? String
        let build = info?["CFBundleVersion"] as? String
        switch (short, build) {
        case let (s?, b?): return s + Lf("（ビルド %@）", b)
        case let (s?, nil): return s
        default: return "—"
        }
    }

    var body: some View {
        VStack(spacing: 0) {
            topBar
            ScrollView {
                VStack(alignment: .leading, spacing: 34) {
                    header
                    appSection
                    languageSection
                    librarySection
                    fontSection
                    linkSection
                    noteSection
                }
                .padding(.horizontal, 56)
                .padding(.vertical, 28)
                .frame(maxWidth: .infinity, alignment: .leading)
            }
        }
        .background(Color.juiceBackground)
    }

    // MARK: - 部品

    private var topBar: some View {
        HStack(spacing: 20) {
            Button(action: onBack) {
                Text(L("ウィンドウを閉じる"))
                    .font(.system(size: 13, weight: .semibold))
                    .padding(.horizontal, 8)
                    .padding(.vertical, 5)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .foregroundStyle(ink)
            .juiceHover(cornerRadius: 999)

            Spacer()

            Text("FUEKEY169")
                .font(.system(size: 12, weight: .semibold, design: .monospaced))
                .tracking(3)
                .foregroundStyle(Color.juiceAccentText)

            Spacer()

            Text(versionText)
                .font(.system(size: 12))
                .foregroundStyle(muted)
        }
        .padding(.horizontal, 56)
        .padding(.vertical, 14)
        .overlay(alignment: .bottom) {
            Rectangle().fill(Color.juiceHairline).frame(height: 1)
        }
    }

    private var header: some View {
        VStack(alignment: .leading, spacing: 8) {
            Text("About.")
                .font(.system(size: 52, weight: .bold))
                .foregroundStyle(ink)
            Text(L("FUEKEY169 は macOS（Apple Silicon）向けの BMS プレイヤーです。"))
                .font(.system(size: 14))
                .foregroundStyle(muted)
                .fixedSize(horizontal: false, vertical: true)
        }
    }

    private func sectionTitle(_ title: String) -> some View {
        Text(L(title))
            .font(.system(size: 13, weight: .semibold,
                          design: .monospaced))
            .tracking(3)
            .foregroundStyle(Color.juiceAccentText)
    }

    /// ラベル（左・固定幅）と値（右）の1行
    private func infoRow(_ label: String, _ value: String) -> some View {
        HStack(alignment: .firstTextBaseline, spacing: 24) {
            Text(L(label))
                .font(.system(size: 15, weight: .semibold))
                .foregroundStyle(ink)
                .frame(width: 190, alignment: .leading)
            Text(L(value))
                .font(.system(size: 14))
                .foregroundStyle(muted)
                .fixedSize(horizontal: false, vertical: true)
            Spacer(minLength: 0)
        }
    }

    // MARK: - 節

    private var appSection: some View {
        VStack(alignment: .leading, spacing: 14) {
            sectionTitle("アプリ")
            infoRow("名前", "FUEKEY169")
            infoRow("バージョン", versionText)
            infoRow("対応環境", "macOS 13 以降 / Apple Silicon")
            infoRow("ライセンス", "GNU General Public License v3.0（GPL-3.0）")
        }
    }

    private var languageSection: some View {
        VStack(alignment: .leading, spacing: 14) {
            sectionTitle("使用言語")
            infoRow("Swift", "UI とアプリシェル")
            infoRow("C", "コアエンジン（譜面解析・判定・描画・サウンド）")
            infoRow("Objective-C", "動画再生ブリッジ")
            infoRow("Python", "補助ツール（曲名ロゴ生成・アップスケール変換）")
        }
    }

    private var librarySection: some View {
        VStack(alignment: .leading, spacing: 14) {
            sectionTitle("ライブラリ / プラグイン")
            infoRow("SDL2", "入力・描画・サウンド")
            infoRow("AVFoundation", "動画 BGA の再生")
            infoRow("pl_mpeg", "MPEG-1 動画のデコード")
            infoRow("stb_vorbis", "OGG Vorbis のデコード")
            infoRow("stb_image / stb_truetype", "画像の読み込み / フォント描画")
            infoRow("QOA", "キー音のデコード")
            infoRow("ffmpeg", "動画 BGA の自動変換（LGPL v2.1 or later。ライセンス表記はアプリ内に同梱）")
            infoRow("Real-ESRGAN", "BGA の AI アップスケール（realesrgan-ncnn-vulkan）")
            infoRow("Pillow / NumPy", "曲名ロゴの生成（同梱の Python ランタイムで実行）")
            infoRow("ZIDOEIZO", "BGA が無い譜面への生成映像（Powered by GOT TO BE REAL, ZIDOEIZO）")
        }
    }

    private var fontSection: some View {
        VStack(alignment: .leading, spacing: 14) {
            sectionTitle("フォント")
            infoRow("Material Symbols Outlined",
                    "画面アイコン（Apache License 2.0。ライセンス表記はアプリ内に同梱）")
            infoRow("Google Fonts 21 書体",
                    "曲名ロゴ生成用（SIL Open Font License 1.1）")
            Text("Anton / Archivo Black / Bebas Neue / Alfa Slab One / Michroma / Monoton / Bangers / Bungee / Rubik Mono One / Wallpoet / Zen Dots / Pirata One / Righteous / DotGothic16 / Kaisei Decol / Zen Maru Gothic / Shippori Mincho B1 / Train One / Zen Tokyo Zoo / M PLUS Rounded 1c / Zen Old Mincho")
                .font(.system(size: 12))
                .foregroundStyle(muted)
                .fixedSize(horizontal: false, vertical: true)
        }
    }

    private var linkSection: some View {
        VStack(alignment: .leading, spacing: 14) {
            sectionTitle("リンク")
            HStack(alignment: .firstTextBaseline, spacing: 24) {
                Text("GitHub")
                    .font(.system(size: 15, weight: .semibold))
                    .foregroundStyle(ink)
                    .frame(width: 190, alignment: .leading)
                if let url = AboutInfo.githubURL {
                    Link(url.absoluteString, destination: url)
                        .font(.system(size: 14))
                } else {
                    // URL が空の場合はリンクにせず、その旨を
                    // 明示する（実在しない URL を見せない）
                    Text(L("公開準備中（仮設定）"))
                        .font(.system(size: 14))
                        .foregroundStyle(muted)
                }
                Spacer(minLength: 0)
            }
        }
    }

    private var noteSection: some View {
        VStack(alignment: .leading, spacing: 14) {
            sectionTitle("クレジット")
            Text(L("FUEKEY169 は個人開発のプロジェクトです。本体は GNU General Public License v3.0（GPL-3.0）で公開されています。FUEKEY169 の名前・ロゴの使用には許可が必要です。"))
                .font(.system(size: 13))
                .foregroundStyle(muted)
                .fixedSize(horizontal: false, vertical: true)
        }
    }
}
