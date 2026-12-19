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
    /// プレイリスト連続再生のキューと現在位置（空 = 単曲
    /// プレイ）。次曲がある間はリザルトを出さずに進み（STAGE
    /// FAILED、すなわち cleared でない場合も同様に次曲へ進む。
    /// 2026-12-19 本人決定）、最後の
    /// 曲の後はリザルト画面を表示する。中断・ロード失敗／
    /// キャンセルでは即破棄し、最後の曲のリザルトから選曲へ
    /// 戻る時点でも破棄する
    @State private var playlistQueue: [SongItem] = []
    @State private var playlistIndex = 0
    /// 次曲プリロードの実行役（直列キュー＋世代管理）
    @StateObject private var preloader = PlaylistPreloader()
    /// ロード開始要求の世代（プリロード完了待ちの間に別の
    /// 決定が来たら、古い要求は開始しない）
    @State private var loadRequestToken = 0
    /// 終了処理済みの playKey（onFinished の二重発火で曲を
    /// 飛ばしたりベストスコアを二重記録したりしないため）
    @State private var handledFinishKey = -1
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
#if DEBUG || FUEKEY169_DEV_HOOKS
        // 開発用: 環境変数 FUEKEY169_START_LIBRARY=1 で選曲画面から
        // 起動する（SSH 経由の表示確認などで使う）。
        // 配布ビルドでは無効で、常にタイトル画面から起動する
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
#else
        _screen = State(initialValue: .title)
