import CFuekeyCore
import Foundation

/// BGA 無し譜面への生成映像（zidoeizo）のリアルタイム描画。
///
/// 土台 BGA が無い譜面について、プレイ中に専用キューで
/// ZidoeizoLiveSession を回し、譜面位置（fuekey169_game_pos_ms）
/// に合わせたフレームを 30fps で描画して C 側へ push する
/// （fuekey169_game_genbga_push_frame）。事前生成 mp4 と
/// キャッシュは使わない（旧 cache/genbga は設定画面の
/// キャッシュ削除対象として残るだけ）。設定 gen_bga
/// （既定 ON）と土台 BGA の有無の判定、有効化
/// （fuekey169_game_set_genbga_live）は PlaySession 側で行い、
/// ここは start/stop とフレームポンプだけを担う。
///
/// seed はプレイごとにランダム（200000..<300000）で、同じ
/// 譜面でも毎回違う映像になる。セッション生成・描画の失敗
/// （リソース無し等）はログに残して静かに無効化し、プレイ
/// 自体は従来表示で続行する。
final class GenBgaLiveController {
    static let shared = GenBgaLiveController()

    /// 描画サイズ（576x576、1:1）。表示枠914pxへ拡大されるが、
    /// 2色グラフィック主体のため甘さは目立ちにくく、画素数は
    /// 720比64%でフレーム落ちが減る（Miyoo版395pxの知見）
    static let renderSize = 576
    /// フレーム間隔（30fps）
    private static let frameIntervalMs = 1000.0 / 30.0

    /// セッション生成とポンプを回す専用直列キュー。ポンプは
    /// プレイ中このキューを占有し続ける（次の start は旧
    /// ポンプが世代交代に気付いて抜けた後に走る）
    private let queue = DispatchQueue(
        label: "fuekey169.gen-bga-live", qos: .userInitiated)
    /// 世代カウンタのロック（start/stop はメインスレッド等
    /// 任意のスレッド、ポンプは専用キューから来る）
    private let lock = NSLock()
    /// start/stop のたびに進む世代。ポンプは自分の世代が
    /// 現在世代と食い違ったら抜けるため、stop の二重呼び出し
    /// や stop 直後の start でも旧ポンプが残らない
    private var generation = 0

    private init() {}

    /// 描画開始（どのスレッドからでも可、非ブロッキング）。
    /// リクエスト組み立てとセッション生成は専用キュー側で
    /// 行うため、呼び出し側（beginPlay）を塞がない。既に
    /// 描画中なら旧ポンプを世代交代で止めて入れ替える
    @discardableResult
    func start(chartPath: String) -> Int {
        lock.lock()
        generation += 1
        let gen = generation
        lock.unlock()
        queue.async { [weak self] in
            self?.run(chartPath: chartPath, gen: gen)
        }
        return gen
    }

    /// 指定世代が現世代のときだけ停止する（旧セッションの
    /// deinit 等が、既に始まっている次曲の描画を止めない
    /// ため）。停止したら true
    @discardableResult
    func stopIfCurrent(_ gen: Int) -> Bool {
        lock.lock()
        defer { lock.unlock() }
        guard generation == gen else { return false }
        generation += 1
        return true
    }

    /// 描画停止（どのスレッドからでも可、非ブロッキング）。
    /// ポンプは次のループ（描画中なら描画完了後）で世代
    /// 交代に気付いて抜ける。描画済みフレームは push 前に
    /// 世代を確認して捨てるため、停止後に古いフレームを
    /// 送ることはほぼない（push_frame 自体も任意スレッド
    /// 可の契約で、C 側がセッション状態で弾く）
    func stop() {
        lock.lock()
        generation += 1
        lock.unlock()
    }

    /// 生成・描画の失敗時に C 側のライブ注入を解除する
    /// （黒い疑似土台が残り続けないよう、注入イベント自体の
    /// 除去は C 側が次 tick で行う）。世代が進んでいたら
    /// 次曲の有効化を消さないよう何もしない
    private func disableLive(gen: Int) {
        guard isCurrent(gen) else { return }
        let size = Int32(GenBgaLiveController.renderSize)
        fuekey169_game_set_genbga_live(0, size, size)
    }

