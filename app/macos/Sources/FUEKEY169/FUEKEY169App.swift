import CFuekeyCore
import SwiftUI

@main
struct FUEKEY169App: App {
    var body: some Scene {
        WindowGroup {
            RootView()
                .frame(minWidth: 960, minHeight: 540)
        }
        .windowResizability(.contentMinSize)
        .defaultSize(width: 1280, height: 720)
    }
}

/// 画面遷移（タイトル ⇔ 選曲 → プレイ → リザルト）。
/// プレイ画面の実描画は C エンジンが開く SDL ウィンドウ側で行い、
/// SwiftUI 側は PlayView（案内）→ ResultView へつなぐ。
struct RootView: View {
    private enum Screen {
        case title
        case library
        case settings
        case play
        case result
    }

    @State private var screen: Screen
    @State private var playSong: SongItem?
    @State private var playAutoplay = false
    @State private var lastResult: PlayResultData?
    @State private var playKey = 0 // リトライ時に PlayView を作り直すキー
    /// 設定の dark_mode を反映する（AppSettings.setDarkMode が
    /// 保存と同時に流す観測可能な鏡像。トグル変更と同時に
    /// preferredColorScheme が切り替わる）
    @ObservedObject private var appearance = AppearanceState.shared
    /// 表示言語の鏡像（AppSettings.setLanguage が切り替えと同時に
    /// 流す）。購読することで全画面の文言がその場で切り替わる
    @ObservedObject private var languageState = LanguageState.shared
    /// 選曲画面の挿入時のせり上がり量（遷移元で変える:
    /// タイトルからは 32pt、リザルトからは 12pt、中断時は 0）
    @State private var libraryRise: CGFloat = 32
    /// ライブラリのストアは RootView が持ち、タイトル画面での
    /// 先行読み込み結果を選曲画面と共有する
    @StateObject private var libraryStore = LibraryStore()
    /// 曲ロードのコーディネータ（2026-12-09 ロード方式変更）。
    /// 譜面決定後も選曲画面に留まり、ロード完了で初めてプレイ
    /// 画面へ遷移する。進捗は選曲画面の下部バーが表示する
    @StateObject private var playLoad = PlayLoadCoordinator()
    /// タイトル画面の先行読み込み→自動遷移の管理（自動遷移は
    /// 設定 auto_open_library が ON のときだけ、かつ起動後の
    /// 初回だけ。既定は OFF でタイトル画面に留まる。手動で
    /// タイトルへ戻った場合は ON でも行わない）
    @State private var titleLoadStarted = false
    @State private var titleLoadFinished = false
    @State private var didAutoTransition = false

    init() {
        // アイコンフォント（Material Symbols）を最初に登録する
        MSFont.registerIfNeeded()
        // 開発用: 環境変数 FUEKEY169_START_LIBRARY=1 で選曲画面から
        // 起動する（SSH 経由の表示確認などで使う）
        let env = ProcessInfo.processInfo.environment
        if let chart = env["FUEKEY169_PLAY_CHART"], !chart.isEmpty {
            // 開発用: 指定譜面を直接プレイする（SSH 経由の通し確認用。
            // 既定はオートプレイ。FUEKEY169_AUTOPLAY=0 で手動）
            _playSong = State(initialValue: SongItem(
                id: chart,
                title: (chart as NSString).lastPathComponent,
                artist: "", genre: "", playlevel: -1, difficulty: 0,
                chartName: "", bpm: 0,
                keyMode: 0, totalNotes: 0, durationMs: 0,
                thumbnailPath: nil, folder: ""))
            _playAutoplay = State(initialValue: env["FUEKEY169_AUTOPLAY"] != "0")
            _screen = State(initialValue: .play)
        } else if env["FUEKEY169_START_LIBRARY"] == "1" {
            _screen = State(initialValue: .library)
        } else if env["FUEKEY169_START_SETTINGS"] == "1" {
            // 開発用: 設定画面から起動する（SSH 経由の確認用）
            _screen = State(initialValue: .settings)
        } else {
            _screen = State(initialValue: .title)
        }
    }

    var body: some View {
        ZStack {
            screenView
        }
        .preferredColorScheme(appearance.darkMode ? .dark : .light)
        .onAppear {
            AppSettings.loadConfig()
            appearance.reload()
            languageState.reload()
            startTitleLoad()
            // ロード完了時の遷移: 選曲画面で待っていた場合は
            // ここでプレイ画面へ進む（リトライ等で既にプレイ
            // 画面にいる場合は PlayView 側が beginPlay する）
            playLoad.onReady = {
                if screen == .library {
                    navigate(.play, .easeInOut(duration: 0.3))
                }
            }
            // 開発用直接プレイ経路: セッションが無ければ開始する
            if screen == .play, playLoad.session == nil,
               let song = playSong {
                playLoad.begin(song: song, autoplay: playAutoplay,
                               groupID: nil)
            }
        }
        .onChange(of: screen) { _ in
            // config の現在値へ寄せ直す（トグル変更は setDarkMode
            // 経由で即時反映済みだが、他の経路の変更にも備える）
            appearance.reload()
            languageState.reload()
        }
        .onChange(of: libraryStore.isLoading) { loading in
            if !loading && titleLoadStarted {
                titleLoadFinished = true
            }
        }
        .onChange(of: titleLoadFinished) { finished in
            // 読み込み完了次第、タイトル画面から選曲画面へ自動遷移
            // する（2026-12-07 本人要望）。初回のみ。設定
            // auto_open_library が OFF（既定）のときは遷移せず
            // タイトル画面に留まる（2026-12-10 本人指示。先行
            // 読み込み自体は止めない）。設定値は完了時点で読む
            // ため、読み込み中に設定画面で ON にした場合も効く
            if finished && screen == .title && !didAutoTransition
                && AppSettings.autoOpenLibrary {
                didAutoTransition = true
                goLibraryFromTitle()
            }
        }
    }