#endif
    }

    var body: some View {
        ZStack {
            screenView
        }
        .preferredColorScheme(appearance.darkMode ? .dark : .light)
        .onAppear {
            ZidoeizoLiveSession.benchIfRequested()  // 開発用描画ベンチ（環境変数指定時のみ）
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
                // 連続再生中は、現曲のロード完了（演奏開始直前）
                // の時点で次曲のプリロードを始める。演奏中ずっと
                // 裏で温めるため、次曲ロードは短くなる
                scheduleNextPreload()
            }
            playLoad.onLoadAborted = {
                // 開始保留中のキャンセルで、プリロード完了後に
                // 遅れて開始しないよう要求トークンを無効化する
                loadRequestToken += 1
                // ロード失敗／キャンセルで連続再生は打ち切る
                // （失敗のエラー表示は選曲画面の下部帯が担う。
                // プレイ画面にいた場合は PlayView の onAborted
                // 経由で選曲画面へ戻る）
                clearPlaylistQueue()
            }
#if DEBUG || FUEKEY169_DEV_HOOKS
            // 開発用直接プレイ経路: セッションが無ければ開始する
            if screen == .play, playLoad.session == nil,
               let song = playSong {
                playLoad.begin(song: song, autoplay: playAutoplay,
                               groupID: nil)
            }
#endif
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

    /// 連続再生キューを破棄する（未開始のプリロードも無効化
    /// する。実行中のプリロードはキャッシュが温まるだけ）
    private func clearPlaylistQueue() {
        playlistQueue = []
        playlistIndex = 0
        preloader.invalidate()
        // プリロード完了待ちの開始要求も取り消す（中断後に
        // 遅れてロードが始まり画面へ引き戻されるのを防ぐ）
        loadRequestToken += 1
    }

    /// ロード開始の共通入口。進行中の次曲プリロードがある
    /// 場合はその完了を待ってから開始する（プリロードと
    /// bank_load の QOA キャッシュ書き込み競合を避ける。
    /// プリロードが無ければ同期的に即時開始する）。待ちの間に
    /// 新しい決定が来たら、古い要求は開始しない
    private func beginLoad(song: SongItem, autoplay: Bool,
                           groupID: String?) {
        loadRequestToken += 1
        let token = loadRequestToken
        // プリロード待ちの間もロード中として扱う（Esc が
        // アプリ終了にならず、二重決定も防げる）。プリロードが
        // 無ければ直後の begin がそのまま引き継ぐ
        playLoad.markPending(song: song, groupID: groupID)
        preloader.waitForCompletion {
            guard loadRequestToken == token else { return }
            playLoad.begin(song: song, autoplay: autoplay,
                           groupID: groupID)
        }
    }

    /// 連続再生の次曲プリロードを予約する（次曲が無い・単曲
    /// プレイのときは何もしない）
    private func scheduleNextPreload() {
        let nextIndex = playlistIndex + 1
        guard nextIndex < playlistQueue.count else { return }
        // 同一譜面の連続（[A, A]）はロード直後の再処理になる
        // ためプリロードしない
        guard playlistQueue[nextIndex].id != playSong?.id
        else { return }
        preloader.preload(path: playlistQueue[nextIndex].id)
    }

    /// 曲終了時の処理。プレイリスト連続再生で次曲がある場合は
    /// リザルト画面を出さず、ベストスコア記録（autoplay 時は
    /// しない）と BGM テール停止だけ行って次曲ロードへ進む。
    /// cleared かどうか（STAGE FAILED か）は分岐条件にしない。
    /// 最後の曲で STAGE FAILED の場合は、従来どおりリザルト
    /// 画面（FAILED 表示）を出す。
    /// プレイ画面に留まるため、次曲のロード進捗は
    /// PlayGuideView のロードバーに出る。最後の曲（と単曲
    /// プレイ）は従来どおりリザルト画面へ進み、ベストスコア
    /// 記録は ResultView 側が行う（二重記録を避ける）
    private func handleFinished(_ result: PlayResultData) {
        guard handledFinishKey != playKey else { return }
        handledFinishKey = playKey
        let nextIndex = playlistIndex + 1
        guard nextIndex < playlistQueue.count, let song = playSong
        else {
            lastResult = result
            navigate(.result, .easeOut(duration: 0.4))
            return
        }
        if !result.autoplay {
            CoreScores.record(path: song.id, result: result)
        }
        fuekey169_game_stop_tail()
        playlistIndex = nextIndex
        let next = playlistQueue[nextIndex]
        playSong = next
        playKey += 1
        playLoad.clearSession()
        beginLoad(song: next, autoplay: playAutoplay, groupID: nil)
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
                    // ロード中（開始保留含む）の再決定で playSong
                    // だけ差し替わり、別曲に記録されるのを防ぐ
                    guard !playLoad.isLoading else { return }
                    // 単曲プレイは連続再生キューを持ち越さない
                    clearPlaylistQueue()
                    playSong = song
                    // 選曲画面の AUTOPLAY トグル（config 保存値）に従う
                    playAutoplay = AppSettings.autoplay
                    playKey += 1
                    // 画面遷移はしない: ロードは選曲画面に
                    // 留まったまま進み、完了（onReady）で
                    // プレイ画面へ進む
                    beginLoad(song: song, autoplay: playAutoplay,
                              groupID: groupID)
                },
                onPlayPlaylist: { queue, startIndex in
                    guard !playLoad.isLoading,
                          queue.indices.contains(startIndex) else {
                        return
                    }
                    // 旧キューの未開始プリロードを無効化してから
                    // 差し替える（実行中の分は beginLoad が
                    // 完了を待つ）
                    clearPlaylistQueue()
                    playlistQueue = queue
                    playlistIndex = startIndex
                    playSong = queue[startIndex]
                    playAutoplay = AppSettings.autoplay
                    playKey += 1
                    // 先頭曲のロードは単曲プレイと同じく選曲画面に
                    // 留まったまま進み、完了（onReady）でプレイ
                    // 画面へ進む
                    beginLoad(song: queue[startIndex],
                              autoplay: playAutoplay, groupID: nil)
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
                        handleFinished(result)
                    },
                    onAborted: {
                        // 中断・ロード失敗／キャンセルでは連続
                        // 再生キューを破棄して選曲画面へ戻る
                        // （ロード失敗のエラーは選曲画面の下部帯に
                        // 表示される）
                        clearPlaylistQueue()
                        playLoad.clearSession()
                        libraryRise = 0
                        navigate(.library, .easeInOut(duration: 0.3))
                    },
                    onCancelPending: {
                        // 次曲プリロード待ちのキャンセル。
                        // 保留を取り消して選曲画面へ戻る
                        playLoad.cancel()
                        clearPlaylistQueue()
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
                        // 最後の曲のリザルトから離れる時点で連続
                        // 再生キューを破棄する
                        clearPlaylistQueue()
                        playLoad.clearSession()
                        libraryRise = 12
                        navigate(.library, .easeOut(duration: 0.3))
                    },
                    onRetry: {
                        fuekey169_game_stop_tail()
                        playLoad.clearSession()
                        playKey += 1
                        // リトライも同じロード経路を通す（この
                        // 場合はプレイ画面側で進捗バーを出す）。
                        // 連続再生の最後の曲のリトライでもキューは
                        // 保持され、終了後は再びリザルトへ進む
                        beginLoad(song: song, autoplay: playAutoplay,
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