    private func isCurrent(_ gen: Int) -> Bool {
        lock.lock()
        defer { lock.unlock() }
        return generation == gen
    }

    // MARK: - ポンプ（専用キュー）

    /// セッション生成からポンプ終了まで（ブロッキング。
    /// 専用キューから呼ぶこと）
    private func run(chartPath: String, gen: Int) {
        // 拾った直後に stop／次の start が来ていたら何もしない
        guard isCurrent(gen) else { return }
        let seed = Int.random(in: 200_000..<300_000)
        guard let (request, endSec) = makeRequest(
            chartPath: chartPath, seed: seed) else {
            fuekey169_shell_log(
                "genbga live: disabled (no chart info): \(chartPath)")
            disableLive(gen: gen)
            return
        }
        fuekey169_shell_log(
            "genbga live: start seed=\(seed) chart=\(chartPath)")
        let session: ZidoeizoLiveSession
        do {
            session = try ZidoeizoLiveSession(
                request: request,
                size: GenBgaLiveController.renderSize)
        } catch {
            fuekey169_shell_log(
                "genbga live: disabled (session failed): "
                    + error.localizedDescription)
            disableLive(gen: gen)
            return
        }
        pump(session: session, seed: seed,
             durationSec: endSec,
             bpm: request.bpm, gen: gen)
    }

