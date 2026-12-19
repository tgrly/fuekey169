import CFuekeyCore
import Foundation

/// プレイリストの1エントリ（Cブリッジの現在ロード中プレイリストから）。
struct PlaylistEntryItem: Identifiable {
    let index: Int
    let path: String
    let title: String
    let playlevel: Int

    var id: Int { index }
}

/// Cブリッジのお気に入り／プレイリスト／キャッシュ API ラッパ。
/// 永続化（favorites.txt と playlists/ への即保存）は C 側が担保する。
/// 置き場所は設定と同じ ~/Library/Application Support/FUEKEY169。
enum CoreCollections {
    static func initialize() {
        fuekey169_collections_init(AppSettings.supportDir)
    }

    // MARK: お気に入り

    static func favoritePaths() -> [String] {
        let n = fuekey169_fav_count()
        var out: [String] = []
        for i in 0..<n {
            if let p = fuekey169_fav_at(Int32(i)) {
                out.append(String(cString: p))
            }
        }
        return out
    }

    static func isFavorite(_ path: String) -> Bool {
        fuekey169_fav_is(path) != 0
    }

    /// トグル後の状態（登録されたら true）
    @discardableResult
    static func toggleFavorite(_ path: String) -> Bool {
        fuekey169_fav_toggle(path) != 0
    }

    // MARK: プレイリスト

    static func playlistNames() -> [String] {
        fuekey169_playlists_reload()
        let n = fuekey169_playlist_count()
        var out: [String] = []
        for i in 0..<n {
            if let p = fuekey169_playlist_name_at(Int32(i)) {
                out.append(String(cString: p))
            }
        }
        return out
    }

    static func playlistEntries(_ name: String) -> [PlaylistEntryItem] {
        let n = fuekey169_playlist_load(name)
        guard n > 0 else { return [] }
        var out: [PlaylistEntryItem] = []
        for i in 0..<Int(n) {
            guard let p = fuekey169_playlist_entry_path(Int32(i)) else { continue }
            out.append(PlaylistEntryItem(
                index: i,
                path: String(cString: p),
                title: fuekey169_playlist_entry_title(Int32(i))
                    .map { String(cString: $0) } ?? "",
                playlevel: Int(fuekey169_playlist_entry_level(Int32(i)))))
        }
        return out
    }

    static func playlistContains(_ name: String, _ path: String) -> Bool {
        fuekey169_playlist_contains(name, path) != 0
    }

    @discardableResult
    static func addToPlaylist(_ name: String, _ path: String) -> Bool {
        fuekey169_playlist_add(name, path) != 0
    }

    @discardableResult
    static func removeFromPlaylist(_ name: String, index: Int) -> Bool {
        fuekey169_playlist_remove_entry(name, Int32(index)) != 0
    }

    /// 移動後の新しい index（動けなければ元の index、失敗で -1）
    static func moveInPlaylist(_ name: String, index: Int, delta: Int) -> Int {
        Int(fuekey169_playlist_move_entry(name, Int32(index), Int32(delta)))
    }

    /// 自動名で空のプレイリストを作り、その名前を返す
    static func createPlaylist() -> String? {
        var buf = [CChar](repeating: 0, count: 64)
        guard fuekey169_playlist_create(&buf, Int32(buf.count)) != 0 else {
            return nil
        }
        return String(cString: buf)
    }

    @discardableResult
    static func deletePlaylist(_ name: String) -> Bool {
        fuekey169_playlist_delete(name) != 0
    }

    /// プレイリスト名を変更する。重複・不正名（空・パス区切り等）は
    /// C 側が弾いて false を返す
    @discardableResult
    static func renamePlaylist(_ oldName: String,
                               _ newName: String) -> Bool {
        fuekey169_playlist_rename(oldName, newName) != 0
    }

    // MARK: キャッシュ（重いのでバックグラウンドから呼ぶこと）

    static func cachedThumbnail(chartPath: String) -> String? {
        fuekey169_thumbnail_cached(chartPath, AppSettings.cacheDir)
            .map { String(cString: $0) }
    }

    /// プレビュー GIF の代表フレームから作られたサムネイル。
    /// 生成済みの場合だけ返る（生成はしない、存在確認のみ）
    static func thumbnailGIFCached(chartPath: String) -> String? {
        fuekey169_thumbnail_gif_cached(chartPath, AppSettings.cacheDir)
            .map { String(cString: $0) }
    }

    /// ホバー用プレビュー GIF。生成できない曲は nil
    static func previewGIF(chartPath: String) -> String? {
        fuekey169_preview_gif(chartPath, AppSettings.cacheDir)
            .map { String(cString: $0) }
    }

    /// ホバー用プレビュー音声（既存 preview か自動生成キャッシュ）。
    /// GIF と同じ同期ウィンドウで生成される。生成できない曲は nil
    static func previewAudio(chartPath: String) -> String? {
        fuekey169_preview_audio(chartPath, AppSettings.cacheDir)
            .map { String(cString: $0) }
    }

    /// プレビューの同期ウィンドウ情報（開始位置・長さ・由来）
    static func previewInfo(chartPath: String)
        -> (startMs: Double, lenMs: Double, source: Int, corr: Double)?
    {
        var info = FuekeyPreviewInfo()
        guard fuekey169_preview_info(chartPath, AppSettings.cacheDir,
                                     &info) != 0 else { return nil }
        return (info.window_start_ms, info.window_len_ms,
                Int(info.source), info.match_corr)
    }
}

