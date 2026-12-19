import CFuekeyCore
import Foundation

/// 選曲画面の1曲分（Cブリッジ FuekeySongInfo の Swift 表現）。
struct SongItem: Identifiable {
    let id: String // 譜面ファイルのフルパス
    let title: String
    let artist: String
    let genre: String
    let playlevel: Int
    /// #DIFFICULTY (1-5)。無ければ 0
    let difficulty: Int
    /// bmson info.chart_name（例 "ANOTHER"）。BMS では ""
    let chartName: String
    let bpm: Double
    let keyMode: Int
    let totalNotes: Int
    let durationMs: Double
    let thumbnailPath: String?
    /// 走査ルートからの相対フォルダパス（'/' 区切り、ルート直下は ""）。
    /// グループ（LibGroup）の rel と同じキーで、階層表示の照合に使う
    let folder: String
    /// 土台 BGA が実在ファイルを参照しているか。false の譜面は
    /// 生成映像（ZIDOEIZO）が発動する（設定 ON 時）。パース
    /// 失敗時は true 扱い（チップを出さない安全側）
    var hasBaseBga: Bool = true

    var durationText: String {
        let sec = Int(durationMs / 1000.0 + 0.5)
        return String(format: "%d:%02d", sec / 60, sec % 60)
    }

    var keyLabel: String {
        keyMode > 0 ? "\(keyMode)KEYS" : "—"
    }

    /// 譜面種別ラベル。bmson は chart_name をそのまま使い、BMS は
    /// #DIFFICULTY (1-5) を BEGINNER/NORMAL/HYPER/ANOTHER/INSANE
    /// へ対応させる。どちらも無ければ ""
    var difficultyLabel: String {
        if !chartName.isEmpty { return chartName.uppercased() }
        switch difficulty {
        case 1: return "BEGINNER"
        case 2: return "NORMAL"
        case 3: return "HYPER"
        case 4: return "ANOTHER"
        case 5: return "INSANE"
        default: return ""
        }
    }
}

/// Cブリッジのライブラリ API ラッパ。
/// load は走査＋enrich で重いので、必ずバックグラウンドから呼ぶこと。
enum CoreLibrary {
    static func load(root: String) -> [SongItem] {
        // 再走査時の全件パースをディスクキャッシュで省略させる
        fuekey169_library_set_cache_dir(AppSettings.cacheDir)
        let n = fuekey169_library_load(root)
        guard n > 0 else { return [] }
        var items: [SongItem] = []
        items.reserveCapacity(Int(n))
        for i in 0..<Int(n) {
            guard let info = fuekey169_library_at(Int32(i)) else { continue }
            let s = info.pointee
            items.append(SongItem(
                id: String(cString: s.path),
                title: String(cString: s.title),
                artist: String(cString: s.artist),
                genre: String(cString: s.genre),
                playlevel: Int(s.playlevel),
                difficulty: Int(s.difficulty),
                chartName: s.chart_name.map { String(cString: $0) } ?? "",
                bpm: s.bpm,
                keyMode: Int(s.key_mode),
                totalNotes: Int(s.total_notes),
                durationMs: s.duration_ms,
                thumbnailPath: s.thumbnail_path.map { String(cString: $0) },
                folder: s.folder.map { String(cString: $0) } ?? "",
                hasBaseBga: s.parsed == 0 || s.has_base_bga != 0
            ))
        }
        // サムネイルはディスクキャッシュ（480x270 PNG）に寄せる。
        // 静止画 BGA から作れる曲はそのキャッシュ、作れない曲
        // （動画 BGA のみ等）はプレビュー GIF の代表フレームから
        // 作られたキャッシュを使う。どちらも無ければ元の BGA
        // 画像パス（静止画がある場合）にフォールバックする
        return items.map { item in
            let cached: String?
            if item.thumbnailPath != nil {
                cached = CoreCollections.cachedThumbnail(chartPath: item.id)
            } else {
                cached = CoreCollections.thumbnailGIFCached(chartPath: item.id)
            }
            // どちらのキャッシュも無く BGA 静止画も無い曲は、曲名
            // ロゴの静止画（生成済みのときだけ）にフォールバック
            // する。生成は生成キューの末尾で行われる
            let resolved = cached
                ?? (item.thumbnailPath == nil
                    ? CoreLogo.thumbnailCached(chartPath: item.id) : nil)
            guard let resolved else { return item }
            return SongItem(
                id: item.id, title: item.title, artist: item.artist,
                genre: item.genre, playlevel: item.playlevel,
                difficulty: item.difficulty, chartName: item.chartName,
                bpm: item.bpm,
                keyMode: item.keyMode, totalNotes: item.totalNotes,
                durationMs: item.durationMs, thumbnailPath: resolved,
                folder: item.folder, hasBaseBga: item.hasBaseBga)
        }
    }

