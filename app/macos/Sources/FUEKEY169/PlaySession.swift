import AppKit
import CFuekeyCore
import Foundation

/// リザルト画面へ渡す結果（Cブリッジ FuekeyPlayResult の Swift 表現）。
struct PlayResultData {
    let score: Int
    let exScore: Int
    let counts: [Int] // PGREAT, GREAT, GOOD, BAD, POOR, EMPTY_POOR
    let maxCombo: Int
    let judged: Int
    let totalNotes: Int
    let gauge: Double
    let cleared: Bool
    let fullCombo: Bool
    let rewindUsed: Bool
    let autoplay: Bool
    let keyMode: Int
    /// ゲージ履歴（250ms間隔サンプリング。pos は譜面位置 ms、
    /// gauge は %。リザルトの推移グラフ用）
    let gaugeHistoryPos: [Double]
    let gaugeHistoryGauge: [Double]
    /// コンボ切れ位置（譜面位置 ms）
    let comboBreaks: [Double]

    init(_ r: FuekeyPlayResult) {
        score = Int(r.score)
        exScore = Int(r.ex_score)
        counts = [Int(r.count.0), Int(r.count.1), Int(r.count.2),
                  Int(r.count.3), Int(r.count.4), Int(r.count.5)]
        maxCombo = Int(r.max_combo)
        judged = Int(r.judged)
        totalNotes = Int(r.total_notes)
        gauge = r.gauge
        cleared = r.cleared != 0
        fullCombo = r.full_combo != 0
        rewindUsed = r.rewind_used != 0
        autoplay = r.autoplay != 0
        keyMode = Int(r.key_mode)
        // C 側のバッファはセッション所有で次のプレイで上書き
        // されるため、ここで値コピーする
        let histCount = Int(r.gauge_hist_count)
        if histCount > 0, let p = r.gauge_hist_pos,
           let g = r.gauge_hist_gauge {
            gaugeHistoryPos = Array(
                UnsafeBufferPointer(start: p, count: histCount))
            gaugeHistoryGauge = Array(
                UnsafeBufferPointer(start: g, count: histCount))
        } else {
            gaugeHistoryPos = []
            gaugeHistoryGauge = []
        }
        let breakCount = Int(r.combo_break_count)
        if breakCount > 0, let b = r.combo_break_pos {
            comboBreaks = Array(
                UnsafeBufferPointer(start: b, count: breakCount))
        } else {
            comboBreaks = []
        }
    }
}

/// プレイセッションの駆動役。C エンジン（game.c）は SDL ウィンドウを
/// 別に開く方式で、SDL の制約（macOS ではメインスレッド必須）に
/// 合わせて、開始も tick もメインスレッドのタイマから呼ぶ。
/// 描画そのものは SDL ウィンドウ側で行い、SwiftUI 側は状態遷移と
/// リザルト表示を担う。
final class PlaySession: ObservableObject {
    enum Phase: Equatable {
        case idle
        /// ロード中（begin 済み・finish をバックグラウンドで実行中。
        /// 選曲画面に留まったまま進捗バーで示す。2026-12-09 方式変更）
        case loading
        /// ロード完了・演奏開始待ち（beginPlay で画面に出る）
        case ready
        case playing
        case finished
        case aborted
        /// ロードが Esc でキャンセルされた（結果は無効）
        case cancelled
        case failed(String)
    }

    @Published var phase: Phase = .idle
    @Published var result: PlayResultData?
    /// ロード進捗（C 側の記録をポーリングして反映する）
    @Published var loadStage: String = ""
    @Published var loadFraction: Double = 0
    @Published var loadDone: Int = 0
    @Published var loadTotal: Int = 0

    /// フェーズ遷移の通知（RootView / PlayLoadCoordinator が購読する）
    var onPhaseChange: ((Phase) -> Void)?
    /// 進捗ポーリングの通知（stage, fraction, done, total）
    var progressSink: ((String, Double, Int, Int) -> Void)?

    let song: SongItem
    let autoplay: Bool