/// プレビュー解決・生成の専用直列キュー。C 側のプレビュー関数は
/// 戻り値バッファやキャッシュファイルを共有するため、アプリ内の
/// 呼び出し（ホバーの解決と一括生成）をすべてここへ直列化し、
/// 同時実行による競合を避ける。
enum PreviewResolveQueue {
    static let shared = DispatchQueue(
        label: "fuekey169.preview-resolve", qos: .utility)
}

/// プレビュー一括生成の進捗ストア（設定画面の状態表示と、
/// 選曲画面の自動生成で共有する）。生成は直列バックグラウンドで
/// 行い、UI は止めない。真実（生成済みかどうか）は C 側の
/// キャッシュファイル側にあるので、ここは進捗表示専用。
final class PreviewGenStore: ObservableObject {
    static let shared = PreviewGenStore()

    @Published var running = false
    @Published var done = 0
    @Published var total = 0
    @Published var lastSummary = ""
    /// いま生成処理中の譜面（選曲タイルの「生成中」アイコン用。
    /// 生成は直列なので通常は最大1件）
    @Published var activeChartIDs: Set<String> = []

    private var generation = 0

    /// 指定した譜面群について、未生成のプレビュー（GIF＋音声の
    /// 同期ウィンドウ）をバックグラウンドで生成する。実行中なら
    /// 何もしない
    func generateMissing(charts: [SongItem]) {
        guard !running, !charts.isEmpty else { return }
        running = true
        done = 0
        total = charts.count
        generation += 1
        let gen = generation
        PreviewResolveQueue.shared.async { [weak self] in
            self?.generateStep(charts: charts, index: 0, made: 0, gen: gen)
        }
    }

    /// 1曲ずつ処理してキューを譲る（ホバーの解決が割り込める
    /// ように。1曲分を1ブロックにしないと、数千曲の生成が
    /// 直列キューを塞いでホバーがいつまでも始まらない）
    private func generateStep(charts: [SongItem], index: Int,
                              made: Int, gen: Int) {
        guard generation == gen else { return }
        if index >= charts.count {
            // 生成ウォーク中のデコード等で膨らんだ空きページを返す
            MemoryTrim.purgeFreePages()
            DispatchQueue.main.async { [weak self] in
                guard let self, self.generation == gen else { return }
                self.running = false
                self.activeChartIDs = []
                self.lastSummary = Lf("プレビュー生成: %d/%d 曲",
                                      Int32(made), Int32(charts.count))
            }
            return
        }
        // 処理中の譜面を選曲タイル側へ知らせる（生成中アイコン用）
        let currentID = charts[index].id
        DispatchQueue.main.async { [weak self] in
            guard let self, self.generation == gen else { return }
            self.activeChartIDs = [currentID]
        }
        var made = made
        // デコードできない動画BGA（WMV等）がある譜面は、自動
        // 変換が終わるまで生成を見送る（変換前に生成を試みると
        // 「素材が読めない」として .nogif が付いてしまうため）。
        // 変換完了後に VideoConvertStore が生成へ連鎖させる
        if VideoConvertStore.shared.deferIfNeeded(chart: charts[index]) {
            DispatchQueue.main.async { [weak self] in
                self?.done += 1
            }
            PreviewResolveQueue.shared.async { [weak self] in
                self?.generateStep(charts: charts, index: index + 1,
                                   made: made, gen: gen)
            }
            return
        }
        // preview_info が成功＝ウィンドウ確定（音声キャッシュ
        // 生成込み）。GIF も同じウィンドウで作る
        var produced = false
        if CoreCollections.previewInfo(chartPath: charts[index].id) != nil {
            produced = CoreCollections.previewGIF(
                chartPath: charts[index].id) != nil
            if produced { made += 1 }
        }
        // BGA プレビューが作れなかった曲の末尾フォールバック:
        // BGA 素材が無い曲は曲名ロゴ（静止画＋ホバー GIF）を
        // 生成する。音声プレビューが無い曲でもロゴは作る
        if !produced, CoreLogo.isLogoTarget(chartPath: charts[index].id),
           CoreLogo.generate(chart: charts[index]) {
            made += 1
        }
        DispatchQueue.main.async { [weak self] in
            self?.done += 1
        }
        PreviewResolveQueue.shared.async { [weak self] in
            self?.generateStep(charts: charts, index: index + 1,
                               made: made, gen: gen)
        }
    }

    func cancel() {
        generation += 1
        running = false
        activeChartIDs = []
    }
}

/// お気に入り／プレイリストの画面側ストア。
/// 操作のたびに C 側から読み直して @Published を更新する
/// （真実は C 側＋ファイル側にある、という第一弾からの流儀）。
final class CollectionsStore: ObservableObject {
    @Published var favorites: Set<String> = []
    @Published var favoriteOrder: [String] = []
    @Published var playlists: [String] = []

    func refresh() {
        let paths = CoreCollections.favoritePaths()
        favoriteOrder = paths
        favorites = Set(paths)
        playlists = CoreCollections.playlistNames()
    }

    func toggleFavorite(_ path: String) {
        CoreCollections.toggleFavorite(path)
        refresh()
    }

    func addToPlaylist(_ name: String, path: String) {
        CoreCollections.addToPlaylist(name, path)
        refresh()
    }

    /// 新規プレイリストを作ってそのまま曲を追加し、名前を返す
    func createPlaylist(with path: String) -> String? {
        guard let name = CoreCollections.createPlaylist() else { return nil }
        CoreCollections.addToPlaylist(name, path)
        refresh()
        return name
    }
}