    /// ロード済みライブラリのフォルダグループ一覧（ルート含む）。
    /// load() の直後に呼ぶこと（ブリッジ側の保持が前提）。
    static func groups() -> [GroupItem] {
        let n = fuekey169_library_group_count()
        guard n > 0 else { return [] }
        var items: [GroupItem] = []
        items.reserveCapacity(Int(n))
        for i in 0..<Int(n) {
            guard let info = fuekey169_library_group_at(Int32(i)) else { continue }
            let g = info.pointee
            items.append(GroupItem(
                rel: g.rel.map { String(cString: $0) } ?? "",
                name: g.name.map { String(cString: $0) } ?? "",
                depth: Int(g.depth),
                chartCount: Int(g.chart_count),
                totalCharts: Int(g.total_charts),
                subfolderCount: Int(g.subfolder_count)
            ))
        }
        return items
    }
}

/// フォルダ階層の1ノード（Cブリッジ FuekeyGroupInfo の Swift 表現）。
struct GroupItem: Identifiable {
    let rel: String // ルートからの相対パス（"" はルート自体）
    let name: String // 表示名（末尾要素、UTF-8 変換済み）
    let depth: Int
    let chartCount: Int // 直下の譜面数
    let totalCharts: Int // サブフォルダ以下を含む譜面数
    let subfolderCount: Int

    var id: String { rel }

    /// 親フォルダの rel（ルートの親はルート自身 ""）
    var parentRel: String {
        guard let idx = rel.lastIndex(of: "/") else { return "" }
        return String(rel[..<idx])
    }
}

/// 重い一括処理の後に、解放済みページを OS へ返すための窓口
/// （2026-12-10 最適化）。malloc は解放したページを当面保持する
/// ため、ライブラリ読み込み・プレビュー生成・プレイ終了の直後は
/// footprint が高いまま残る（実測: 起動直後 1.7GB → 時間経過で
/// 約 670MB まで自然減）。malloc_zone_pressure_relief は空き
/// ページの返却だけを行うので、生存中の確保には一切触れない
enum MemoryTrim {
    static func purgeFreePages() {
        _ = malloc_zone_pressure_relief(nil, 0)
    }
}

/// 設定（Cコア config.c）のラッパ。保存先は
/// ~/Library/Application Support/FUEKEY169/fuekey169.cfg。
/// tile_columns / library_path は SDL 側コアと共有する正本の設定ファイル
/// に書く（UserDefaults には持たない）。
enum AppSettings {
    static var configURL: URL {
        FileManager.default
            .urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("FUEKEY169/fuekey169.cfg")
    }

    /// ~/Library/Application Support/FUEKEY169（設定・お気に入り・
    /// プレイリストの置き場所）
    static var supportDir: String {
        configURL.deletingLastPathComponent().path
    }

    /// サムネイル／プレビュー GIF のキャッシュ置き場所
    static var cacheDir: String {
        supportDir + "/cache"
    }

    static func loadConfig() {
        try? FileManager.default.createDirectory(
            at: configURL.deletingLastPathComponent(),
            withIntermediateDirectories: true)
        try? FileManager.default.createDirectory(
            atPath: cacheDir, withIntermediateDirectories: true)
        // アップスケール済みキャッシュの置き場所をゲーム側
        // （movie.c の探索順1位）へブリッジ API で知らせる。
        // プレイ開始経路はすべて loadConfig を通るので、ここで
        // 設定すれば変換済み映像が次のプレイから使われる。
        // ON/OFF 制御（2026-12-08）: 設定が ON のときだけ
        // 置き場所を渡し、OFF では解除して元映像で再生させる
        let upscaleDir = cacheDir + "/upscale"
        try? FileManager.default.createDirectory(
            atPath: upscaleDir, withIntermediateDirectories: true)
        fuekey169_config_load(configURL.path)
        if AppSettings.upscaleMode != 0 {
            fuekey169_set_upscale_cache_dir(upscaleDir)
        } else {
            fuekey169_set_upscale_cache_dir(nil)
        }
    }

    static var tileColumns: Int {
        Int(fuekey169_config_tile_columns())
    }

    static func setTileColumns(_ cols: Int) {
        fuekey169_config_set_tile_columns(Int32(cols))
    }

    static var libraryPath: String {
        guard let c = fuekey169_config_library_path() else { return "" }
        return String(cString: c)
    }

    static func setLibraryPath(_ path: String) {
        fuekey169_config_set_library_path(path)
    }
}