    private var handle: UnsafeMutableRawPointer?
    private var timer: Timer?
    /// ロード進捗のポーリングタイマ（メインスレッド）
    private var loadTimer: Timer?
    /// finish をバックグラウンドで実行中か（deinit での破棄防止）
    private var loadInFlight = false
    /// Esc 等でのロードキャンセル要求（ロード自体は割り込まず、
    /// 完了時点で破棄して .cancelled へ落とす）
    private var loadCancelRequested = false
    private var lastLoggedStage = ""
    /// 生成映像（zidoeizo）のリアルタイム描画をこのセッション
    /// で有効化したか（prepareGenBga で立て、終了・中断・
    /// 破棄・ロード失敗／キャンセルで stop＋解除するための印。
    /// 有効化していないセッションの後始末で他のセッションの
    /// 描画を止めないよう自前で持つ）
    private var genBgaLiveEnabled = false
    /// 開始した生成映像描画の世代（後始末で次曲の描画を
    /// 止めないための照合用。未開始は nil）
    private var genBgaGeneration: Int?
    private var keyMonitors: [Any] = []
    /// 演奏中の AppKit keyWindow 変化の監視（キー配信の切り分け用。
    /// 変化したときだけ play.log へ残す）
    private var keyWatchTimer: Timer?
    private var lastKeyWindowDesc: String?
    /// 演奏中に退場させるシェル側ウィンドウと、前面に出す SDL 側
    /// ウィンドウ（キー配信用の実測判定にも使う）
    private weak var shellWindow: NSWindow?
    private weak var gameWindow: NSWindow?

    init(song: SongItem, autoplay: Bool) {
        self.song = song
        self.autoplay = autoplay
    }

    deinit {
        stopGenBgaLive()
        stopTimer()
        stopKeyWatch()
        stopKeyForwarding()
        loadTimer?.invalidate()
        if loadInFlight {
            // バックグラウンドの finish がハンドルを使っている間は
            // 破棄できない（use-after-free 防止）。到達しない想定の
            // 経路だが、解放せずログに残す
            fuekey169_shell_log(
                "session deinit during load: handle left alive")
        } else {
            restoreShellWindow()
            if let handle { fuekey169_game_destroy(handle) }
        }
    }

    /// フェーズ遷移（@Published の更新と外部通知をまとめる）
    private func updatePhase(_ p: Phase) {
        phase = p
        onPhaseChange?(p)
    }

    /// 互換の入口（= startLoading）
    func start() { startLoading() }

    /// 演奏開始のロード段（2026-12-09 方式変更: 専用ロード画面を
    /// 廃し、選曲画面に留まったまま下部バーで進捗を示す）。
    /// begin（譜面パース＋SDL ウィンドウ生成）はメインスレッドで
    /// 行うが、ウィンドウはシェル進捗モードで隠して生成する。
    /// finish（音源バンク等の重いロード）はバックグラウンドで
    /// 回し、進捗は C 側の記録をポーリングして @Published へ
    /// 反映する。メインスレッドが空くため、選曲画面のホバー
    /// プレビューは流れ続ける。完了したら .ready になり、
    /// beginPlay() で初めて SDL ウィンドウが画面に出る。
    func startLoading() {
        guard handle == nil, phase == .idle else { return }
        AppSettings.loadConfig()
        // SDL ウィンドウ生成前に、本体ウィンドウ（メインの
        // コンテンツウィンドウ）を控える。keyWindow は使わない:
        // 譜面選択シート表示中に開始すると keyWindow はシート
        // （幅560・内容連動の高さ）になり、そのフレームで SDL
        // ウィンドウを作るとプレイ画面がシートの形に潰れる
        // （2026-12-07 実測: 560x775 / 560x214 で生成されていた）
        shellWindow = PlaySession.resolveShellWindow()
        handle = fuekey169_game_create()
        guard let handle else {
            updatePhase(.failed(L("セッションを作成できませんでした")))
            return
        }
        // SDL ウィンドウをシェルと同じフレーム・枠なしで開き、
        // 別ウィンドウが開いたように見せず同じ画面で切り替える
        // （2026-12-07 本人要望）。
        // 座標系の変換が必須: NSWindow.frame は Cocoa 座標
        // （メインディスプレイ左下原点・ポイント）だが、SDL の
        // ウィンドウ座標は左上原点（SDL_cocoawindow の
        // ConvertNSRect が Cocoa rect を上下反転して扱う）。
        // そのまま渡すと上下位置がずれるため、メイン画面の
        // 高さで Y を反転してから渡す
        if let shellWindow {
            let f = shellWindow.frame
            let mainHeight = NSScreen.screens
                .first(where: { $0.frame.origin == .zero })?
                .frame.size.height
                ?? NSScreen.main?.frame.size.height
                ?? f.size.height
            let sdlY = mainHeight - (f.origin.y + f.size.height)
            fuekey169_game_set_window_frame(
                handle, Int32(f.origin.x), Int32(sdlY),
                Int32(f.size.width), Int32(f.size.height))
        }
        // シェル進捗モードを指定してから begin する（ウィンドウは
        // 隠して生成され、ロード画面は描かれない）
        fuekey169_game_set_load_shell_ui(handle, 1)
        prepareGenBga()
        var err = [CChar](repeating: 0, count: 512)
        let ok = song.id.withCString { path in
            fuekey169_game_begin_load(handle, path, autoplay ? 1 : 0,
                                      &err, Int32(err.count))
        }
        guard ok != 0 else {
            stopGenBgaLive()
            destroyGame()   // C ハンドルを残さない
            updatePhase(.failed(String(cString: err)))
            return
        }
        loadStage = "読み込み中"
        loadFraction = 0
        loadDone = 0
        loadTotal = 0
        lastLoggedStage = ""
        loadCancelRequested = false
        updatePhase(.loading)
        startLoadPolling()
        // 重いロードはバックグラウンドで回す。C 側の finish は
        // この間 SDL 描画 API を呼ばない（進捗は記録のみ、BGA は
        // サーフェスまで、音源はデコードのみ）ため、メイン
        // スレッドを塞がず選曲画面とプレビューが生き続ける
        loadInFlight = true
        let h = handle
        DispatchQueue.global(qos: .userInitiated).async {
            var ferr = [CChar](repeating: 0, count: 512)
            let fok = fuekey169_game_finish_load(h, &ferr,
                                                 Int32(ferr.count))
            let msg = String(cString: ferr)
            DispatchQueue.main.async { [weak self] in
                self?.loadCompleted(ok: fok != 0, message: msg)
            }
        }
    }

