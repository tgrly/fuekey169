import AppKit
import SwiftUI

/// プレイ画面の SwiftUI 側。実際の演奏描画は C エンジンが開く
/// SDL ウィンドウで行われるため、ここは「演奏中」の案内と状態
/// 遷移の受け口になる。セッションは RootView の
/// PlayLoadCoordinator が所有し、ロード完了（.ready）で
/// beginPlay を呼んで SDL ウィンドウへ引き渡す。
/// 終了したら RootView がリザルト画面へ切り替える。
struct PlayView: View {
    let song: SongItem
    /// コーディネータのセッション（ロード開始直後は nil の
    /// ことがある。その間は読み込み準備中の案内だけ出す）
    var session: PlaySession?
    var onFinished: (PlayResultData) -> Void = { _ in }
    var onAborted: () -> Void = {}
    /// セッション未生成（次曲プリロード完了待ち）の
    /// キャンセル。待ちが長引いても操作不能にならないよう、
    /// 中止ボタンと Esc の両方から呼べるようにする
    var onCancelPending: () -> Void = {}
    @State private var escMonitor: Any?

    var body: some View {
        if let session {
            PlaySessionView(song: song, session: session,
                            onFinished: onFinished,
                            onAborted: onAborted)
        } else {
            PlayGuideView(song: song, autoplay: false,
                          status: .preparing, session: nil,
                          onCancel: onCancelPending)
                .onAppear {
                    escMonitor = NSEvent.addLocalMonitorForEvents(
                        matching: .keyDown) { event in
                        if event.keyCode == 53 { // Escape
                            onCancelPending()
                        }
                        return event
                    }
                }
                .onDisappear {
                    if let escMonitor {
                        NSEvent.removeMonitor(escMonitor)
                    }
                    escMonitor = nil
                }
        }
    }
}

/// セッションを持つプレイ画面本体。
private struct PlaySessionView: View {
    let song: SongItem
    @ObservedObject var session: PlaySession
    var onFinished: (PlayResultData) -> Void = { _ in }
    var onAborted: () -> Void = {}

    /// ロード中の Esc（キャンセル）監視トークン。選曲画面に
    /// いない経路（リトライ等）でもロードをキャンセルできる
    /// ように、ロードの間だけこの画面でも監視する
    @State private var escMonitor: Any?

    private var status: PlayGuideView.Status {
        switch session.phase {
        case .loading: return .loading(session.loadStage)
        case .playing: return .playing
        case .failed(let msg): return .failed(msg)
        default: return .preparing
        }
    }

    var body: some View {
        PlayGuideView(song: song, autoplay: session.autoplay,
                      status: status, session: session)
            .onAppear {
                switch session.phase {
                case .idle:
                    session.startLoading()
                case .ready:
                    session.beginPlay()
                case .finished:
                    if let r = session.result { onFinished(r) }
                case .aborted, .cancelled, .failed:
                    // ロード開始が同期的に失敗した場合（次曲
                    // ロード等）は onChange が発火しないため、
                    // 表示時点で既に終端フェーズならここで
                    // 遷移させる（取り残し防止）
                    onAborted()
                case .loading, .playing:
                    break
                }
                syncEscMonitor()
            }
            .onDisappear { removeEscMonitor() }
            .onChange(of: session.phase) { phase in
                syncEscMonitor()
                switch phase {
                case .ready:
                    session.beginPlay()
                case .finished:
                    if let r = session.result { onFinished(r) }
                case .aborted, .cancelled, .failed:
                    onAborted()
                default:
                    break
                }
            }
    }

    /// ロード中だけ Esc 監視を有効にする（イベントは素通しし、
    /// キャンセルの要求だけ立てる）
    private func syncEscMonitor() {
        if session.phase == .loading {
            guard escMonitor == nil else { return }
            escMonitor = NSEvent.addLocalMonitorForEvents(
                matching: .keyDown) { [weak session] event in
                if event.keyCode == 53 { // Escape
                    session?.cancelLoading()
                }
                return event
            }
        } else {
            removeEscMonitor()
        }
    }

    private func removeEscMonitor() {
        if let escMonitor {
            NSEvent.removeMonitor(escMonitor)
        }
        escMonitor = nil
    }
}

