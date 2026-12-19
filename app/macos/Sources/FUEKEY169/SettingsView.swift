import AppKit
import SwiftUI

/// 設定画面 — Juice B（Editorial）準拠。
/// 項目はすべて C コア config（fuekey169.cfg）が正本で、
/// 変更はその場で保存され、再起動で復元される。
/// スクロールするのはこの画面の中身だけ（選曲と同じ文脈）。
struct SettingsView: View {
    var onBack: () -> Void = {}
    /// 左上ボタンは戻り先の名前を出さず「ウィンドウを閉じる」で
    /// 統一する（お気に入り／プレイリスト等、開いた場所に
    /// かかわらず同じ表記。2026-12-09 本人指示）

    @State private var didSetup = false
    @State private var language = 2
    @State private var tileColumns = 3
    @State private var autoOpenLibrary = false
    @State private var darkMode = false
    @State private var genBga = true
    @State private var playMovie = true
    @State private var showFastSlow = true
    @State private var marginMode = 4
    @State private var hispeed = 1.0
    @State private var hsMode = 0
    @State private var displayTimeMs = 1905
    @State private var offsetMs = 0
    @State private var judgeYOffset = 0
    @State private var volume = 100
    @State private var upscaleMode = 0
    @State private var libraryPath = ""
    @ObservedObject private var previewGen = PreviewGenStore.shared
    @ObservedObject private var videoConvert = VideoConvertStore.shared

    private let ink = Color.juiceInk
    private let muted = Color.juiceMuted

    private var marginLabels: [String] {
        [L("従来（黒＋引き伸ばし）"), L("オレンジ単色"),
         L("柑橘グラデ"), L("外観に追従（白／黒）"), L("ぼかし拡散")]
    }
    /// 余白モードのミニチュア下のラベルは marginLabels の全文を
    /// 使う（短ラベルは 2026-12-09 の全文表示指示で廃止）

    var body: some View {
        VStack(spacing: 0) {
            topBar
            ScrollView {
                VStack(alignment: .leading, spacing: 34) {
                    header
                    languageSection
                    librarySection
                    previewSection
                    displaySection
                    playSection
                    keyConfigSection
                    upscaleSection
                    cacheSection
                }
                .padding(.horizontal, 56)
                .padding(.vertical, 28)
                .frame(maxWidth: .infinity, alignment: .leading)
            }
        }
        .background(Color.juiceBackground)
        .onAppear(perform: setup)
    }

    // MARK: - 部品