    /// 生成映像（zidoeizo）のリアルタイム描画の準備。
    /// begin_load の直前に呼ぶ。設定 ON かつ土台 BGA が無い
    /// 譜面では C 側のライブ描画受け口を有効化し、実際の
    /// 描画は beginPlay で GenBgaLiveController を開始して
    /// フレームを push する。設定 OFF・土台 BGA 有りの場合も
    /// 必ず解除を渡し、前回プレイの有効化を持ち越さない
    private func prepareGenBga() {
        // 走査時に判定済みの hasBaseBga を使う（メインスレッド
        // での譜面再パースを避け、ZIDOEIZO チップ表示とも
        // 判定を一致させる）
        let noBaseBga = !song.hasBaseBga
        let size = Int32(GenBgaLiveController.renderSize)
        if AppSettings.genBga, noBaseBga {
            fuekey169_game_set_genbga_live(1, size, size)
            genBgaLiveEnabled = true
            fuekey169_shell_log("genbga live: enabled")
        } else {
            fuekey169_game_set_genbga_live(0, size, size)
            genBgaLiveEnabled = false
        }
    }

    /// 生成映像の描画停止＋C 側の解除（有効化した本人だけが
    /// 行う。終了・中断・破棄・ロード失敗／キャンセルの
    /// どこから呼ばれてもよく、複数回呼ばれても安全）
    private func stopGenBgaLive() {
        guard genBgaLiveEnabled else { return }
        genBgaLiveEnabled = false
        // 描画を開始済みなら世代照合付きで止める。既に次曲の
        // 描画が始まっていたら、C 側の解除も含めて触らない
        // （旧セッションの deinit が次曲を止めるのを防ぐ）。
        // 未開始（ロード失敗等）の解除は従来どおり行う
        if let gen = genBgaGeneration {
            genBgaGeneration = nil
            guard GenBgaLiveController.shared.stopIfCurrent(gen)
            else { return }
        }
        let size = Int32(GenBgaLiveController.renderSize)
        fuekey169_game_set_genbga_live(0, size, size)
    }

    /// ロード進捗のポーリング（100ms）。C 側の記録を @Published
    /// へ写し、工程の切り替わりは play.log へ残す（実機での
    /// 「選曲画面に進捗が出た」ことの傍証にする）
    private func startLoadPolling() {
        loadTimer?.invalidate()
        let t = Timer(timeInterval: 0.1, repeats: true) { [weak self] _ in
            self?.pollLoadProgress()
        }
        RunLoop.main.add(t, forMode: .common)
        loadTimer = t
    }