/// プレイ画面の案内レイアウト（曲情報＋状態＋中止ボタン＋
/// ロード中は画面下に進捗バー）。セッションなし（準備中）の
/// 表示にも使うため、状態は値で受け取る。
private struct PlayGuideView: View {
    enum Status {
        case preparing
        case loading(String)
        case playing
        case failed(String)
    }

    let song: SongItem
    let autoplay: Bool
    let status: Status
    var session: PlaySession?
    /// セッションなし（開始保留中）の中止
    var onCancel: (() -> Void)?

    private let ink = Color.juiceInk

    private var isLoading: Bool {
        if case .loading = status { return true }
        return false
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 22) {
            Text("Now Playing.")
                .font(.system(size: 44, weight: .bold))
                .foregroundStyle(ink)

            VStack(alignment: .leading, spacing: 4) {
                Text(song.title)
                    .font(.system(size: 24, weight: .bold))
                    .foregroundStyle(ink)
                Text(song.artist)
                    .font(.system(size: 16))
                    .foregroundStyle(Color.juiceMuted)
                Text(song.keyLabel + (autoplay ? " · AUTOPLAY" : ""))
                    .font(.system(size: 12, weight: .regular, design: .monospaced))
                    .foregroundStyle(Color.juiceFaint)
                    .padding(.top, 4)
            }

            statusText

            Text(L("演奏は別ウィンドウ（FUEKEY169）で進んでいます。\nキー: Z S X D C F G + Shift（スクラッチ）／ P: ポーズ ／ R: リワインド ／ ↑↓: ハイスピード"))
                .font(.system(size: 13))
                .foregroundStyle(Color.juiceMuted)
                .lineSpacing(4)

            if session == nil, let onCancel {
                Button(action: onCancel) {
                    HStack(spacing: 7) {
                        MSIcon(name: "stop", size: 17)
                        Text(L("読み込みをキャンセル"))
                            .font(.system(size: 14, weight: .semibold))
                    }
                    .padding(.horizontal, 18)
                    .padding(.vertical, 9)
                }
                .buttonStyle(.plain)
                .background(Color.juiceSurface)
                .foregroundStyle(ink)
                .clipShape(Capsule())
                .juiceHover(cornerRadius: 999)
            }

            if let session {
                Button(action: {
                    if session.phase == .loading {
                        session.cancelLoading()
                    } else {
                        session.abort()
                    }
                }) {
                    HStack(spacing: 7) {
                        MSIcon(name: "stop", size: 17)
                        Text(session.phase == .loading
                             ? L("読み込みをキャンセル")
                             : L("演奏を中止する"))
                            .font(.system(size: 14, weight: .semibold))
                    }
                    .padding(.horizontal, 18)
                    .padding(.vertical, 9)
                }
                .buttonStyle(.plain)
                .background(Color.juiceSurface)
                .foregroundStyle(ink)
                .clipShape(Capsule())
                .juiceHover(cornerRadius: 999)
            }

            Spacer()
        }
        .padding(.horizontal, 56)
        .padding(.vertical, 40)
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
        .background(Color.juiceBackground)
        .safeAreaInset(edge: .bottom, spacing: 0) {
            // ロード中は選曲画面と同じ下部進捗バーを出す
            if isLoading, let session {
                ChartLoadStatusBar(stage: session.loadStage,
                                   fraction: session.loadFraction,
                                   done: session.loadDone,
                                   total: session.loadTotal)
            }
        }
    }

    @ViewBuilder
    private var statusText: some View {
        switch status {
        case .playing:
            HStack(spacing: 6) {
                MSIcon(name: "play_arrow", size: 18)
                Text(L("演奏中…"))
                    .font(.system(size: 15, weight: .semibold))
            }
            .foregroundStyle(Color.juiceAccentText)
        case .failed(let msg):
            Text(Lf("開始できませんでした: %@", msg))
                .font(.system(size: 15, weight: .semibold))
                .foregroundStyle(.red)
        case .loading(let stage):
            Text(stage.isEmpty ? L("読み込み中…") : L(stage) + "…")
                .font(.system(size: 15))
                .foregroundStyle(Color.juiceMuted)
        case .preparing:
            Text(L("読み込み中…"))
                .font(.system(size: 15))
                .foregroundStyle(Color.juiceMuted)
        }
    }
}