    /// 先読みフレームポンプ（時刻付きキュー方式）。
    ///
    /// 描画対象時刻は 30fps スロット格子と拍頭（主BPMの
    /// 4分音符格子）の和集合。拍頭フレームを明示的に描く
    /// ことで、切り替えが 30fps 格子の量子化（最大33ms遅れ）
    /// に引きずられず拍頭に合う。譜面位置 + 先読み100ms
    /// までの対象を描いて対象時刻付きで C 側キューへ積み、
    /// 表示側（game_tick）が譜面位置に最も近いフレームを
    /// 選んで反映する。描画時間・push・tick 量子化の遅延は
    /// 先読みぶんに吸収される（2026-12-19 同期遅延対策。
    /// 従来は1スロット先読み＋即時反映で、pos 読み出しの
    /// tick 量子化・眠り・描画・次 tick 待ちが積み上がって
    /// 拍より遅れて見えた）。
    /// 描画が追いつかない場合は過去の対象を捨てて最新へ
    /// 追いつく。位置が巻き戻ったら（リワインド）キューを
    /// 捨ててその位置から描き直す。durationSec はリザルト
    /// 遷移時刻（endMs）で、譜面 duration 以降も outro の
    /// 曲情報表示を描き続ける（従来は duration で止まり、
    /// 最後のノート後に静止して見えた）
    private func pump(session: ZidoeizoLiveSession, seed: Int,
                      durationSec: Double, bpm: Double, gen: Int) {
        let intervalMs = GenBgaLiveController.frameIntervalMs
        let lookaheadMs = 100.0
        // 極端な高BPM（ネタ譜面等）では拍格子がフレーム間隔
        // より細かくなり描画が追いつかないため、拍頭フレーム
        // は通常BPM範囲（拍間隔がフレーム間隔以上）だけに
        // 限定する。Int 変換の溢れもこれで防げる
        let rawBeatMs = bpm > 0 ? 60_000.0 / bpm : 0
        let beatMs = rawBeatMs >= intervalMs ? rawBeatMs : 0
        let durationMs = durationSec * 1000
        var nextSlot = 0          // 次に描くスロット番号
        var nextBeat = 0          // 次に描く拍番号
        var lastPosMs = -Double.infinity
        // 統計（全体と約5秒ごとの窓）
        var totalFrames = 0
        var totalDropped = 0
        var totalRenderMs = 0.0
        var windowFrames = 0
        var windowDropped = 0
        var windowRenderMs = 0.0
        var windowStart = DispatchTime.now()

        // 次の描画対象時刻（スロット格子と拍格子の小さい方。
        // 1ms 以内に重なったら拍頭として1枚にまとめる）
        func nextTarget() -> (ms: Double, isBeat: Bool) {
            let slotMs = Double(nextSlot) * intervalMs
            if beatMs <= 0 { return (slotMs, false) }
            let beatAt = Double(nextBeat) * beatMs
            if beatAt <= slotMs + 1.0 { return (beatAt, true) }
            return (slotMs, false)
        }
        func advance(isBeat: Bool, targetMs: Double) {
            if isBeat {
                nextBeat += 1
                // 拍頭と重なったスロットは描き済み扱い
                while Double(nextSlot) * intervalMs <= targetMs + 1.0 {
                    nextSlot += 1
                }
            } else {
                nextSlot += 1
            }
        }

        while isCurrent(gen) {
            // 約5秒ごとに統計を出す（窓内に描画が無い間は
            // 出さず、窓だけ進める）
            let now = DispatchTime.now()
            if now.uptimeNanoseconds
                - windowStart.uptimeNanoseconds >= 5_000_000_000 {
                if windowFrames > 0 {
                    fuekey169_shell_log(
                        "genbga live: stats seed=\(seed) "
                            + "frames=\(windowFrames)/\(totalFrames) "
                            + "dropped=\(windowDropped)/\(totalDropped) "
                            + "avgMs=" + String(
                                format: "%.2f",
                                windowRenderMs / Double(windowFrames)))
                }
                windowFrames = 0
                windowDropped = 0
                windowRenderMs = 0
                windowStart = now
            }

            let posMs = fuekey169_game_pos_ms()
            guard posMs.isFinite else {
                Thread.sleep(forTimeInterval: 0.004)
                continue
            }
            // リワインド検出: キューを捨て、現在位置以降の
            // 対象から描き直す
            if posMs < lastPosMs - 50 {
                // 世代交代直後の旧ポンプが次曲のキューを
                // 消さないよう、現世代のときだけクリアする
                if isCurrent(gen) {
                    fuekey169_game_genbga_clear_frames()
                }
                let from = max(posMs, 0)
                nextSlot = Int((from / intervalMs).rounded(.up))
                nextBeat = beatMs > 0
                    ? Int((from / beatMs).rounded(.up)) : 0
            }
            lastPosMs = posMs
            let horizonMs = min(max(posMs, 0) + lookaheadMs,
                                durationMs)
            let target = nextTarget()
            if target.ms > horizonMs {
                // 先読み範囲まで描き終えている。位置が進むまで
                // 眠って読み直す（stop への反応も兼ねる）。
                // 全フレーム描画完了後（アウトロ末尾以降）は
                // 長く眠り、無駄なポーリングをしない
                let done = target.ms > durationMs
                Thread.sleep(forTimeInterval: done ? 0.05 : 0.002)
                continue
            }
            // 描画が遅れて対象が既に過去なら、後続も先読み
            // 範囲内にある場合に限り捨てて追いつく
            if target.ms < posMs - 1 {
                // advance 後に次に来る対象時刻（対象が拍頭なら
                // 次の拍は nextBeat+1、スロットは重なり分を
                // 進めた先。対象がスロットなら次の拍は
                // nextBeat のまま）
                var followingSlot = nextSlot + 1
                var followingBeat = nextBeat
                if target.isBeat {
                    followingBeat = nextBeat + 1
                    while Double(followingSlot) * intervalMs
                        <= target.ms + 1.0 {
                        followingSlot += 1
                    }
                }
                let followingSlotMs = Double(followingSlot) * intervalMs
                let followingBeatMs = beatMs > 0
                    ? Double(followingBeat) * beatMs
                    : Double.infinity
                if min(followingSlotMs, followingBeatMs) <= horizonMs {
                    advance(isBeat: target.isBeat,
                            targetMs: target.ms)
                    totalDropped += 1
                    windowDropped += 1
                    continue
                }
            }
            let t0 = DispatchTime.now()
            do {
                try session.renderFrame(tSec: target.ms / 1000)
            } catch {
                fuekey169_shell_log(
                    "genbga live: disabled (render failed): "
                        + error.localizedDescription)
                disableLive(gen: gen)
                return
            }
            advance(isBeat: target.isBeat, targetMs: target.ms)
            // 描画中に stop／入れ替えが来ていたら送らない
            guard isCurrent(gen) else { break }
            session.withPixels { ptr, w, h, pitch in
                fuekey169_game_genbga_push_frame(
                    ptr, Int32(w), Int32(h), Int32(pitch),
                    target.ms)
            }
            let renderMs = Double(
                DispatchTime.now().uptimeNanoseconds
                    - t0.uptimeNanoseconds) / 1_000_000
            totalFrames += 1
            windowFrames += 1
            totalRenderMs += renderMs
            windowRenderMs += renderMs
        }
        if totalFrames > 0 {
            fuekey169_shell_log(
                "genbga live: stop seed=\(seed) "
                    + "frames=\(totalFrames) "
                    + "dropped=\(totalDropped) "
                    + "avgMs=" + String(
                        format: "%.2f",
                        totalRenderMs / Double(totalFrames)))
        }
    }