    private func pollLoadProgress() {
        guard let handle, phase == .loading else { return }
        var stageBuf = [CChar](repeating: 0, count: 128)
        var done: Int32 = 0
        var total: Int32 = 0
        var fraction: Double = 0
        fuekey169_game_load_progress(handle, &stageBuf,
                                     Int32(stageBuf.count),
                                     &done, &total, &fraction)
        let stage = String(cString: stageBuf)
        if !stage.isEmpty { loadStage = stage }
        loadFraction = fraction
        loadDone = Int(done)
        loadTotal = Int(total)
        progressSink?(loadStage, loadFraction, loadDone, loadTotal)
        if loadStage != lastLoggedStage {
            lastLoggedStage = loadStage
            fuekey169_shell_log(
                "loadprog: stage='\(loadStage)' frac="
                    + String(format: "%.2f", loadFraction))
        }
    }

    /// バックグラウンド finish の完了処理（メインスレッド）。
    /// キャンセル要求があった場合は結果を破棄して .cancelled へ
    private func loadCompleted(ok: Bool, message: String) {
        loadInFlight = false
        loadTimer?.invalidate()
        loadTimer = nil
        if loadCancelRequested {
            loadCancelRequested = false
            stopGenBgaLive()
            destroyGame()
            fuekey169_shell_log("loadprog: cancelled by user")
            updatePhase(.cancelled)
            return
        }
        guard ok else {
            stopGenBgaLive()
            destroyGame()
            updatePhase(.failed(message.isEmpty
                ? L("読み込みに失敗しました") : message))
            return
        }
        loadFraction = 1
        progressSink?(loadStage, 1, loadDone, loadTotal)
        fuekey169_shell_log("loadprog: done")
        updatePhase(.ready)
    }

    /// ロードのキャンセル要求（Esc）。C 側のロード自体には
    /// 安全に割り込めないため、要求だけ立てて完了時点で破棄する
    func cancelLoading() {
        guard phase == .loading, !loadCancelRequested else { return }
        loadCancelRequested = true
        fuekey169_shell_log("loadprog: cancel requested")
    }

    /// ロード完了後に演奏を開始する: 隠しておいた SDL ウィンドウ
    /// を画面に出し、シェルを退場させ、キー注入と tick を始める。
    /// 引き渡しの作法は従来（ロード画面方式）と同じで、変わるのは
    /// 「ウィンドウを出すタイミングがロード完了後」だけ
    func beginPlay() {
        guard phase == .ready, let handle else { return }
        fuekey169_game_present_window(handle)
        gameWindow = resolveGameWindow()
        if let gameWindow, gameWindow !== shellWindow {
            gameWindow.alphaValue = 1
            gameWindow.makeKeyAndOrderFront(nil)
        } else {
            // ウィンドウ一覧への反映が遅れる場合は次のターンで再試行
            DispatchQueue.main.async { [weak self] in
                guard let self, self.phase == .ready
                        || self.phase == .playing else { return }
                self.gameWindow = self.resolveGameWindow()
                if let gw = self.gameWindow, gw !== self.shellWindow {
                    gw.alphaValue = 1
                    gw.makeKeyAndOrderFront(nil)
                    self.logKeyRoute("play-present-retry")
                }
            }
        }
        NSApp.activate(ignoringOtherApps: true)
        updatePhase(.playing)
        // 生成映像のリアルタイム描画を開始する（有効化済みの
        // 譜面のみ。セッション生成は専用キュー側で行われ、
        // 失敗してもプレイは従来表示で続行する）
        if genBgaLiveEnabled {
            genBgaGeneration = GenBgaLiveController.shared
                .start(chartPath: song.id)
        }
        completeHandover()
        logKeyRoute("play-present")
        startKeyForwarding()
        startKeyWatch()
        let t = Timer(timeInterval: 1.0 / 60.0, repeats: true) { [weak self] _ in
            self?.tick()
        }
        RunLoop.main.add(t, forMode: .common)
        timer = t
    }

    /// 本体ウィンドウ（メインのコンテンツウィンドウ）を解決する。
    /// シートは key window にはなっても main window にはならない
    /// ため、NSApp.mainWindow が第一候補。取れない場合は
    /// keyWindow の親（シートの親ウィンドウ）、それも無ければ
    /// タイトル付きの非パネルウィンドウを探す
    private static func resolveShellWindow() -> NSWindow? {
        if let mw = NSApp.mainWindow { return mw }
        if let parent = NSApp.keyWindow?.sheetParent { return parent }
        return NSApp.windows.first {
            $0.sheetParent == nil && !($0 is NSPanel)
                && $0.styleMask.contains(.titled)
        } ?? NSApp.windows.first {
            $0.sheetParent == nil && !($0 is NSPanel)
        }
    }