    // MARK: - 画面遷移モーション（2026-12-08 本実装）
    //
    // モックGIF（assets/mock/transitions）の仕様どおり:
    //   タイトル→選曲 350ms ease-out（選曲が 32pt 下からせり上がる）
    //   選曲→プレイ 300ms ease-in-out クロスフェード
    //   プレイ→リザルト 400ms ease-out（リザルトが 40pt せり上がる）
    //   リザルト→選曲 300ms ease-out（選曲が 12pt 下から戻る）
    // それ以外の遷移（タイトル⇔設定、中断→選曲等）は
    // 300ms のクロスフェードに統一する。

    private func navigate(_ to: Screen, _ animation: Animation) {
        withAnimation(animation) { screen = to }
    }

    private func goLibraryFromTitle() {
        libraryRise = 32
        navigate(.library, .easeOut(duration: 0.35))
    }

    /// タイトル画面表示中にライブラリ読み込みを先行開始する。
    /// フォルダ未設定でルートが決まらない場合は、選曲画面側の
    /// 未設定表示に委ねるため、その場で完了扱いにする
    private func startTitleLoad() {
        guard !titleLoadStarted else { return }
        titleLoadStarted = true
        if let root = LibraryStore.resolveRoot() {
            libraryStore.load(root: root)
        } else {
            titleLoadFinished = true
        }
    }

    // 遷移アニメーションのため、各画面は ZStack の子として
    // 条件付きで出し、.transition で挿入/削除の動きを付ける。
    // 挿入側が常に手前に来るよう zIndex を画面ごとに固定する
    @ViewBuilder
    private var screenView: some View {
        if screen == .title {
            ContentView(onOpenLibrary: { goLibraryFromTitle() },
                        onOpenSettings: {
                            navigate(.settings, .easeInOut(duration: 0.3))
                        },
                        isLoading: !titleLoadFinished)
                .transition(.opacity)
                .zIndex(0)
        }
        if screen == .settings {
            SettingsView(onBack: {
                navigate(.title, .easeInOut(duration: 0.3))
            })
            .transition(.opacity)
            .zIndex(1)
        }
        if screen == .library {
            LibraryView(
                onBack: {
                    // ロード中は画面を離れない（進捗バーと
                    // プレビューの居場所を守る）
                    guard !playLoad.isLoading else { return }
                    navigate(.title, .easeInOut(duration: 0.3))
                },
                onSelect: { song, groupID in
                    playSong = song
                    // 選曲画面の AUTOPLAY トグル（config 保存値）に従う
                    playAutoplay = AppSettings.autoplay
                    playKey += 1
                    // 画面遷移はしない: ロードは選曲画面に
                    // 留まったまま進み、完了（onReady）で
                    // プレイ画面へ進む
                    playLoad.begin(song: song, autoplay: playAutoplay,
                                   groupID: groupID)
                },
                onSettingsDismissed: {
                    // 設定シートで切り替えた dark_mode 等を反映する
                    // （dark_mode はトグル変更時に即時反映済み。
                    // これは config の現在値への寄せ直し）
                    appearance.reload()
                },
                store: libraryStore,
                playLoad: playLoad)
                .transition(.asymmetric(
                    insertion: .opacity
                        .combined(with: .offset(y: libraryRise)),
                    removal: .opacity))
                .zIndex(1)
        }
        if screen == .play {
            if let song = playSong {
                PlayView(
                    song: song,
                    session: playLoad.session,
                    onFinished: { result in
                        lastResult = result
                        navigate(.result, .easeOut(duration: 0.4))
                    },
                    onAborted: {
                        playLoad.clearSession()
                        libraryRise = 0
                        navigate(.library, .easeInOut(duration: 0.3))
                    })
                .id(playKey)
                .transition(.opacity)
                .zIndex(2)
            } else {
                ContentView(onOpenLibrary: { goLibraryFromTitle() })
                    .transition(.opacity)
                    .zIndex(2)
            }
        }
        if screen == .result {
            if let song = playSong, let result = lastResult {
                ResultView(
                    song: song,
                    result: result,
                    onBackToLibrary: {
                        // リザルトで鳴り続けている BGM テールを
                        // 離れる時点で止める（持ち越し防止）
                        fuekey169_game_stop_tail()
                        playLoad.clearSession()
                        libraryRise = 12
                        navigate(.library, .easeOut(duration: 0.3))
                    },
                    onRetry: {
                        fuekey169_game_stop_tail()
                        playLoad.clearSession()
                        playKey += 1
                        // リトライも同じロード経路を通す（この
                        // 場合はプレイ画面側で進捗バーを出す）
                        playLoad.begin(song: song,
                                       autoplay: playAutoplay,
                                       groupID: nil)
                        navigate(.play, .easeInOut(duration: 0.3))
                    })
                .transition(.asymmetric(
                    insertion: .opacity.combined(with: .offset(y: 40)),
                    removal: .opacity.combined(with: .offset(y: 12))))
                .zIndex(3)
            } else {
                ContentView(onOpenLibrary: { goLibraryFromTitle() })
                    .transition(.opacity)
                    .zIndex(3)
            }
        }
    }
}