    private var topBar: some View {
        // タイトルは HStack の Spacer 挟みだと左右要素の幅の差で
        // 中心が全体幅の中心からずれるため、選曲画面と同じく
        // ZStack でバー全体幅の中心に独立して置く
        // （2026-12-09 本人承認）。左右の要素は従来どおり
        // HStack 側に置き、位置・機能・表記は変えない。
        ZStack {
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

                Text(L("設定は自動で保存されます"))
                    .font(.system(size: 12))
                    .foregroundStyle(muted)
            }

            Text("FUEKEY169")
                .font(.system(size: 12, weight: .semibold, design: .monospaced))
                .tracking(3)
                .foregroundStyle(Color.juiceAccentText)
        }
        .padding(.horizontal, 56)
        .padding(.vertical, 14)
        .overlay(alignment: .bottom) {
            Rectangle().fill(Color.juiceHairline).frame(height: 1)
        }
    }

    private var header: some View {
        Text("Settings.")
            .font(.system(size: 52, weight: .bold))
            .foregroundStyle(ink)
    }

    private func sectionTitle(_ title: String,
                              glyph: String) -> some View {
        HStack(spacing: 7) {
            MSIcon(name: glyph, size: 16)
            Text(title)
                .font(.system(size: 13, weight: .semibold,
                              design: .monospaced))
                .tracking(3)
        }
        .foregroundStyle(Color.juiceAccentText)
    }

    private func row<Control: View>(
        _ label: String, note: String? = nil,
        @ViewBuilder control: () -> Control
    ) -> some View {
        HStack(alignment: .center, spacing: 24) {
            VStack(alignment: .leading, spacing: 2) {
                Text(label)
                    .font(.system(size: 15, weight: .semibold))
                    .foregroundStyle(ink)
                    .fixedSize(horizontal: false, vertical: true)
                if let note {
                    // 説明文は全文表示が前提（2026-12-09 本人指示）。
                    // HStack 内の Text はレイアウト条件で圧縮され
                    // 末尾が省略され得るため、折り返した全文の
                    // 高さを確保する指定を入れて切り捨てを防ぐ
                    Text(note)
                        .font(.system(size: 12))
                        .foregroundStyle(muted)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
            .frame(width: 260, alignment: .leading)
            control()
            Spacer(minLength: 0)
        }
    }

    // MARK: - セクション

    /// 表示言語（Miyoo版のルールで設定の一番上に置く。並びは
    /// English → 简体中文 → 日本語 → 한국어、表示名は各言語自身の
    /// 表記。切り替えはその場で全画面へ反映される）
    private var languageSection: some View {
        VStack(alignment: .leading, spacing: 16) {
            sectionTitle("LANGUAGE", glyph: "language")
            row(L("表示言語"), note: L("表示言語を切り替える")) {
                Picker("", selection: $language) {
                    ForEach(0..<4, id: \.self) { lang in
                        Text(languageName(lang)).tag(lang)
                    }
                }
                .pickerStyle(.segmented)
                .frame(width: 460)
                .onChange(of: language) { AppSettings.setLanguage($0) }
            }
        }
    }

    private var librarySection: some View {
        VStack(alignment: .leading, spacing: 16) {
            sectionTitle("LIBRARY", glyph: "folder")
            row(L("曲フォルダ"), note: L("選曲画面が走査するフォルダ")) {
                HStack(spacing: 14) {
                    Text(libraryPath.isEmpty ? L("（未設定）") : libraryPath)
                        .font(.system(size: 13, design: .monospaced))
                        .foregroundStyle(muted)
                        // パスも省略せず全文表示する
                        // （2026-12-09 本人指示。中間省略の
                        // lineLimit／truncationMode は撤廃し、
                        // 収まらない場合は折り返す）
                        .fixedSize(horizontal: false, vertical: true)
                        .frame(maxWidth: 380, alignment: .leading)
                    Button(action: chooseFolder) {
                        HStack(spacing: 6) {
                            MSIcon(name: "folder_open", size: 17)
                            Text(L("フォルダを選ぶ"))
                                .font(.system(size: 14, weight: .semibold))
                        }
                        .padding(.horizontal, 8)
                        .padding(.vertical, 5)
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .foregroundStyle(Color.juiceAccentText)
                    .juiceHover(cornerRadius: 999)
                }
            }
            row(L("タイル列数"), note: L("選曲画面のサムネイル列数")) {
                // 列数は縦線の本数で図形化する（選曲画面の列数
                // セグメントと同じ意匠。本人の指定例）
                HStack(spacing: 0) {
                    ForEach([3, 4], id: \.self) { n in
                        Button(action: { tileColumns = n }) {
                            ColumnFigure(count: n)
                                .padding(.horizontal, 14)
                                .padding(.vertical, 7)
                                .background(tileColumns == n
                                            ? ink : Color.clear)
                                .foregroundStyle(tileColumns == n
                                                  ? Color.juiceOnInk
                                                  : ink)
                                .clipShape(Capsule())
                                // ColumnFigure は Shape なので、既定の
                                // 当たり判定はバーの塗り部分だけになる
                                // （選曲画面の列数セグメントと同じ潜在
                                // 不具合、2026-12-09）。カプセル全体を
                                // 当たり判定にする
                                .contentShape(Capsule())
                        }
                        .buttonStyle(.plain)
                        .juiceHover(cornerRadius: 999)
                    }
                }
                .padding(3)
                .background(Color.juiceSurface)
                .clipShape(Capsule())
                .onChange(of: tileColumns) { AppSettings.setTileColumns($0) }
            }
            row(L("ロード完了で選曲画面へ"),
                note: L("ONで、タイトル画面での読み込みが終わり次第、自動で選曲画面へ進みます。OFFではタイトル画面に留まり、Start（Enter）で進みます")) {
                HStack(spacing: 10) {
                    MSIcon(name: "arrow_forward", size: 18)
                        .foregroundStyle(muted)
                    Toggle("", isOn: $autoOpenLibrary)
                        .toggleStyle(.switch)
                        // ON の色はダークモード等と同じくアクセント
                        .tint(Color.juiceAccent)
                        .labelsHidden()
                        .onChange(of: autoOpenLibrary) {
                            AppSettings.setAutoOpenLibrary($0)
                        }
                }
            }
        }
    }

    /// ホバープレビュー（GIF＋音声）の一括生成と状態表示。
    /// 選曲画面表示時にも未生成分は自動生成される。ここは明示的に
    /// 全曲分を先に作っておきたいときの入口
    private var previewSection: some View {
        VStack(alignment: .leading, spacing: 16) {
            sectionTitle("PREVIEW", glyph: "visibility")
            row(L("ホバープレビュー"),
                note: L("選曲タイルのホバーで再生する GIF＋音声は同じ区間で同期します。preview が無い曲は要所15秒を自動生成します（キャッシュは曲フォルダ外）")) {
                HStack(spacing: 14) {
                    if previewGen.running {
                        ProgressView()
                            .controlSize(.small)
                        Text(Lf("生成中 %d/%d", Int32(previewGen.done),
                                Int32(previewGen.total)))
                            .font(.system(size: 13, design: .monospaced))
                            .foregroundStyle(muted)
                        Button(action: { previewGen.cancel() }) {
                            HStack(spacing: 5) {
                                MSIcon(name: "cancel", size: 16)
                                Text(L("中止"))
                                    .font(.system(size: 13,
                                                  weight: .semibold))
                            }
                            // 余白も当たり判定も無いと、届く範囲が
                            // アイコンと文字のグリフ枠だけになり小さい
                            // （2026-12-09 本人承認）。一括生成ボタンと
                            // 同じ余白＋contentShape でカプセル全体に広げる
                            .padding(.horizontal, 8)
                            .padding(.vertical, 5)
                            .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        .foregroundStyle(Color.juiceAccentText)
                        .juiceHover(cornerRadius: 999)
                    } else {
                        Button(action: generateAllPreviews) {
                            HStack(spacing: 6) {
                                MSIcon(name: "bolt", size: 17)
                                Text(L("一括生成"))
                                    .font(.system(size: 14,
                                                  weight: .semibold))
                            }
                            .padding(.horizontal, 8)
                            .padding(.vertical, 5)
                            .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        .foregroundStyle(Color.juiceAccentText)
                        .juiceHover(cornerRadius: 999)
                        if !previewGen.lastSummary.isEmpty {
                            Text(previewGen.lastSummary)
                                .font(.system(size: 13))
                                .foregroundStyle(muted)
                        }
                    }
                }
            }
            row(L("動画BGA変換"),
                note: L("WMV など macOS で再生できない動画BGAを mp4 へ自動変換します（変換先は曲フォルダ内の cache）。選曲画面の表示時にも自動で変換されます。変換が終わった曲はプレビュー生成へ連鎖します")) {
                VStack(alignment: .leading, spacing: 8) {
                    if videoConvert.running {
                        ProgressView(
                            value: Double(videoConvert.done),
                            total: Double(max(videoConvert.total, 1)))
                            .frame(width: 260)
                        HStack(spacing: 14) {
                            Text(Lf("変換中 %d/%d", Int32(videoConvert.done),
                                    Int32(videoConvert.total)))
                                .font(.system(size: 13,
                                              design: .monospaced))
                                .foregroundStyle(muted)
                            Button(action: { videoConvert.cancel() }) {
                                HStack(spacing: 5) {
                                    MSIcon(name: "cancel", size: 16)
                                    Text(L("中止"))
                                        .font(.system(size: 13,
                                                      weight: .semibold))
                                }
                                // プレビュー側の中止ボタンと同じ理由・
                                // 同じ寸法（2026-12-09 本人承認）
                                .padding(.horizontal, 8)
                                .padding(.vertical, 5)
                                .contentShape(Rectangle())
                            }
                            .buttonStyle(.plain)
                            .foregroundStyle(Color.juiceAccentText)
                            .juiceHover(cornerRadius: 999)
                        }
                    } else {
                        HStack(spacing: 14) {
                            Button(action: convertAllVideos) {
                                HStack(spacing: 6) {
                                    MSIcon(name: "sync", size: 17)
                                    Text(L("一括変換"))
                                        .font(.system(size: 14,
                                                      weight: .semibold))
                                }
                                .padding(.horizontal, 8)
                                .padding(.vertical, 5)
                                .contentShape(Rectangle())
                            }
                            .buttonStyle(.plain)
                            .foregroundStyle(Color.juiceAccentText)
                            .juiceHover(cornerRadius: 999)
                            if !videoConvert.lastSummary.isEmpty {
                                Text(videoConvert.lastSummary)
                                    .font(.system(size: 13))
                                    .foregroundStyle(muted)
                            }
                        }
                    }
                }
            }
        }
    }

    /// 曲フォルダを走査し直して全曲分の動画BGA変換を回す
    private func convertAllVideos() {
        let root = libraryPath
        guard !root.isEmpty else { return }
        // ライブラリ読み込みと C 側の保持状態を共有するため、
        // LibraryStore と同じ直列キューで走査する
        LibraryStore.coreLibraryLoadQueue.async {
            let items = CoreLibrary.load(root: root)
            DispatchQueue.main.async {
                VideoConvertStore.shared.convertMissing(charts: items)
            }
        }
    }

    /// 曲フォルダを走査し直して全曲分のプレビュー生成を回す
    private func generateAllPreviews() {
        let root = libraryPath
        guard !root.isEmpty else { return }
        // ライブラリ読み込みと C 側の保持状態を共有するため、
        // LibraryStore と同じ直列キューで走査する
        LibraryStore.coreLibraryLoadQueue.async {
            let items = CoreLibrary.load(root: root)
            DispatchQueue.main.async {
                PreviewGenStore.shared.generateMissing(charts: items)
            }
        }
    }

    private var displaySection: some View {
        VStack(alignment: .leading, spacing: 16) {
            sectionTitle("DISPLAY", glyph: "contrast")
            row(L("BGA余白モード"), note: L("アスペクト維持時の余白の見せ方")) {
                // 案2（2026-12-09 採用）: 名前ではなく、余白の
                // 付き方そのものを描いたミニチュアで選ばせる
                HStack(alignment: .top, spacing: 10) {
                    ForEach(0..<marginLabels.count, id: \.self) { i in
                        Button(action: { marginMode = i }) {
                            VStack(spacing: 5) {
                                MarginModeThumb(mode: i)
                                    .overlay {
                                        RoundedRectangle(cornerRadius: 4)
                                            .strokeBorder(
                                                marginMode == i
                                                    ? Color.juiceAccent
                                                    : Color.clear,
                                                lineWidth: 2)
                                    }
                                // ラベルは短縮形でなく全文
                                // （marginLabels）を表示する
                                // （2026-12-09 本人指示「全て表示」）
                                Text(marginLabels[i])
                                    .font(.system(size: 11,
                                                  weight: .semibold))
                                    .foregroundStyle(
                                        marginMode == i
                                            ? Color.juiceAccentText : muted)
                                    .multilineTextAlignment(.center)
                                    .fixedSize(horizontal: false,
                                               vertical: true)
                                    .frame(width: 112)
                            }
                            .help(marginLabels[i])
                        }
                        .buttonStyle(.plain)
                        .juiceHover(cornerRadius: 6)
                    }
                }
                .onChange(of: marginMode) { AppSettings.setBgaMarginMode($0) }
            }
            row(L("ダークモード"), note: L("UI とプレイ画面の配色")) {
                HStack(spacing: 10) {
                    MSIcon(name: "dark_mode", size: 18)
                        .foregroundStyle(muted)
                    Toggle("", isOn: $darkMode)
                        .toggleStyle(.switch)
                        // ON の色はシステム既定（青）でなくアクセントに
                        // する（2026-12-09 本人指示、AUTOPLAY と同じ扱い）
                        .tint(Color.juiceAccent)
                        .labelsHidden()
                        .onChange(of: darkMode) {
                            AppSettings.setDarkMode($0)
                        }
                }
            }
            row(L("BGAが無い譜面に生成映像を表示"),
                note: L("土台BGAが無い譜面では、曲に合わせた映像をプレイ中にリアルタイムで描画してBGAとして表示します")) {
                HStack(spacing: 10) {
                    MSIcon(name: "auto_awesome", size: 18)
                        .foregroundStyle(muted)
                    Toggle("", isOn: $genBga)
                        .toggleStyle(.switch)
                        // ON の色はダークモード等と同じくアクセント
                        .tint(Color.juiceAccent)
                        .labelsHidden()
                        .onChange(of: genBga) {
                            AppSettings.setGenBga($0)
                        }
                }
            }
            row(L("プレイ動画"),
                note: L("動画BGAを再生します。OFFでは動画部分は黒表示になり、静止画BGAと生成映像は影響しません")) {
                HStack(spacing: 10) {
                    MSIcon(name: "play_arrow", size: 18)
                        .foregroundStyle(muted)
                    Toggle("", isOn: $playMovie)
                        .toggleStyle(.switch)
                        .tint(Color.juiceAccent)
                        .labelsHidden()
                        .onChange(of: playMovie) {
                            AppSettings.setPlayMovie($0)
                        }
                }
            }
        }
    }

    private var playSection: some View {
        VStack(alignment: .leading, spacing: 16) {
            sectionTitle("PLAY", glyph: "sports_esports")
            row(L("HS方式"), note: L("倍率＝基準速度への倍率で指定（旧式）／表示時間＝ノートが見えている時間を ms で直接指定（新基準・beatoraja の緑数字と同じ考え方。BPM によらず表示時間は一定）")) {
                Picker("", selection: $hsMode) {
                    Text(L("倍率（旧式）")).tag(0)
                    Text(L("表示時間（新基準）")).tag(1)
                }
                .pickerStyle(.segmented)
                .frame(width: 300)
                .onChange(of: hsMode) { AppSettings.setHsMode($0) }
            }
            if hsMode == 0 {
                row(L("ハイスピード"), note: Lf("ノートの落下速度の倍率（0.25〜4.0）。表示時間に換算すると約 %d ms", Int32(AppSettings.displayMs(forHispeed: hispeed)))) {
                    HStack(spacing: 14) {
                        MSIcon(name: "speed", size: 18)
                            .foregroundStyle(muted)
                        Slider(value: $hispeed, in: 0.25...4.0, step: 0.25)
                            .frame(width: 240)
                            .onChange(of: hispeed) { AppSettings.setHispeed($0) }
                        Text(String(format: "%.2f", hispeed))
                            .font(.system(size: 14, weight: .bold, design: .monospaced))
                            .foregroundStyle(ink)
                            .frame(width: 52, alignment: .leading)
                    }
                }
            } else {
                row(L("ノーツ表示時間"), note: Lf("ノートが見えている時間（ms）。小さいほど速い。IIDX 緑数字換算 約 %d／倍率換算 約 %@", Int32(displayTimeMs * 3 / 5), String(format: "%.2f", AppSettings.hispeed(forDisplayMs: displayTimeMs)))) {
                    HStack(spacing: 14) {
                        MSIcon(name: "speed", size: 18)
                            .foregroundStyle(muted)
                        Slider(value: displayTimeBinding, in: 250...3000, step: 5)
                            .frame(width: 240)
                            .onChange(of: displayTimeMs) { AppSettings.setDisplayTimeMs($0) }
                        Text("\(displayTimeMs) ms")
                            .font(.system(size: 14, weight: .bold, design: .monospaced))
                            .foregroundStyle(ink)
                            .frame(width: 76, alignment: .leading)
                    }
                }
            }
            row(L("判定オフセット"), note: L("判定タイミングの補正（ms）")) {
                HStack(spacing: 14) {
                    Slider(value: offsetBinding, in: -200...200, step: 5)
                        .frame(width: 240)
                        .onChange(of: offsetMs) { AppSettings.setOffsetMs($0) }
                    Text("\(offsetMs) ms")
                        .font(.system(size: 14, weight: .bold, design: .monospaced))
                        .foregroundStyle(ink)
                        .frame(width: 76, alignment: .leading)
                }
            }
            row(L("判定表示の位置"), note: L("判定ポップアップの縦位置（px、+で下へ）")) {
                HStack(spacing: 14) {
                    // 案6（2026-12-09 採用）: レーン帯の中の
                    // バーの高さそのもので位置を示す
                    JudgePositionFigure(offset: judgeYOffset)
                    Slider(value: judgeYBinding, in: -120...120, step: 5)
                        .frame(width: 240)
                        .onChange(of: judgeYOffset) {
                            AppSettings.setJudgeYOffset($0)
                        }
                    Text("\(judgeYOffset) px")
                        .font(.system(size: 14, weight: .bold, design: .monospaced))
                        .foregroundStyle(ink)
                        .frame(width: 76, alignment: .leading)
                }
            }
            row(L("FAST/SLOW表示"),
                note: L("判定ポップアップの脇に早押し／遅押しを表示します")) {
                HStack(spacing: 10) {
                    MSIcon(name: "bolt", size: 18)
                        .foregroundStyle(muted)
                    Toggle("", isOn: $showFastSlow)
                        .toggleStyle(.switch)
                        .tint(Color.juiceAccent)
                        .labelsHidden()
                        .onChange(of: showFastSlow) {
                            AppSettings.setShowFastSlow($0)
                        }
                }
            }
            row(L("音量"), note: L("マスターボリューム（%）")) {
                HStack(spacing: 14) {
                    // 案3（2026-12-09 採用）: 音量＝棒の高さの
                    // 階段（塗り本数が音量に連動する）
                    VolumeBarsFigure(fraction: Double(volume) / 100)
                    Slider(value: volumeBinding, in: 10...100, step: 5)
                        .frame(width: 240)
                        .onChange(of: volume) { AppSettings.setMasterVolume($0) }
                    Text("\(volume)%")
                        .font(.system(size: 14, weight: .bold, design: .monospaced))
                        .foregroundStyle(ink)
                        .frame(width: 52, alignment: .leading)
                }
            }
        }
    }

    /// キーコンフィグ節（本体は KeyConfigSection.swift）
    private var keyConfigSection: some View {
        KeyConfigSection()
    }

    private var upscaleSection: some View {
        VStack(alignment: .leading, spacing: 16) {
            sectionTitle("AI UPSCALE", glyph: "auto_fix_high")
            row(L("アップスケール"), note: L("低解像度 BGA の事前変換キャッシュ（動画／静止画は自動判定、変換は ×2 固定）")) {
                HStack(spacing: 16) {
                    // 案7（2026-12-09 採用、設定行のみ）:
                    // ドット格子の粗→細で解像度が上がることを示す
                    UpscaleFigure()
                        .foregroundStyle(ink)
                    Picker("", selection: $upscaleMode) {
                        Text("OFF").tag(0)
                        Text("ON").tag(1)
                    }
                    .pickerStyle(.segmented)
                    .frame(width: 220)
                    .onChange(of: upscaleMode) { AppSettings.setUpscaleMode($0) }
                }
            }
        }
    }

    /// キャッシュ節（本体は CacheSection.swift）
    private var cacheSection: some View {
        CacheSection()
    }

    // MARK: - 動作

    private var offsetBinding: Binding<Double> {
        Binding(get: { Double(offsetMs) },
                set: { offsetMs = Int($0.rounded()) })
    }

    private var judgeYBinding: Binding<Double> {
        Binding(get: { Double(judgeYOffset) },
                set: { judgeYOffset = Int($0.rounded()) })
    }

    private var displayTimeBinding: Binding<Double> {
        Binding(get: { Double(displayTimeMs) },
                set: { displayTimeMs = Int($0.rounded()) })
    }

    private var volumeBinding: Binding<Double> {
        Binding(get: { Double(volume) },
                set: { volume = Int($0.rounded()) })
    }

    private func setup() {
        guard !didSetup else { return }
        didSetup = true
        AppSettings.loadConfig()
        language = AppSettings.language
        tileColumns = AppSettings.tileColumns
        autoOpenLibrary = AppSettings.autoOpenLibrary
        darkMode = AppSettings.darkMode
        genBga = AppSettings.genBga
        playMovie = AppSettings.playMovie
        showFastSlow = AppSettings.showFastSlow
        marginMode = AppSettings.bgaMarginMode
        hispeed = AppSettings.hispeed
        hsMode = AppSettings.hsMode
        displayTimeMs = AppSettings.displayTimeMs
        offsetMs = AppSettings.offsetMs
        judgeYOffset = AppSettings.judgeYOffset
        volume = AppSettings.masterVolume
        upscaleMode = AppSettings.upscaleMode
        libraryPath = AppSettings.libraryPath
    }

    private func chooseFolder() {
        let panel = NSOpenPanel()
        panel.canChooseDirectories = true
        panel.canChooseFiles = false
        panel.allowsMultipleSelection = false
        panel.prompt = L("選択")
        if panel.runModal() == .OK, let url = panel.url {
            AppSettings.setLibraryPath(url.path)
            libraryPath = url.path
        }
    }
}

#Preview {
    SettingsView()
        .frame(width: 1280, height: 720)
}