    /// 演奏中の画面とキー配信の主導権を SDL ウィンドウへ渡す。
    ///
    /// 前回までの方式（シェルが key のまま NSEvent 監視で注入し、
    /// SDL_GetKeyboardFocus で注入可否を振り分け）は、本人の実プレイ
    /// で「一瞬反応するが受け付けない」状態になった。SDL 内部の
    /// フォーカス自己申告は AppKit の実際の配信先と食い違い得るため、
    /// 構造から直す: 演奏中はシェルウィンドウを退場（orderOut）させ、
    /// SDL ウィンドウを key にする。アプリ内で key になれる
    /// ウィンドウが実質 SDL 側だけになれば、AppKit のキー配信先も
    /// SDL になる。ただしキーイベントの本線は下の NSEvent 注入
    /// 経路（startKeyForwarding、演奏中常時有効）で、SDL 直接
    /// 配信は当たれば届く副経路として併存させる（振り分けは
    /// しない。C 側の押下状態管理が二重配信を無害化する）。
    /// SDL ウィンドウの特定（クラス名 SDLWindow を最優先）。
    /// 「本体でなく可視のウィンドウ」という素性だけの推定では、
    /// 無関係なウィンドウを掴んでそちらを key にしてしまい、
    /// SDL 側へキーが一切届かなくなる事故が起き得る
    /// （2026-12-08 本人指摘: プレイ中に Esc が効かない）
    private func resolveGameWindow() -> NSWindow? {
        NSApp.windows.first {
            $0 !== shellWindow && $0.isVisible
                && String(describing: type(of: $0)).contains("SDL")
        } ?? NSApp.windows.first {
            $0 !== shellWindow && $0.isVisible
                && $0.sheetParent == nil && !($0 is NSPanel)
        } ?? NSApp.windows.first {
            $0 !== shellWindow && $0.isVisible
        } ?? NSApp.windows.first { $0 !== shellWindow }
    }

    /// beginPlay 後の引き渡し仕上げ: SDL ウィンドウは出した
    /// 直後なので、シェルを退場させるだけ。
    private func completeHandover() {
        if let shellWindow, shellWindow !== gameWindow {
            shellWindow.orderOut(nil)
        }
        logKeyRoute("handover-done")
    }

    /// キー配信状態の診断ログ（play.log に "[game] shell: ..." と
    /// して残る）。AppKit の keyWindow が SDL ウィンドウと同一か、
    /// SDL のフォーカス自己申告がどうなっているかを、その時点の
    /// スナップショットとして記録する（2026-12-08 のキー無反応
    /// 報告の切り分け用）
    private func logKeyRoute(_ tag: String) {
        let kw = NSApp.keyWindow
        let kwDesc = kw.map { String(describing: type(of: $0)) } ?? "nil"
        let isGame = (kw != nil && kw === gameWindow) ? 1 : 0
        let focus = handle.map {
            fuekey169_game_sdl_has_focus($0)
        } ?? -1
        fuekey169_shell_log(
            "keyroute \(tag): keyWindow=\(kwDesc) isGame=\(isGame) "
                + "sdlFocus=\(focus)")
    }

