import SwiftUI

/// マニュアル画面 — Juice B（Editorial）準拠。
/// 選曲画面上部「フォルダを選ぶ」の左隣のアイコン（menu_book）の
/// クリックで、設定画面／About と同じ作法のオーバーレイとして
/// 開く（2026-12-10 本人指示）。
/// 記載する操作は実コードで確認したものだけを載せる
/// （プレイ中: src/platform/game.c、リザルト: ResultView、
/// 選曲: LibraryView、タイトル: ContentView）。
struct ManualView: View {
    var onBack: () -> Void = {}

    private let ink = Color.juiceInk
    private let muted = Color.juiceMuted

    var body: some View {
        VStack(spacing: 0) {
            topBar
            ScrollView {
                VStack(alignment: .leading, spacing: 34) {
                    header
                    playSection
                    resultSection
                    librarySection
                    titleSection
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

            // 左のボタンと幅を釣り合わせ、中央のタイトルを
            // バー全体の中心に置くための見えない複製
            Text(L("ウィンドウを閉じる"))
                .font(.system(size: 13, weight: .semibold))
                .padding(.horizontal, 8)
                .padding(.vertical, 5)
                .opacity(0)
                .accessibilityHidden(true)
        }
        .padding(.horizontal, 56)
        .padding(.vertical, 14)
        .overlay(alignment: .bottom) {
            Rectangle().fill(Color.juiceHairline).frame(height: 1)
        }
    }

    private var header: some View {
        VStack(alignment: .leading, spacing: 8) {
            Text("Manual.")
                .font(.system(size: 52, weight: .bold))
                .foregroundStyle(ink)
            Text(L("操作マニュアルです。プレイ中のショートカットを中心にまとめています。"))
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

    /// キーキャップ1つ（キーコンフィグ節と同じ作法）
    private func keycap(_ name: String) -> some View {
        Text(name)
            .font(.system(size: 13, weight: .bold, design: .monospaced))
            .foregroundStyle(ink)
            .lineLimit(1)
            .padding(.horizontal, 8)
            .padding(.vertical, 5)
            .background(
                RoundedRectangle(cornerRadius: 6)
                    .fill(Color.juiceSurface))
            .overlay(
                RoundedRectangle(cornerRadius: 6)
                    .stroke(Color.juiceHairlineStrong, lineWidth: 1))
    }

    /// キーキャップ列（左・固定幅）と、見出し＋説明（右）の1行。
    /// keys はキャップにそのまま出す表記（翻訳対象外のキー名。
    /// ジェスチャ名だけ呼び出し側で L() を通して渡す）。
    /// 見出しは主文字色・太字、説明は副文字色で、何をする操作かと
    /// 効く条件・注意を文章で書く（2026-12-10 本人指摘で拡充）
    private func shortcutRow(_ keys: [String],
                             _ title: String,
                             _ description: String) -> some View {
        HStack(alignment: .top, spacing: 24) {
            HStack(spacing: 6) {
                ForEach(keys, id: \.self) { keycap($0) }
            }
            .frame(width: 190, alignment: .leading)
            VStack(alignment: .leading, spacing: 3) {
                Text(L(title))
                    .font(.system(size: 15, weight: .semibold))
                    .foregroundStyle(ink)
                    .fixedSize(horizontal: false, vertical: true)
                Text(L(description))
                    .font(.system(size: 13.5))
                    .foregroundStyle(muted)
                    .lineSpacing(3)
                    .fixedSize(horizontal: false, vertical: true)
            }
            Spacer(minLength: 0)
        }
    }

    // MARK: - 節

    private var playSection: some View {
        VStack(alignment: .leading, spacing: 14) {
            sectionTitle("プレイ中")
            shortcutRow(["Esc"], "プレイを中断して選曲画面へ戻る",
                        "演奏をその場で終了し、選曲画面に戻ります。一時停止を経由せず即座に中断し、リザルト画面は表示されません。")
            shortcutRow(["P"], "一時停止／再開",
                        "演奏を一時停止します。もう一度押すと、その位置から再開します。一時停止中も Esc での中断と Tab でのオートプレイ切り替えはできます。")
            shortcutRow(["Q"], "プレイを中断して選曲画面へ戻る",
                        "一時停止中にだけ効きます。演奏を終了して選曲画面に戻ります。")
            shortcutRow(["Tab"], "オートプレイの ON/OFF を切り替える",
                        "譜面を自動で演奏するオートプレイを切り替えます。ON の間は画面右上に AUTOPLAY と表示されます。一度でも使うと、そのプレイはベストスコアの記録対象外になります。")
            shortcutRow(["↑", "↓"], "ハイスピードを変更する",
                        "ノートの落下速度を変更します。↑ で速く、↓ で遅くなり、変更後の値が画面に表示されます。倍率方式は 0.25 刻み、表示時間方式は 10ms 刻みです。一時停止中は変更できません。")
            shortcutRow(["R"], "1小節リワインドする",
                        "現在位置から1小節前へ戻して、そのまま演奏を続けます。手動プレイ時のみ効き、オートプレイ中と一時停止中は効きません。")
        }
    }

    private var resultSection: some View {
        VStack(alignment: .leading, spacing: 14) {
            sectionTitle("リザルト画面")
            shortcutRow(["Enter"], "選曲画面へ戻る",
                        "リザルト画面を閉じて、プレイしていた曲の位置のまま選曲画面に戻ります。")
            shortcutRow(["P"], "同じ譜面をもう一度プレイする",
                        "同じ譜面を最初からもう一度プレイします。")
        }
    }

    private var librarySection: some View {
        VStack(alignment: .leading, spacing: 14) {
            sectionTitle("選曲画面")
            shortcutRow(["⌘", "["], "1つ上の階層へ戻る",
                        "フォルダの中から、1つ上の階層へ戻ります。")
            shortcutRow([L("2本指スワイプ")], "1つ上の階層へ戻る",
                        "トラックパッドで2本指を右方向へスワイプすると、1つ上の階層へ戻ります。")
            shortcutRow(["Esc"], "譜面選択やウィンドウを閉じる",
                        "開いている譜面選択シートやウィンドウ（設定・マニュアル・About）を閉じます。曲のロード中はロードをキャンセルします。どれも開いていないときはアプリを終了します。")
        }
    }

    private var titleSection: some View {
        VStack(alignment: .leading, spacing: 14) {
            sectionTitle("タイトル画面")
            shortcutRow(["Enter"], "スタート",
                        "タイトル画面から選曲画面へ進みます。")
        }
    }

    private var noteSection: some View {
        Text(L("レーンのキー割り当ては、設定画面のキーコンフィグで変更できます。"))
            .font(.system(size: 13))
            .foregroundStyle(muted)
            .fixedSize(horizontal: false, vertical: true)
    }
}