    /// C 側の genbga_json から描画リクエストを組み立てる。
    /// seed は JSON の値を無視し、プレイごとのランダム値を
    /// 使う。あわせて描画終了時刻 endSec（リザルト遷移時刻
    /// endMs。outro の曲情報表示を最後まで描くため、譜面
    /// duration より先までポンプを回す）を返す。取得・解釈に
    /// 失敗したら nil（呼び出し側で無効化）
    private func makeRequest(chartPath: String,
                             seed: Int)
        -> (request: ZidoeizoRequest, endSec: Double)? {
        guard let cstr = chartPath.withCString({
            fuekey169_chart_genbga_json($0)
        }) else { return nil }
        defer { free(cstr) }
        let json = String(cString: cstr)
        guard let data = json.data(using: .utf8),
              let obj = try? JSONSerialization.jsonObject(with: data),
              let dict = obj as? [String: Any]
        else { return nil }
        let durationMs = (dict["durationMs"] as? NSNumber)?
            .doubleValue ?? 0
        // 異常譜面の巨大 duration で波形バッファ確保が
        // 暴走しないよう上限を設ける（1時間超は無効化）
        guard durationMs > 0, durationMs <= 3_600_000
        else { return nil }
        // ステージファイルは実在する場合だけカバー画像として
        // 渡す。相対パスは譜面フォルダ基準で解決する
        var coverPath: String?
        if let stagefileRaw = dict["stagefile"] as? String,
           !stagefileRaw.isEmpty {
            // BMS のパス区切りは Windows 形式（\）のことが
            // あるため / へ正規化してから解決する
            let stagefile = stagefileRaw
                .replacingOccurrences(of: "\\", with: "/")
            let resolved = (stagefile as NSString).isAbsolutePath
                ? stagefile
                : (chartPath as NSString).deletingLastPathComponent
                    + "/" + stagefile
            if FileManager.default.fileExists(atPath: resolved) {
                coverPath = resolved
            }
        }
        // structure 部分だけを再シリアライズして渡す
        var structureJSON = "{}"
        if let structure = dict["structure"],
           JSONSerialization.isValidJSONObject(structure),
           let sdata = try? JSONSerialization.data(
               withJSONObject: structure),
           let s = String(data: sdata, encoding: .utf8) {
            structureJSON = s
        }
        let onsets = (dict["onsetsMs"] as? [Any] ?? [])
            .compactMap { ($0 as? NSNumber)?.intValue }
        let endMs = (dict["endMs"] as? NSNumber)?.doubleValue
            ?? durationMs
        let request = ZidoeizoRequest(
            title: dict["title"] as? String ?? "",
            artist: dict["artist"] as? String ?? "",
            genre: dict["genre"] as? String ?? "",
            // host.js 側のクランプ（最低1）と拍格子を一致させる
            // （0以下は従来どおり無効化に倒す）
            bpm: {
                let raw = (dict["bpm"] as? NSNumber)?.doubleValue ?? 0
                return raw > 0 ? max(1, raw) : 0
            }(),
            durationSec: durationMs / 1000,
            seed: seed,
            coverPath: coverPath,
            structureJSON: structureJSON,
            onsetsMs: onsets)
        return (request, max(endMs, durationMs) / 1000)
    }
}