    /// 演奏中の keyWindow 監視: 引き渡し直後（+0.5s）に SDL
    /// ウィンドウが key でなければ取り直し（遷移アニメーション
    /// 等で key がシェル側へ戻ってしまった場合の復帰）、+2s で
    /// 状態を再記録し、以後は keyWindow の同一性が変化した
    /// ときだけ記録する。監視は演奏中のみ（終了で止める）
    private func startKeyWatch() {
        stopKeyWatch()
        lastKeyWindowDesc = nil
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.5) {
            [weak self] in
            guard let self, self.phase == .playing else { return }
            if let gw = self.gameWindow, NSApp.keyWindow !== gw {
                gw.makeKeyAndOrderFront(nil)
                NSApp.activate(ignoringOtherApps: true)
                self.fuekeyLog("keyroute: re-asserted game window key")
            }
            self.logKeyRoute("t+0.5s")
        }
        DispatchQueue.main.asyncAfter(deadline: .now() + 2.0) {
            [weak self] in
            guard let self, self.phase == .playing else { return }
            self.logKeyRoute("t+2s")
        }
        let t = Timer(timeInterval: 0.25, repeats: true) { [weak self] _ in
            guard let self, self.phase == .playing else { return }
            let kw = NSApp.keyWindow
            let desc = kw.map {
                "\(String(describing: type(of: $0)))#"
                    + "\(ObjectIdentifier($0).hashValue)"
            } ?? "nil"
            if desc != self.lastKeyWindowDesc {
                let first = self.lastKeyWindowDesc == nil
                self.lastKeyWindowDesc = desc
                if !first { self.logKeyRoute("keyWindow-changed") }
            }
        }
        RunLoop.main.add(t, forMode: .common)
        keyWatchTimer = t
    }

    private func stopKeyWatch() {
        keyWatchTimer?.invalidate()
        keyWatchTimer = nil
    }

    private func fuekeyLog(_ msg: String) {
        fuekey169_shell_log(msg)
    }

    /// 演奏終了/中断時にシェルウィンドウを呼び戻す（リザルト表示先）。
    private func restoreShellWindow() {
        guard let shellWindow else { return }
        shellWindow.makeKeyAndOrderFront(nil)
    }

    /// キー入力の注入経路（本線）。演奏中はアプリ全体の NSEvent
    /// をローカル監視し、C エンジンへ直接注入する。監視は
    /// イベントを飲み込まず素通しする。
    ///
    /// 振り分け（どちらか一方の経路だけを使う）はしない
    /// （2026-12-08 最終形）: このアプリは SwiftUI アプリの
    /// 中で SDL を初期化する構成で、NSApplication が SDL の
    /// サブクラスでないため、AppKit が key window へ dispatch
    /// したキーイベントは SDL イベントにならない。SDL の
    /// ポンプがイベントキューから先に奪えた分だけが (sdl) で
    /// 届き、大半はどちらの SDL 経路にも乗らない。実測でも、
    /// キーが正常だったセッションは key_event の大半が
    /// (shell) 注入経由で、注入を keyWindow 同一性で止めた
    /// セッション（本人の 22:5x プレイ）は (shell)=0・(sdl)
    /// 25件・判定13件まで落ちた。したがって注入は演奏中
    /// 常時有効にし、SDL 直接配信と重なって同じキーが二重に
    /// 届いても、C 側の押下状態管理（handle_keycode）が
    /// 重複を捨てるので無害、という C 側の設計どおりにする。
    /// ゲートを復活させてはいけない（過去に keyWindow 判定・
    /// SDL フォーカス自己申告の両方で全塞がりが実機発生した）。
    private func startKeyForwarding() {
        stopKeyForwarding()
        // オートプレイでも注入経路は生かす。レーンキーは C 側が
        // オートプレイ中は受け付けないので、注入しても演奏には
        // 影響せず、Esc / P / ↑↓ / Tab が常時届く
        fuekey169_shell_log("keyfwd: injection ON (always while playing)")
        let forward: (String?, Int) -> Void = { [weak self] name, down in
            guard let self, let handle = self.handle, let name else { return }
            name.withCString {
                fuekey169_game_key_event(handle, $0, Int32(down))
            }
        }
        if let m = NSEvent.addLocalMonitorForEvents(matching: .keyDown,
                                                    handler: { event in
            if !event.isARepeat {
                forward(KeyNaming.sdlName(forKeyDown: event), 1)
            }
            return event
        }) { keyMonitors.append(m) }
        if let m = NSEvent.addLocalMonitorForEvents(matching: .keyUp,
                                                    handler: { event in
            forward(KeyNaming.sdlName(forKeyDown: event), 0)
            return event
        }) { keyMonitors.append(m) }
        if let m = NSEvent.addLocalMonitorForEvents(matching: .flagsChanged,
                                                    handler: { event in
            if let change = KeyNaming.sdlModifierChange(for: event) {
                forward(change.name, change.down ? 1 : 0)
            }
            return event
        }) { keyMonitors.append(m) }
    }

    private func stopKeyForwarding() {
        for m in keyMonitors { NSEvent.removeMonitor(m) }
        keyMonitors.removeAll()
    }

    /// 演奏を中断する（C 側へ要求し、次の tick で aborted になる）
    func abort() {
        if let handle { fuekey169_game_request_abort(handle) }
    }

    /// ゲームハンドルを破棄して SDL ウィンドウを閉じる。
    /// 終了が確定した tick の時点で呼ぶことで、SwiftUI 側の
    /// 画面遷移アニメーション（リザルトのフェードイン等）の
    /// 間も SDL ウィンドウが残り続けるのを防ぐ
    private func destroyGame() {
        if let handle {
            fuekey169_game_destroy(handle)
            self.handle = nil
            // サウンドバンク等の解放で膨らんだ空きページを返す
            // （テール保持中のバンクは生存中なので影響しない）
            MemoryTrim.purgeFreePages()
        }
    }

    private func tick() {
        guard let handle else { return }
        let state = fuekey169_game_tick(handle)
        if state == 1 {
            var r = FuekeyPlayResult()
            fuekey169_game_result(handle, &r)
            result = PlayResultData(r)
            stopGenBgaLive()
            destroyGame()
            restoreShellWindow()
            updatePhase(.finished)
            stopTimer()
            stopKeyWatch()
            stopKeyForwarding()
        } else if state == 2 {
            var r = FuekeyPlayResult()
            fuekey169_game_result(handle, &r)
            result = PlayResultData(r)
            stopGenBgaLive()
            destroyGame()
            restoreShellWindow()
            updatePhase(.aborted)
            stopTimer()
            stopKeyWatch()
            stopKeyForwarding()
        }
    }

    private func stopTimer() {
        timer?.invalidate()
        timer = nil
    }
}

/// 曲ロードの進行を RootView / LibraryView へ中継する係。
/// セッションはここが所有し、進捗と結果（完了／失敗／
/// キャンセル）を @Published へ写す。選曲画面はこの状態を見て
/// 下部バーを出し、ロード中の二重決定を防ぐ（2026-12-09 の
/// ロード方式変更に伴う新設）。
final class PlayLoadCoordinator: ObservableObject {
    @Published private(set) var isLoading = false
    @Published private(set) var stage = ""
    @Published private(set) var fraction = 0.0
    @Published private(set) var done = 0
    @Published private(set) var total = 0
    @Published private(set) var songTitle = ""
    /// ロード対象の曲グループ ID（選曲画面のプレビュー保持用）
    @Published private(set) var loadingGroupID: String?
    /// ロード失敗のメッセージ（選曲画面の下部帯に表示する）
    @Published private(set) var error: String?
    @Published private(set) var session: PlaySession?
    /// プリロード完了待ちで開始保留中か（isLoading は立てて
    /// あるがセッションはまだ無い状態。この間も Esc は
    /// キャンセルとして扱い、アプリ終了にしない）
    private var pendingStart = false

    /// ロード完了（.ready）の通知。RootView が画面遷移に使う
    var onReady: (() -> Void)?
    /// ロード失敗／キャンセルの通知。RootView がプレイリスト
    /// 連続再生キューを破棄するために使う（エラー表示自体は
    /// error 経由で選曲画面の下部帯が担う）
    var onLoadAborted: (() -> Void)?

    /// プリロード完了待ちの開始保留を宣言する。待ちの間も
    /// isLoading を立て、選曲画面の二重決定ガード・プレビュー
    /// 保持・Esc キャンセルが通常ロードと同じく効くようにする
    func markPending(song: SongItem, groupID: String?) {
        guard !isLoading else { return }
        error = nil
        songTitle = song.title
        loadingGroupID = groupID
        stage = "読み込み中"
        fraction = 0
        done = 0
        total = 0
        pendingStart = true
        isLoading = true
    }

    /// ロード開始。進行中のロードがある間は開始しない
    /// （二重決定の防止は LibraryView 側のガードと二重化）。
    /// markPending 済みの保留開始はそのまま引き継ぐ
    func begin(song: SongItem, autoplay: Bool, groupID: String?) {
        guard session?.phase != .loading,
              !isLoading || pendingStart else { return }
        pendingStart = false
        error = nil
        songTitle = song.title
        loadingGroupID = groupID
        stage = "読み込み中"
        fraction = 0
        done = 0
        total = 0
        isLoading = true
        let s = PlaySession(song: song, autoplay: autoplay)
        session = s
        // [weak s] が無いと s -> クロージャ -> s の循環参照で
        // セッションが解放されなくなる
        s.progressSink = { [weak self, weak s] stage, fraction, done, total in
            guard let self, let s, self.session === s else { return }
            self.stage = stage
            self.fraction = fraction
            self.done = done
            self.total = total
        }
        s.onPhaseChange = { [weak self, weak s] phase in
            guard let s else { return }
            self?.handlePhase(phase, of: s)
        }
        s.startLoading()
    }

    private func handlePhase(_ phase: PlaySession.Phase,
                             of s: PlaySession) {
        guard session === s else { return }
        switch phase {
        case .ready:
            isLoading = false
            loadingGroupID = nil
            fraction = 1
            onReady?()
        case .failed(let msg):
            isLoading = false
            loadingGroupID = nil
            error = msg
            session = nil
            onLoadAborted?()
        case .cancelled:
            isLoading = false
            loadingGroupID = nil
            session = nil
            onLoadAborted?()
        default:
            break
        }
    }

    /// ロードのキャンセル（Esc）。開始保留中なら保留自体を
    /// 取り消して onLoadAborted で通知する（RootView 側が
    /// 開始要求トークンを無効化し、プリロード完了後に
    /// 遅れて開始しないようにする）
    func cancel() {
        if pendingStart {
            pendingStart = false
            isLoading = false
            loadingGroupID = nil
            onLoadAborted?()
            return
        }
        session?.cancelLoading()
    }

    /// エラー表示を消す
    func clearError() {
        error = nil
    }

    /// セッションの解放（リザルトから選曲へ戻る等、プレイが
    /// 一区切りした時点で RootView から呼ぶ）
    func clearSession() {
        session = nil
        pendingStart = false
        // ロード中にクリアされても次回開始できるよう状態を戻す
        isLoading = false
        loadingGroupID = nil
    }
}

/// プレイリスト連続再生の次曲プリロード実行役。
/// fuekey169_preload_chart は演奏中にバックグラウンドから呼ぶ
/// 前提で C 側が安全化済みだが、次曲の bank_load と同時に走る
/// と QOA キャッシュ書き込みが競合し得るため、直列キューで
/// 順序を担保し、次曲ロード開始前に完了を待てるようにする
/// （waitForCompletion）。プリロードの完了を待ってから次曲
/// ロードを始める必要は本来なく、間に合わなければ通常ロードに
/// 合流するだけだが、競合回避のため完了待ちを挟む。現曲の
/// 演奏時間ぶん先行するため、通常は待ち時間ゼロになる。
final class PlaylistPreloader: ObservableObject {
    private let queue = DispatchQueue(
        label: "fuekey169.playlist-preload", qos: .utility)
    private let lock = NSLock()
    /// キュー破棄のたびに進む世代。未開始のプリロードは世代が
    /// 変わっていたら実行しない（無駄な温めを避ける）
    private var generation = 0
    /// 直近に予約した譜面パス（同じ曲への二重実行防止）
    private var scheduledPath: String?
    /// 予約済みで未完了のプリロード数（wait の要否判定用）
    private var pendingCount = 0

    /// 連続再生キューの破棄・差し替え時に呼ぶ。実行中の
    /// プリロード自体は止められない（キャッシュが温まるだけ）
    /// が、未開始分は捨てられ、次回の同じ曲の予約も抑止
    /// されない
    func invalidate() {
        lock.lock()
        generation += 1
        scheduledPath = nil
        lock.unlock()
        // 実行中のプリロードもファイル単位で早期中断させる
        // （別曲ロードが低優先度ジョブの完了を待たないため）
        fuekey169_preload_cancel()
    }

    /// 次曲のプリロードを1回だけ予約する（utility QoS の
    /// 直列バックグラウンドキューで実行）
    func preload(path: String) {
        lock.lock()
        if scheduledPath == path {
            lock.unlock()
            return
        }
        scheduledPath = path
        pendingCount += 1
        let gen = generation
        lock.unlock()
        queue.async { [weak self] in
            guard let self else { return }
            self.lock.lock()
            let current = self.generation == gen
            self.lock.unlock()
            if current {
                let ms = path.withCString {
                    fuekey169_preload_chart($0)
                }
                DispatchQueue.main.async {
                    fuekey169_shell_log(
                        "playlist preload: \(ms)ms \(path)")
                }
            }
            self.lock.lock()
            self.pendingCount -= 1
            self.lock.unlock()
        }
    }

    /// 進行中プリロードの完了後に completion をメインスレッドで
    /// 呼ぶ。プリロードが無ければその場で同期的に呼ぶ（通常の
    /// ロード開始を1ターンも遅らせないため。選曲画面の
    /// プレビュー保持はロード開始の即時性に依存する）
    func waitForCompletion(_ completion: @escaping () -> Void) {
        lock.lock()
        let busy = pendingCount > 0
        lock.unlock()
        guard busy else {
            completion()
            return
        }
        // 直列キューなので、このバリアは予約済みプリロードの
        // 完了後に必ず実行される
        queue.async {
            DispatchQueue.main.async(execute: completion)
        }
    }
}
