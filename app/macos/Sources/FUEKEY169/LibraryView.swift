import AVFoundation
import AppKit
import CFuekeyCore
import SwiftUI

extension Notification.Name {
    /// トラックパッドの2本指スワイプ（戻る）用に LibraryView 内で
    /// やり取りする通知
    static let fuekeySwipeBack = Notification.Name("fuekey169.swipeBack")
    /// 選曲画面での Esc キー（アプリ終了）用に LibraryView 内で
    /// やり取りする通知
    static let fuekeyEscapeKey = Notification.Name("fuekey169.escapeKey")
}

/// 2本指スワイプ（戻る）の判定状態。監視クロージャはビューが
/// 再生成されても生き続けるため、蓄積量は参照型に持たせる
/// （2026-12-10 本人指摘「2本指右スワイプが効かない」の修正。
/// 従来は .swipe イベントだけを見ていたが、標準の2本指スワイプは
/// .swipe では届かず scrollWheel として届く。.swipe が来るのは
/// 「3本指でページ間スワイプ」設定時などに限られる。さらに
/// .swipe の deltaX は右スワイプが -1・左スワイプが +1 で、
/// 従来の判定（deltaX > 0）は左右が逆だった）
final class SwipeBackTracker {
    /// 1ジェスチャ内の水平・垂直スクロール量の蓄積
    private var accumX: CGFloat = 0
    private var accumY: CGFloat = 0
    /// 指が触れている間（phase began〜ended）だけ蓄積する。
    /// 慣性スクロール（momentumPhase）は対象外
    private var tracking = false
    /// 1ジェスチャで1回だけ発火させる
    private var fired = false
    /// .swipe 経路との二重発火・連続発火を防ぐクールダウン
    private var lastFire: Date = .distantPast

    /// 戻るジェスチャとして確定したら true を返す
    func handle(_ event: NSEvent) -> Bool {
        switch event.type {
        case .swipe:
            // 右スワイプ = deltaX -1（Apple の規約）
            guard event.deltaX < 0 else { return false }
            return fire()
        case .scrollWheel:
            // トラックパッド／Magic Mouse の精密デルタのみ対象
            // （通常マウスのホイールには phase が無い）
            guard event.hasPreciseScrollingDeltas else { return false }
            if event.phase.contains(.began) {
                accumX = 0
                accumY = 0
                tracking = true
                fired = false
            } else if event.phase.contains(.changed) {
                guard tracking, !fired else { return false }
                accumX += event.scrollingDeltaX
                accumY += event.scrollingDeltaY
                // 自然なスクロール設定では右スワイプで
                // scrollingDeltaX が正に蓄積する（Safari の
                // ページ戻りと同じ向きの規約）。水平が支配的で
                // 十分な距離を動いたときだけ戻る。縦スクロール
                // 中の横ブレでは発火しない
                if accumX > 60, accumX > abs(accumY) * 2 {
                    fired = true
                    return fire()
                }
            } else if event.phase.contains(.ended)
                        || event.phase.contains(.cancelled) {
                tracking = false
            }
            return false
        default:
            return false
        }
    }

    private func fire() -> Bool {
        let now = Date()
        guard now.timeIntervalSince(lastFire) > 0.6 else { return false }
        lastFire = now
        return true
    }
}

/// ライブラリの読み込み状態を持つストア。
/// 走査＋enrich は C 側で重い処理なのでバックグラウンドで回し、
/// 結果だけメインスレッドで公開する。
final class LibraryStore: ObservableObject {
    @Published var songs: [SongItem] = []
    @Published var groups: [GroupItem] = []
    @Published var isLoading = false
    @Published var rootPath = ""
    /// 選曲画面のナビゲーション状態（2026-12-08 本人依頼:
    /// プレイ画面／リザルトから戻ったとき、直前のフォルダ展開
    /// 位置へ復帰する）。LibraryView は画面遷移で破棄・再生成
    /// されるため @State では失われてしまう。RootView が所有
    /// するこのストアに置くことで、画面をまたいで保持する
    @Published var navStack: [String] = [""]
    @Published var navVirtual: VirtualFolder?
    @Published var navTab = 0
    @Published var navQuery = ""
    @Published var navKeyFilter = 0
    @Published var navForward = true
    /// プレイから戻ったときにスクロールして見せる曲の
    /// グループ ID（演奏した曲のタイル）。復帰時に1回だけ使う
    @Published var returnAnchorID: String?
    /// フォルダ rel → その配下（サブフォルダ含む）にある全曲
    /// グループ。階層の「小規模フォルダのフラット化」判定と表示に
    /// 使う（読み込み時に1回だけ計算し、描画中は引くだけにする）
    @Published var subtreeGroups: [String: [SongGroup]] = [:]
    /// 全曲グループ（makeSongGroups の結果）。階層表示はこの
    /// 正本から引く（フォルダ単位で再グループ化すると、フォルダを
    /// またぐ統合グループが二重に出てしまうため）
    @Published var songGroups: [SongGroup] = []
    /// フォルダ rel → フォルダタイルに使うサムネイルのパス。
    /// 読み込みのたびに、配下で実サムネイルのある曲からランダムに
    /// 1つ選び直す（2026-12-09 本人指示「フォルダのサムネが毎回
    /// ランダムで変わるように」）。読み込み後は固定するので、
    /// 表示セッションの中でタイルが切り替わることはない
    @Published var folderThumbnails: [String: String] = [:]
    /// フォルダ rel → folderThumbnails で選ばれた曲の譜面パス。
    /// ホバープレビュー（GIF）がサムネイルの曲と食い違わないよう、
    /// サムネイルと必ず同じ選出結果から引く（2026-12-09 本人指摘
    /// 「サムネと gif-preview ファイルが一致していない」）
    @Published var folderPreviewCharts: [String: String] = [:]

    /// ライブラリルートの決定（設定値 → 環境変数 → 既定パスの順で、
    /// 実在する最初の候補）。タイトル画面の先行読み込みと
    /// LibraryView の初期化で共有する
    static func resolveRoot() -> String? {
        let env = ProcessInfo.processInfo.environment["FUEKEY169_LIBRARY_PATH"] ?? ""
        let fallback = NSHomeDirectory() + "/fuekey169-build/charts"
        let candidates = [AppSettings.libraryPath, env, fallback]
        return candidates.first(where: {
            !$0.isEmpty && FileManager.default.fileExists(atPath: $0)
        })
    }

    /// 同じルートで読み込み済み（または読み込み中）なら何もしない。
    /// タイトル画面で先行読み込みした結果を LibraryView が
    /// そのまま使うための入口
    func loadIfNeeded(root: String) {
        if isLoading { return }
        if rootPath == root && !songs.isEmpty { return }
        load(root: root)
    }

    func load(root: String) {
        rootPath = root
        isLoading = true
        DispatchQueue.global(qos: .userInitiated).async {
            let items = CoreLibrary.load(root: root)
            let grps = CoreLibrary.groups()
            let allGroups = makeSongGroups(items)
            let subtree = LibraryStore.computeSubtreeGroups(
                songGroups: allGroups, groups: grps)
            let folderPicks = LibraryStore.computeFolderPicks(
                songs: items, groups: grps)
            DispatchQueue.main.async {
                self.songs = items
                self.groups = grps
                self.songGroups = allGroups
                self.subtreeGroups = subtree
                self.folderThumbnails = folderPicks.thumbnails
                self.folderPreviewCharts = folderPicks.charts
                self.isLoading = false
                // 走査・グループ化で膨らんだ空きページを返す
                MemoryTrim.purgeFreePages()
                // ホバープレビュー（GIF＋音声）の自動生成。
                // 未生成の曲だけが対象で、UI は止めない
                PreviewGenStore.shared.generateMissing(charts: items)
            }
        }
    }

    /// 全曲グループをフォルダ祖先ごとに振り分けた辞書を作る。
    /// 統合グループは複数のフォルダに譜面を持つため、所属は
    /// 「譜面のあるフォルダ全て」に振り分ける（各フォルダの
    /// サブツリー表示でそのグループを引けるようにする）
    private static func computeSubtreeGroups(
        songGroups: [SongGroup], groups: [GroupItem]
    ) -> [String: [SongGroup]] {
        var byFolder: [String: [SongGroup]] = [:]
        for g in songGroups {
            for f in g.folders {
                byFolder[f, default: []].append(g)
            }
        }
        var result: [String: [SongGroup]] = [:]
        for grp in groups where !grp.rel.isEmpty {
            var acc: [SongGroup] = []
            let prefix = grp.rel + "/"
            for (folder, gs) in byFolder
            where folder == grp.rel || folder.hasPrefix(prefix) {
                acc += gs
            }
            if !acc.isEmpty { result[grp.rel] = acc }
        }
        return result
    }

    /// フォルダごとの代表サムネイルをランダムに選ぶ。
    /// 候補は配下（サブフォルダ含む）で実サムネイルのある曲
    /// （生成ロゴのサムネイルも読み込み時点で解決済みなので
    /// 含まれる）。候補が無いフォルダは載せない（呼び出し側で
    /// 従来の決め方にフォールバックする）。
    /// サムネイルとホバープレビューが同じ曲を指すよう、選んだ曲の
    /// 譜面パスも対で返す（サムネイル側の選出が正）
    private static func computeFolderPicks(
        songs: [SongItem], groups: [GroupItem]
    ) -> (thumbnails: [String: String], charts: [String: String]) {
        var thumbnails: [String: String] = [:]
        var charts: [String: String] = [:]
        for grp in groups {
            let candidates: [SongItem]
            if grp.rel.isEmpty {
                candidates = songs.filter { $0.thumbnailPath != nil }
            } else {
                let prefix = grp.rel + "/"
                candidates = songs.filter {
                    ($0.folder == grp.rel || $0.folder.hasPrefix(prefix))
                        && $0.thumbnailPath != nil
                }
            }
            if let pick = candidates.randomElement() {
                thumbnails[grp.rel] = pick.thumbnailPath
                charts[grp.rel] = pick.id
            }
        }
        return (thumbnails, charts)
    }
}

/// ルートに置く仮想フォルダ（design.md §10.2 の Special Folder 相当）。
/// 中身はフラットな曲一覧になる。入口はサムネイルタイルではなく、
/// ルート上部のコンパクトなボタン列に置く（2026-12-09 本人指示で
/// サムネイル表示を撤廃）。「最近追加」に該当する曲は、タイル側に
/// 左上バッジで示す（recentGroupIDs 参照）。
enum VirtualFolder: String, CaseIterable, Identifiable {
    case all, favorites, recent
    var id: String { rawValue }
    var title: String {
        switch self {
        case .all: return L("すべての曲")
        case .favorites: return L("お気に入り")
        case .recent: return L("最近追加")
        }
    }
    /// 入口ボタンのアイコン（Material Symbols のグリフ名、単色）
    var symbolName: String {
        switch self {
        case .all: return "library_music"
        case .favorites: return "star"
        case .recent: return "schedule"
        }
    }
}

/// 階層グリッドのセル（実フォルダ／曲グループ）。
enum LibraryGridCell: Identifiable {
    case folder(GroupItem)
    case group(SongGroup)
    /// 小規模フォルダから引き上げて表示する曲（由来フォルダ名を
    /// 併記する）
    case flat(SongGroup)
    var id: String {
        switch self {
        case .folder(let g): return "folder:" + g.rel
        case .group(let g): return "group:" + g.id
        case .flat(let g): return "flat:" + g.id
        }
    }
}

/// 1曲＝1グループ（2026-12-07 本人指示）。同じ曲の複数譜面を
/// 1タイルにまとめ、タップで譜面を選ぶ。
///
/// 同一曲の判定（2026-12-07 本人指示「同じ曲が複数並ぶのを
/// 一つに統合したい」への対応）:
/// - 実タイトル（メタデータ由来のタイトル）を持つ譜面は、
///   タイトル＋アーティストで同一曲とみなし、フォルダをまたいで
///   統合する。同じ曲が複数フォルダに実在するケースと、曲フォルダ
///   内のサブフォルダ（hidden / sabun / NOBGA 等）に譜面が分かれて
///   いるケースがこれで1タイルになる。
/// - タイトルがファイル名フォールバックの譜面（#TITLE の無い
///   BMS 等）は同一性が保証できない（別曲の譜面ファイルが
///   「_another」等の同名になり得る）ため、フォルダ込みキーで
///   従来どおりフォルダごとに分ける。
/// 判定はタイトル＋アーティストの組単位（組内に実タイトルが
/// 1つでもあれば統合側に倒す）。
/// 実ファイルは移動・削除せず、表示上の統合のみ。
struct SongGroup: Identifiable {
    let id: String
    let title: String
    let artist: String
    let charts: [SongItem]
    /// この曲の譜面が存在するフォルダ（重複なし、出現順）
    let folders: [String]
    var representative: SongItem { charts[0] }
    /// 複数フォルダにまたがる統合グループか
    var spansMultipleFolders: Bool { folders.count > 1 }
}

/// 譜面のタイトルがメタデータ由来（実タイトル）か。
/// ファイル名（拡張子なし）と一致するタイトルは、#TITLE の無い
/// BMS 等のフォールバック表示とみなす。
private func hasRealTitle(_ song: SongItem) -> Bool {
    let title = song.title.trimmingCharacters(in: .whitespaces)
        .lowercased()
    if title.isEmpty { return false }
    let stem = URL(fileURLWithPath: song.id)
        .deletingPathExtension().lastPathComponent.lowercased()
    return title != stem
}

/// アーティスト表記の代表キー（統合判定用）: 「Yossshy,
/// obj:uzrpy」のような譜面ごとのクレジット差異を吸収するため、
/// 区切り（, ＆ & 、 / feat）より前＝主アーティスト部分だけを
/// 正規化して使う。
private func artistHead(_ artist: String) -> String {
    var head = artist
    for sep in [",", "＆", "&", "、", "/", " feat"] {
        if let r = head.range(of: sep) {
            head = String(head[..<r.lowerBound])
        }
    }
    return head.trimmingCharacters(in: .whitespaces).lowercased()
}

/// 譜面群を曲グループへまとめる。グループ内の譜面は
/// キーモード→難易度→レベル順に並べる。
///
/// 同一性の判定は2段で行う（いずれもタイトル単位の判定で、
/// 実タイトルを持つ譜面が1つでもあるタイトルだけが対象。
/// フォールバック名だけのタイトルは誤統合を防ぐため従来どおり
/// フォルダ＋タイトル＋アーティストで分ける）:
/// 1. フォルダ内: 同じフォルダ・同じタイトルの譜面は、アーティスト
///    表記が譜面ごとに違っても（obj クレジット等）同じ曲とする。
/// 2. フォルダ間: タイトルが同じで、アーティストの主表記
///    （artistHead）が一致するか、どちらかにアーティスト表記が
///    無いフォルダ内グループ同士を統合する。
func makeSongGroups(_ songs: [SongItem]) -> [SongGroup] {
    /// 統合キー用の英数字抽出
    func alnumOnly(_ str: String) -> String {
        str.unicodeScalars
            .filter { CharacterSet.alphanumerics.contains($0) }
            .map { String($0) }
            .joined()
    }

    /// 末尾トークンが「譜面バリアントの語」かどうか（難易度・
    /// キーモード・版を表す語、数字だけ、数字＋line/key/mix、
    /// 1P-2P 形式、Ver. 形式）
    func isVariantToken(_ token: String) -> Bool {
        if token.isEmpty { return false }
        let words: Set<String> = ["easy", "normal", "hard", "hyper",
                                  "another", "insane", "beginner",
                                  "light", "heavy", "mode", "version"]
        if words.contains(token) { return true }
        if token.allSatisfy({ $0.isNumber }) { return true }
        let digits = token.prefix(while: { $0.isNumber })
        if !digits.isEmpty {
            let rest = token.dropFirst(digits.count)
            if ["line", "lines", "key", "keys", "mix", "remix"]
                .contains(String(rest)) { return true }
            if rest.hasPrefix("p-") {
                let tail = rest.dropFirst(2)
                if tail.hasSuffix("p") {
                    let mid = tail.dropLast()
                    if !mid.isEmpty && mid.allSatisfy({ $0.isNumber }) {
                        return true
                    }
                }
            }
        }
        if token.hasPrefix("ver.") { return true }
        if token.hasPrefix("ver"), token.count > 3,
           token[token.index(token.startIndex, offsetBy: 3)].isNumber {
            return true
        }
        return false
    }

    /// タイトル末尾のバリアント表記を1つ落とす。落とせなければ nil
    func stripVariantOnce(_ str: String) -> String? {
        let t = str.trimmingCharacters(in: .whitespaces)
        guard let last = t.last else { return nil }
        let closers: [Character: Character] = [")": "(", "]": "[",
                                               "】": "【", "〕": "〔"]
        if let opener = closers[last] {
            var depth = 0
            var idx = t.endIndex
            while idx > t.startIndex {
                idx = t.index(before: idx)
                if t[idx] == last { depth += 1 }
                else if t[idx] == opener {
                    depth -= 1
                    if depth == 0 { return String(t[..<idx]) }
                }
            }
            return nil
        }
        if last == "-" {
            let body = t.dropLast()
            if let r = body.lastIndex(of: "-") {
                let seg = body[body.index(after: r)...]
                    .trimmingCharacters(in: .whitespaces)
                if !seg.isEmpty { return String(body[..<r]) }
            }
            return String(body)
        }
        if let r = t.range(of: " + ", options: .backwards) {
            return String(t[..<r.lowerBound])
        }
        // 末尾トークン（区切りは空白か閉じ括弧）
        var delim: String.Index? = nil
        for ch in [" ", ")", "]", "】"] as [Character] {
            if let i = t.lastIndex(of: ch),
               delim == nil || i > delim! {
                delim = i
            }
        }
        guard let d = delim else { return nil }
        let token = String(t[t.index(after: d)...])
            .trimmingCharacters(
                in: CharacterSet(charactersIn: "\"'“”‘’"))
        guard isVariantToken(token) else { return nil }
        return t[d] == " " ? String(t[..<d]) : String(t[...d])
    }

    /// バリアント表記を落とした素のタイトル（統合キー専用）。
    /// 落とし切って空になる落とし方はしない
    func variantBaseTitle(_ folded: String) -> String {
        var s = folded.trimmingCharacters(in: .whitespaces)
        for _ in 0..<8 {
            guard let next = stripVariantOnce(s) else { break }
            let trimmed = next.trimmingCharacters(in: .whitespaces)
            if trimmed.isEmpty { break }
            s = trimmed
        }
        return s
    }

    /// 統合判定用のタイトルキー: 大小・全半角を畳んだうえで、
    /// 記号と空白を除いた英数字だけにする（2026-12-08 本人
    /// 指摘: BOF22 の E.O.E. が「E.O.E. …」と「EOE …」の
    /// ピリオド有無だけで別タイルになっていた）。同一曲の
    /// 表記ゆれ（ピリオド・中黒・空白・感嘆符等）を吸収する
    /// ためのキーで、表示タイトルは従来どおり元の表記を使う。
    /// 記号のみのタイトルで空キーになる場合は、誤統合を避けて
    /// 従来の正規化タイトルへフォールバックする。
    ///
    /// 加えて、末尾の譜面バリアント表記を落としてからキー化
    /// する（2026-12-08 本人指摘: BEST OF BM98 の重複タイル）。
    /// 2000年代の BMS は難易度・キーモード・BGA 有無などの
    /// 譜面バリエーションを #TITLE の末尾に書く慣習があり
    /// （例: "mental travel (for kids)"、"SIREN(5key)"、
    /// "鋼の雫 -SP NORMAL-"、"WISDOM 7"）、現行の作法では
    /// それらは譜面選択シートで区別する同じ曲の譜面なので、
    /// 統合キーでは同一視する
    func normTitle(_ s: SongItem) -> String {
        let plain = s.title.trimmingCharacters(in: .whitespaces)
            .lowercased()
        let folded = s.title.folding(
            options: [.widthInsensitive, .caseInsensitive], locale: nil)
        let base = variantBaseTitle(folded)
        let stripped = alnumOnly(base)
        if !stripped.isEmpty { return stripped }
        // 記号だけのタイトルは、バリアント除去後の文字列自体を
        // キーにする（例: "(*^▽^*)" と、その -7key EX- 版）
        let baseTrimmed = base.trimmingCharacters(in: .whitespaces)
        if !baseTrimmed.isEmpty { return baseTrimmed }
        let orig = alnumOnly(folded)
        return orig.isEmpty ? plain : orig
    }
    func buildGroup(id: String, charts raw: [SongItem]) -> SongGroup {
        let charts = raw.sorted {
            if $0.keyMode != $1.keyMode { return $0.keyMode < $1.keyMode }
            let d0 = $0.difficulty >= 0 ? $0.difficulty : 99
            let d1 = $1.difficulty >= 0 ? $1.difficulty : 99
            if d0 != d1 { return d0 < d1 }
            return $0.playlevel < $1.playlevel
        }
        // 表示アーティストは最頻出の表記（同数なら短い方＝
        // クレジット抜きの主表記になりやすい）
        var artistCount: [String: Int] = [:]
        for c in charts { artistCount[c.artist, default: 0] += 1 }
        let displayArtist = artistCount.max {
            $0.value != $1.value
                ? $0.value < $1.value
                : $0.key.count > $1.key.count
        }?.key ?? charts[0].artist
        var folders: [String] = []
        for c in charts where !folders.contains(c.folder) {
            folders.append(c.folder)
        }
        return SongGroup(id: id, title: charts[0].title,
                         artist: displayArtist,
                         charts: charts, folders: folders)
    }

    // タイトルで振り分け（出現順を保持）
    var titleOrder: [String] = []
    var byTitle: [String: [SongItem]] = [:]
    for song in songs {
        let t = normTitle(song)
        if byTitle[t] == nil { titleOrder.append(t) }
        byTitle[t, default: []].append(song)
    }

    var groups: [SongGroup] = []
    for t in titleOrder {
        let set = byTitle[t] ?? []
        guard set.contains(where: hasRealTitle) else {
            // フォールバック名だけのタイトル: 従来どおり
            // フォルダ＋タイトル＋アーティストで分ける
            var order: [String] = []
            var map: [String: [SongItem]] = [:]
            for s in set {
                let key = s.folder + "\u{1}"
                    + s.artist.trimmingCharacters(in: .whitespaces)
                        .lowercased()
                if map[key] == nil { order.append(key) }
                map[key, default: []].append(s)
            }
            for key in order {
                groups.append(buildGroup(
                    id: "file\u{1}" + key + "\u{1}" + t,
                    charts: map[key] ?? []))
            }
            continue
        }
        // 第1段: フォルダ内グループ（フォルダ＋タイトル）
        var folderOrder: [String] = []
        var byFolder: [String: [SongItem]] = [:]
        for s in set {
            if byFolder[s.folder] == nil {
                folderOrder.append(s.folder)
            }
            byFolder[s.folder, default: []].append(s)
        }
        // 第2段: フォルダ間統合（union-find）。アーティスト主表記が
        // 一致するか、どちらかに表記が無い場合に統合する
        var parent = Array(0..<folderOrder.count)
        func root(_ x: Int) -> Int {
            var r = x
            while parent[r] != r { r = parent[r] }
            return r
        }
        func heads(_ idx: Int) -> (Set<String>, Bool) {
            var hs = Set<String>()
            var hasEmpty = false
            for c in byFolder[folderOrder[idx]] ?? [] {
                let h = artistHead(c.artist)
                if h.isEmpty { hasEmpty = true } else { hs.insert(h) }
            }
            return (hs, hasEmpty)
        }
        let headSets = folderOrder.indices.map { heads($0) }
        for i in folderOrder.indices {
            for j in (i + 1)..<folderOrder.count {
                let (hi, ei) = headSets[i]
                let (hj, ej) = headSets[j]
                if !hi.isDisjoint(with: hj) || ei || ej {
                    let (ri, rj) = (root(i), root(j))
                    if ri != rj { parent[rj] = ri }
                }
            }
        }
        var compOrder: [Int] = []
        var compCharts: [Int: [SongItem]] = [:]
        for (i, f) in folderOrder.enumerated() {
            let r = root(i)
            if compCharts[r] == nil { compOrder.append(r) }
            compCharts[r, default: []] += byFolder[f] ?? []
        }
        for r in compOrder {
            groups.append(buildGroup(
                id: "song\u{1}" + t + "\u{1}" + String(r),
                charts: compCharts[r] ?? []))
        }
    }
    return groups
}

/// 選曲画面（Library）— Juice B（Editorial）準拠の本実装・第一弾。
/// 純白基調、下線型の検索欄、ピル絞り込み、
/// タイルグリッド（3列/4列セグメント切替・設定に保持）。
/// 大見出しは 2026-12-09 本人指示で撤廃（タブ・パンくずと文言が
/// 重複するため）。パンくずのルート表記も同日に「TOP」へ変更。
/// スクロールするのはこの画面の中身だけ（Web の文脈どおり）。
struct LibraryView: View {
    var onBack: () -> Void = {}
    /// 曲タイルのタップで演奏開始する（RootView が差し込む。
    /// プレイ統合側の追加行。それ以外は Library 側の実装に従う）。
    /// 第2引数は曲グループ ID（ロード中のプレビュー保持用）
    var onSelect: (SongItem, String) -> Void = { _, _ in }
    /// 設定シートを閉じたときに RootView へ知らせる
    /// （dark_mode 等の再読み込み用）
    var onSettingsDismissed: () -> Void = {}

    /// ライブラリのストアは RootView が持ち、タイトル画面での
    /// 先行読み込み結果を共有する
    @ObservedObject var store: LibraryStore
    /// 曲ロードの進行状態（RootView のコーディネータ）。
    /// ロード中は下部に進捗バーを出し、二重決定を防ぎ、Esc を
    /// ロードのキャンセルに充てる（2026-12-09 ロード方式変更）
    @ObservedObject var playLoad: PlayLoadCoordinator
        = PlayLoadCoordinator()
    @StateObject private var collections = CollectionsStore()
    @StateObject private var upscale = UpscaleStore()
    /// 生成中ステータス帯の進捗源（プレビュー一括生成と動画BGA
    /// 自動変換の2ストアを購読する）
    @ObservedObject private var previewGen = PreviewGenStore.shared
    @ObservedObject private var videoConvert = VideoConvertStore.shared
    /// ナビゲーション状態は LibraryStore 側が正本（画面遷移で
    /// このビューが破棄されても保持される。2026-12-08 本人
    /// 依頼「戻ったとき直前のフォルダ展開に戻る」への対応）。
    /// 従来の参照名のまま使うため、転送用の計算プロパティを置く
    private var tab: Int { // 0 = Library, 1 = Favorites, 2 = Playlists
        get { store.navTab }
        nonmutating set { store.navTab = newValue }
    }
    /// オートプレイのトグル（config の autoplay と同期。即保存される）
    @State private var autoplayOn = false
    private var query: String {
        get { store.navQuery }
        nonmutating set { store.navQuery = newValue }
    }
    private var keyFilter: Int { // 0 = All, それ以外はキー数
        get { store.navKeyFilter }
        nonmutating set { store.navKeyFilter = newValue }
    }
    @State private var columns = 3
    @State private var didSetup = false
    /// 階層ナビゲーションのスタック（要素はグループの rel、先頭は ""）
    private var navStack: [String] {
        get { store.navStack }
        nonmutating set { store.navStack = newValue }
    }
    /// 仮想フォルダを開いている間はその種別（階層表示より優先）
    private var virtual: VirtualFolder? {
        get { store.navVirtual }
        nonmutating set { store.navVirtual = newValue }
    }
    /// 譜面選択シートが開いている数（スワイプで戻る操作を
    /// シート表示中に発火させないためのガード）
    @State private var openSheetCount = 0
    /// 設定シートの表示（選曲画面から設定へ行く導線。
    /// シートなので選曲の階層・スクロール状態は保たれる）
    @State private var showSettings = false
    /// About（このアプリについて）シートの表示。
    /// 上部タイトル「FUEKEY169」のクリックで開く
    @State private var showAbout = false
    /// マニュアルシートの表示。上部バーの設定アイコン（歯車）の
    /// 左隣のアイコン（menu_book）のクリックで開く
    @State private var showManual = false
    /// 譜面選択シートの対象グループ（カスタムモーダル提示用。
    /// nil で閉じている）
    @State private var chartSheetGroup: SongGroup?
    /// フォルダ階層遷移の方向（true = 潜る / false = 戻る）。
    /// プッシュ/ポップの遷移モーションの向きを決める
    private var navForward: Bool {
        get { store.navForward }
        nonmutating set { store.navForward = newValue }
    }
    /// タブ下線のスライド用 matchedGeometry の名前空間
    @Namespace private var tabUnderlineNS
    /// ホバー中のタブ番号（タブのホバー表現は枠ではなく文字色の
    /// 変化で示す。2026-12-09 本人指示）
    @State private var hoveredTab: Int?
    /// グリッドでホバー中のセル ID（セル直付け zIndex でその
    /// セルだけを最前面にする。モディファイア内側の zIndex は
    /// セル境界を越えて効かないための措置）
    @State private var hoveredCellID: String?
    /// 2本指スワイプ（戻る）の NSEvent 監視トークン
    @State private var swipeMonitor: Any?
    /// 2本指スワイプ（戻る）の判定状態
    @State private var swipeTracker = SwipeBackTracker()
    /// Esc キー（アプリ終了）の NSEvent 監視トークン
    @State private var escMonitor: Any?
    /// 「最近追加」用に譜面ファイルの更新日時で並べ替えた一覧のキャッシュ
    @State private var recentCache: [SongItem]?
    /// 「最近追加」バッジ対象の曲グループ ID 集合（refreshRecent
    /// GroupIDs で算出。判定基準はそちらのコメント参照）
    @State private var recentGroupIDs: Set<String> = []
    /// 画面左端の固定「＜」戻るボタンのホバー状態
    @State private var edgeBackHovering = false

    private let ink = Color.juiceInk

    private var currentRel: String { navStack.last ?? "" }
    private var isSearching: Bool { !query.isEmpty }

    /// ステータス帯に出す進捗（プレビュー生成と動画変換の両方が
    /// 走っている間は件数を合算する。変換は生成の前段なので、
    /// 合算は「パイプライン全体の進捗」として扱う）
    private var generationStatus: (label: String, done: Int, total: Int)? {
        if previewGen.running && videoConvert.running {
            return (L("変換・生成中"),
                    previewGen.done + videoConvert.done,
                    previewGen.total + videoConvert.total)
        }
        if videoConvert.running {
            return (L("動画BGA変換中"), videoConvert.done,
                    videoConvert.total)
        }
        if previewGen.running {
            return (L("プレビュー生成中"), previewGen.done,
                    previewGen.total)
        }
        return nil
    }

    /// 下部ステータス帯の表示有無と出し分け。優先順位は
    /// 曲ロード（進行中）＞ロード失敗＞生成系（プレビュー生成・
    /// 動画変換）: ロードはユーザーが曲を決定した直後の状態で、
    /// 生成系より優先して見せる。生成系はロード完了後に帯へ
    /// 戻る（処理自体は並行して続く）
    private var statusBarVisible: Bool {
        generationStatus != nil || playLoad.isLoading
            || playLoad.error != nil
    }

    private var groupByRel: [String: GroupItem] {
        Dictionary(store.groups.map { ($0.rel, $0) },
                   uniquingKeysWith: { first, _ in first })
    }

    /// 横断検索の結果（タイトル/アーティスト/ジャンル/所属フォルダ名に
    /// 部分一致。階層位置によらず全曲が対象）
    private var filtered: [SongItem] {
        store.songs.filter { song in
            if keyFilter != 0 && song.keyMode != keyFilter { return false }
            if query.isEmpty { return true }
            let q = query.lowercased()
            if song.title.lowercased().contains(q)
                || song.artist.lowercased().contains(q)
                || song.genre.lowercased().contains(q) { return true }
            if let label = folderLabel(song),
               label.lowercased().contains(q) { return true }
            return false
        }
    }

    /// 曲の所属フォルダの表示パス（"チーム › 曲フォルダ"）。
    /// ルート直下の曲は nil
    private func folderLabel(_ song: SongItem) -> String? {
        guard !song.folder.isEmpty else { return nil }
        var rel = ""
        var names: [String] = []
        for comp in song.folder.split(separator: "/") {
            rel = rel.isEmpty ? String(comp) : rel + "/" + comp
            names.append(groupByRel[rel]?.name ?? String(comp))
        }
        return names.joined(separator: " › ")
    }

    private var gridItems: [GridItem] {
        Array(repeating: GridItem(.flexible(), spacing: 22), count: columns)
    }

    var body: some View {
        ZStack {
            VStack(spacing: 0) {
                topBar
                tabBar
                // タブ切替は 200ms ease-in-out のクロスフェード
                // （モック遷移09）
                ZStack(alignment: .top) {
                    switch tab {
                    case 1:
                        FavoritesView(songs: store.songs,
                                      collections: collections)
                            .transition(.opacity)
                    case 2:
                        PlaylistsView(songs: store.songs,
                                      collections: collections)
                            .transition(.opacity)
                    default:
                        ScrollViewReader { proxy in
                            ScrollView {
                                VStack(alignment: .leading, spacing: 22) {
                                    header
                                    breadcrumb
                                    // 仮想フォルダの入口はルートでのみ、
                                    // コンパクトなボタン列で出す
                                    // （サムネイルタイルは 2026-12-09
                                    // 本人指示で撤廃）
                                    if currentRel.isEmpty && virtual == nil
                                        && !isSearching {
                                        specialEntriesRow
                                    }
                                    searchField
                                    filterRow
                                    // フォルダ階層のプッシュ/ポップは
                                    // コンテンツ領域だけを対象にする
                                    // （ヘッダ・パンくずは先行して切り替わる）
                                    ZStack(alignment: .topLeading) {
                                        content
                                            .id(navIdentity)
                                            .transition(navTransition)
                                    }
                                    .frame(maxWidth: .infinity,
                                           alignment: .topLeading)
                                }
                                .padding(.horizontal, 56)
                                .padding(.vertical, 28)
                                .frame(maxWidth: .infinity, alignment: .leading)
                            }
                            .onAppear { restoreScrollAnchor(proxy) }
                        }
                        .transition(.opacity)
                    }
                }
                .overlay(alignment: .leading) {
                    // 画面左端に固定の「＜」戻るボタン（2026-12-08
                    // 本人指示）: コンテンツ領域の左端いっぱいに
                    // 反応範囲を取り、階層を戻れる時だけ出す。
                    // パンくず先頭の旧ボタンは撤廃済み
                    if tab == 0 && canGoBack {
                        edgeBackButton
                    }
                }
                .frame(maxWidth: .infinity, maxHeight: .infinity)
                .safeAreaInset(edge: .bottom, spacing: 0) {
                    // 下端のステータス帯（重ねて表示）の高さ分だけ
                    // スクロール内容を持ち上げ、最下部のタイルが
                    // 帯に隠れないようにする
                    Color.clear
                        .frame(height: statusBarVisible ? 38 : 0)
                }
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)

            // 下部ステータス帯（画面下端に固定。スクロールには
            // 追従しない）。出し分けの優先順位は statusBarVisible
            // のコメント参照: 曲ロード中はロード進捗を最優先で
            // 出し、生成系の帯はロード完了後に戻る
            if playLoad.isLoading {
                VStack(spacing: 0) {
                    Spacer()
                    ChartLoadStatusBar(
                        stage: playLoad.stage,
                        fraction: playLoad.fraction,
                        done: playLoad.done,
                        total: playLoad.total,
                        songTitle: playLoad.songTitle)
                }
                .transition(.move(edge: .bottom)
                    .combined(with: .opacity))
            } else if let loadError = playLoad.error {
                VStack(spacing: 0) {
                    Spacer()
                    LoadErrorBar(message: loadError) {
                        playLoad.clearError()
                    }
                }
                .transition(.move(edge: .bottom)
                    .combined(with: .opacity))
            } else if let status = generationStatus {
                VStack(spacing: 0) {
                    Spacer()
                    GenerationStatusBar(label: status.label,
                                        done: status.done,
                                        total: status.total)
                }
                .transition(.move(edge: .bottom)
                    .combined(with: .opacity))
            }

            if showSettings {
                settingsOverlay
            }
            if showAbout {
                aboutOverlay
            }
            if showManual {
                manualOverlay
            }
            if let group = chartSheetGroup {
                chartOverlay(group)
            }
        }
        .background(Color.juiceBackground)
        .animation(.easeInOut(duration: 0.25), value: statusBarVisible)
        .onAppear(perform: setup)
        .onChange(of: store.isLoading) { loading in
            // ライブラリ読み込みが終わるたびに「最近追加」バッジの
            // 対象を算出し直す（タイトル画面で先行読み込み済みの
            // 場合は setup 側でも算出する）
            if !loading { refreshRecentGroupIDs() }
        }
        .onAppear { installSwipeMonitor() }
        .onDisappear { removeSwipeMonitor() }
        .onReceive(NotificationCenter.default.publisher(
            for: .fuekeySwipeBack)) { _ in
            handleSwipeBack()
        }
        .onReceive(NotificationCenter.default.publisher(
            for: .fuekeyEscapeKey)) { _ in
            handleEscapeKey()
        }
    }

    // MARK: - モーダル提示（カスタム）
    //
    // 譜面選択・設定の2つのシートは、モックGIF（遷移07/08）の
    // 仕様（背景を55%まで減光＋カードが 48pt 下からせり上がる、
    // 開 320ms ease-out / 閉 240ms ease-in）に合わせ、macOS 標準
    // シート（減光なし・上からスライド）ではなくカスタムの
    // オーバーレイ提示に寄せた。標準シートと二重にアニメーション
    // することはない。

    private var settingsOverlay: some View {
        ZStack {
            Color.black.opacity(0.55)
                .ignoresSafeArea()
                // ウィンドウ外（減光部分）のクリックでも戻るボタンと
                // 同じ経路で閉じる（譜面シートと同じ作法。
                // 2026-12-09 本人指示）
                .onTapGesture { closeSettings() }
                .transition(.opacity)
            SettingsView(onBack: { closeSettings() })
                .frame(maxWidth: 1100, maxHeight: 700)
                .background(Color.juiceBackground)
                .clipShape(RoundedRectangle(cornerRadius: 18))
                .shadow(color: .black.opacity(0.3), radius: 30, y: 12)
                .padding(36)
                .transition(.opacity.combined(with: .offset(y: 48)))
        }
        .zIndex(10)
    }

    private func chartOverlay(_ group: SongGroup) -> some View {
        ZStack {
            Color.black.opacity(0.55)
                .ignoresSafeArea()
                .onTapGesture { closeChartSheet() }
                .transition(.opacity)
            ChartSelectSheet(group: group, collections: collections,
                             upscale: upscale,
                             onSelect: { selectSong($0, groupID: group.id) },
                             onClose: { closeChartSheet() })
                .clipShape(RoundedRectangle(cornerRadius: 18))
                .shadow(color: .black.opacity(0.3), radius: 30, y: 12)
                .transition(.opacity.combined(with: .offset(y: 48)))
        }
        .zIndex(20)
    }

    /// About シートは設定と同じ作法（減光＋カード、外側クリック
    /// で閉じる、開 320ms / 閉 240ms）で出す
    private var aboutOverlay: some View {
        ZStack {
            Color.black.opacity(0.55)
                .ignoresSafeArea()
                .onTapGesture { closeAbout() }
                .transition(.opacity)
            AboutView(onBack: { closeAbout() })
                .frame(maxWidth: 900, maxHeight: 640)
                .background(Color.juiceBackground)
                .clipShape(RoundedRectangle(cornerRadius: 18))
                .shadow(color: .black.opacity(0.3), radius: 30, y: 12)
                .padding(36)
                .transition(.opacity.combined(with: .offset(y: 48)))
        }
        .zIndex(10)
    }

    /// マニュアルシートも設定／About と同じ作法（減光＋カード、
    /// 外側クリックで閉じる、開 320ms / 閉 240ms）で出す
    private var manualOverlay: some View {
        ZStack {
            Color.black.opacity(0.55)
                .ignoresSafeArea()
                .onTapGesture { closeManual() }
                .transition(.opacity)
            ManualView(onBack: { closeManual() })
                .frame(maxWidth: 900, maxHeight: 700)
                .background(Color.juiceBackground)
                .clipShape(RoundedRectangle(cornerRadius: 18))
                .shadow(color: .black.opacity(0.3), radius: 30, y: 12)
                .padding(36)
                .transition(.opacity.combined(with: .offset(y: 48)))
        }
        .zIndex(10)
    }

    private func openManual() {
        withAnimation(.easeOut(duration: 0.32)) { showManual = true }
    }

    private func closeManual() {
        withAnimation(.easeIn(duration: 0.24)) { showManual = false }
    }

    private func openAbout() {
        withAnimation(.easeOut(duration: 0.32)) { showAbout = true }
    }

    private func closeAbout() {
        withAnimation(.easeIn(duration: 0.24)) { showAbout = false }
    }

    private func openSettings() {
        withAnimation(.easeOut(duration: 0.32)) { showSettings = true }
    }

    private func closeSettings() {
        withAnimation(.easeIn(duration: 0.24)) { showSettings = false }
        onSettingsDismissed()
    }

    private func openChartSheet(_ group: SongGroup) {
        withAnimation(.easeOut(duration: 0.32)) { chartSheetGroup = group }
    }

    private func closeChartSheet() {
        withAnimation(.easeIn(duration: 0.24)) { chartSheetGroup = nil }
    }

    /// トラックパッドの2本指スワイプ（右方向＝戻る）を監視する。
    /// 標準の2本指スワイプは scrollWheel として届くためそちらを
    /// 蓄積判定し、3本指ページスワイプ設定時の .swipe も併せて
    /// 受ける（判定は SwipeBackTracker）。監視クロージャは通知を
    /// 投げるだけにし、状態の判定と実行はビュー側
    /// （handleSwipeBack）で行う。イベントは消費せず素通しする
    /// ので、通常のスクロール操作には影響しない
    private func installSwipeMonitor() {
        guard swipeMonitor == nil else { return }
        let tracker = swipeTracker
        swipeMonitor = NSEvent.addLocalMonitorForEvents(
            matching: [.swipe, .scrollWheel]) { event in
            if tracker.handle(event) {
                fuekey169_shell_log("swipeback: gesture detected")
                NotificationCenter.default.post(
                    name: .fuekeySwipeBack, object: nil)
            }
            return event
        }
        // Esc キーも同じ流儀で監視する（選曲画面で Esc＝アプリ
        // 終了、2026-12-07 本人指示）。イベントは消費せず素通し
        // し、シート表示中の Esc（シートを閉じる）はシート側に
        // 任せる。終了の判定は handleEscapeKey で行う
        guard escMonitor == nil else { return }
        escMonitor = NSEvent.addLocalMonitorForEvents(
            matching: .keyDown) { event in
            if event.keyCode == 53 { // Escape
                NotificationCenter.default.post(
                    name: .fuekeyEscapeKey, object: nil)
            }
            return event
        }
    }

    private func removeSwipeMonitor() {
        if let swipeMonitor {
            NSEvent.removeMonitor(swipeMonitor)
        }
        swipeMonitor = nil
        if let escMonitor {
            NSEvent.removeMonitor(escMonitor)
        }
        escMonitor = nil
    }

    /// スワイプで戻る際の競合ガード: Library タブ表示中・シートが
    /// 開いていない・モーダル表示中でない・検索中でない・戻れる
    /// 階層にいる、の全てを満たすときだけ階層を1つ上がる
    private func handleSwipeBack() {
        guard tab == 0, openSheetCount == 0, !showSettings, !showAbout,
              !showManual,
              chartSheetGroup == nil,
              NSApp.modalWindow == nil, !isSearching, canGoBack
        else { return }
        goBack()
    }

    /// 選曲画面での Esc = アプリ終了。譜面選択シートが開いている
    /// 間はまずシートを閉じ、設定シート表示中とフォルダ選択
    /// パネル等のモーダル表示中は終了させない。
    /// 曲ロード中は Esc = ロードのキャンセル（終了より優先。
    /// 2026-12-09 ロード方式変更）
    private func handleEscapeKey() {
        if chartSheetGroup != nil {
            closeChartSheet()
            return
        }
        if showAbout {
            closeAbout()
            return
        }
        if showManual {
            closeManual()
            return
        }
        if playLoad.isLoading {
            playLoad.cancel()
            return
        }
        guard openSheetCount == 0, !showSettings, !showManual,
              NSApp.modalWindow == nil
        else { return }
        NSApp.terminate(nil)
    }

    /// Library / Favorites / Playlists のタブ（Editorial 風の
    /// テキストタブ＋アクセントの下線）。
    /// ホバー表現は 2026-12-09 の本人指示で変更: 枠（JuiceHover）は
    /// 付けず、ホバー中の非選択タブの文字・アイコンの色を選択中
    /// タブと同じ ink に変える。地色の変化も付けない
    private var tabBar: some View {
        HStack(spacing: 26) {
            ForEach(Array([("Library", "library_music"),
                           ("Favorites", "star"),
                           ("Playlists", "queue_music")].enumerated()),
                    id: \.offset) { i, item in
                Button(action: {
                    // コンテンツのクロスフェードと下線のスライドを
                    // 同じ 200ms ease-in-out で動かす（モック遷移09）
                    withAnimation(.easeInOut(duration: 0.2)) { tab = i }
                }) {
                    VStack(spacing: 6) {
                        HStack(spacing: 6) {
                            // Favorites の ★ は選択中だけ塗る
                            MSIcon(name: item.1, size: 17,
                                   filled: item.1 == "star" && tab == i)
                            Text(item.0)
                                .font(.system(size: 14, weight: .semibold))
                        }
                        .foregroundStyle(tab == i || hoveredTab == i
                                         ? ink : Color.juiceMuted)
                        ZStack {
                            if tab == i {
                                Rectangle()
                                    .fill(Color.juiceAccent)
                                    .matchedGeometryEffect(
                                        id: "tabUnderline",
                                        in: tabUnderlineNS)
                            } else {
                                Rectangle()
                                    .fill(Color.clear)
                            }
                        }
                        .frame(height: 2)
                    }
                    .padding(.horizontal, 6)
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .animation(.easeOut(duration: 0.18), value: hoveredTab)
                .onHover { inside in
                    if inside {
                        hoveredTab = i
                        NSCursor.pointingHand.push()
                    } else {
                        if hoveredTab == i { hoveredTab = nil }
                        NSCursor.pop()
                    }
                }
                .onDisappear {
                    if hoveredTab == i {
                        hoveredTab = nil
                        NSCursor.pop()
                    }
                }
            }
            Spacer()
        }
        .padding(.horizontal, 56)
        .padding(.top, 12)
        .overlay(alignment: .bottom) {
            Rectangle().fill(Color.juiceHairline).frame(height: 1)
        }
    }

    // MARK: - 部品

    private var topBar: some View {
        // タイトルは HStack の Spacer 挟みだと左右要素の幅の差で
        // 中心が全体幅の中心からずれるため、ZStack でバー全体幅の
        // 中心に独立して置く（2026-12-09 本人指摘）。左右の要素は
        // 従来どおり HStack 側に置き、位置・機能は変えない。
        ZStack {
            HStack(spacing: 20) {
                Button(action: onBack) {
                    HStack(spacing: 5) {
                        MSIcon(name: "arrow_back", size: 16)
                        Text("Title")
                            .font(.system(size: 13, weight: .semibold))
                    }
                    .padding(.horizontal, 8)
                    .padding(.vertical, 5)
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .foregroundStyle(ink)
                .juiceHover(cornerRadius: 999)

                Spacer()

                Button(action: chooseFolder) {
                    HStack(spacing: 6) {
                        MSIcon(name: "folder_open", size: 16)
                        Text(L("フォルダを選ぶ"))
                            .font(.system(size: 13, weight: .semibold))
                    }
                    .padding(.horizontal, 8)
                    .padding(.vertical, 5)
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                // ダークではオレンジ文字にせず主文字色（白）にする
                // （2026-12-09 本人指示）。ライトは設定アイコンと同じ
                // 主文字色にする（2026-12-09 本人指示）。
                .foregroundStyle(Color.juiceLinkText)
                .juiceHover(cornerRadius: 999)

                // マニュアルへの導線（2026-12-10 本人指示）:
                // 設定アイコン（歯車）の左隣に本のアイコンのみで置く。
                // 意味はツールチップで補う
                Button(action: { openManual() }) {
                    MSIcon(name: "menu_book", size: 19)
                        .padding(.horizontal, 8)
                        .padding(.vertical, 5)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .foregroundStyle(ink)
                .juiceHover(cornerRadius: 999)
                .help(L("マニュアル"))

                // 設定への導線（2026-12-07 本人要望）: モーダルで開く
                // ので選曲画面の階層・スクロール状態は保たれる。
                // 表示は歯車アイコンのみ（2026-12-09 本人指定例）
                Button(action: { openSettings() }) {
                    MSIcon(name: "settings", size: 19)
                        .padding(.horizontal, 8)
                        .padding(.vertical, 5)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .foregroundStyle(ink)
                .juiceHover(cornerRadius: 999)
                .help(L("設定"))

                // オートプレイのトグル（ON で曲を選ぶとオートプレイで
                // 開始する。状態は config に保存され再起動後も残る）。
                // ラベルは bolt アイコンにし、状態語はツールチップに残す
                Toggle(isOn: $autoplayOn) {
                    MSIcon(name: "bolt", size: 17)
                        .foregroundStyle(autoplayOn ? Color.juiceAccentText
                                                    : Color.juiceMuted)
                }
                .toggleStyle(.switch)
                // ON の色はシステム既定（青）でなくアクセントにする
                // （2026-12-09 本人指示）
                .tint(Color.juiceAccent)
                .controlSize(.small)
                .help(L("ONにすると、選んだ曲がオートプレイで始まります（スコアは記録されません）"))
                .onChange(of: autoplayOn) { AppSettings.setAutoplay($0) }
            }

            // タイトルはボタン化し、クリックで About（このアプリ
            // について）を開く（2026-12-09 本人指示）。ホバーは
            // 他のボタンと同じオレンジ枠（JuiceHover カプセル）。
            // 中心は従来どおり ZStack の中心＝バー全体幅の中心で、
            // 左右要素の幅には依存しない。ZStack の最後に置いて
            // 中央付近のクリックを確実に受ける
            Button(action: { openAbout() }) {
                Text("FUEKEY169")
                    .font(.system(size: 12, weight: .semibold,
                                  design: .monospaced))
                    .tracking(3)
                    .padding(.horizontal, 10)
                    .padding(.vertical, 5)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .foregroundStyle(Color.juiceAccentText)
            .juiceHover(cornerRadius: 999)
            .help(L("このアプリについて"))
        }
        .padding(.horizontal, 56)
        .padding(.vertical, 14)
        .overlay(alignment: .bottom) {
            Rectangle().fill(Color.juiceHairline).frame(height: 1)
        }
    }

    /// 見出し行。大見出し「Library.」はタブ・パンくずと文言が
    /// 重複するため 2026-12-09 本人指示で撤廃した。読み込み中表示と
    /// 件数表示は他に表示場所がないため、この行に 13pt で残す
    private var header: some View {
        HStack(alignment: .lastTextBaseline, spacing: 16) {
            if store.isLoading {
                Text(L("読み込み中…"))
                    .font(.system(size: 13))
                    .foregroundStyle(Color.juiceMuted)
            } else if !store.rootPath.isEmpty {
                Text(countText)
                    .font(.system(size: 13, weight: .regular, design: .monospaced))
                    .foregroundStyle(Color.juiceMuted)
            }
            Spacer()
        }
    }

    /// 見出し脇の件数表示（現在地・検索・仮想フォルダに応じて切り替える）
    private var countText: String {
        if isSearching { return "\(filtered.count) charts" }
        if let v = virtual { return "\(virtualSongs(v).count) charts" }
        if currentRel.isEmpty { return "\(store.songs.count) charts" }
        if let g = groupByRel[currentRel] { return "\(g.totalCharts) charts" }
        return "\(store.songs.count) charts"
    }

    /// パンくず: TOP › チーム › 曲フォルダ。各要素をタップすると
    /// その階層へ戻る。仮想フォルダ中は TOP › 仮想フォルダ名。
    /// ルート表記はタブと文言が重複するため 2026-12-09 本人指示で
    /// 「Library」から「TOP」へ変更した
    private var breadcrumb: some View {
        HStack(spacing: 7) {
            // 戻る操作は画面左端の固定「＜」ボタンへ移設した
            // （2026-12-08 本人指示でパンくず先頭のボタンは撤廃。
            // ⌘[ のショートカットも左端ボタン側へ移した）
            crumbButton(title: "TOP",
                        active: currentRel.isEmpty && virtual == nil) {
                goRoot()
            }
            if let v = virtual {
                Text("›").foregroundStyle(Color.juiceFaint)
                Text(v.title)
                    .font(.system(size: 13, weight: .semibold))
                    .foregroundStyle(ink)
            } else {
                ForEach(Array(navStack.dropFirst().enumerated()),
                        id: \.offset) { i, rel in
                    Text("›").foregroundStyle(Color.juiceFaint)
                    crumbButton(title: groupByRel[rel]?.name ?? rel,
                                active: rel == currentRel) {
                        navForward = false
                        withAnimation(.easeOut(duration: 0.3)) {
                            navStack = Array(navStack.prefix(i + 2))
                        }
                    }
                }
            }
            if isSearching {
                Text("›").foregroundStyle(Color.juiceFaint)
                Text(L("全フォルダから検索中"))
                    .font(.system(size: 13))
                    .foregroundStyle(Color.juiceMuted)
            }
            Spacer()
        }
    }

    private func crumbButton(title: String, active: Bool,
                             action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(title)
                .font(.system(size: 13,
                             weight: active ? .semibold : .regular))
                .foregroundStyle(active ? ink : Color.juiceMuted)
                .lineLimit(1)
                .padding(.horizontal, 6)
                .padding(.vertical, 3)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .juiceHover(cornerRadius: 999, scales: false)
    }

    /// 仮想フォルダ（すべての曲／お気に入り／最近追加）の入口列。
    /// ルートでのみ表示する。以前はグリッド先頭のサムネイルタイル
    /// だったが、実フォルダと見分けがつきにくく場所も取るため、
    /// アイコン＋タイトル＋件数のコンパクトなボタンに置き換えた
    /// （2026-12-09 本人指示）。ホバー枠は既存のカプセルの作法。
    private var specialEntriesRow: some View {
        HStack(spacing: 10) {
            ForEach(VirtualFolder.allCases) { v in
                specialEntryButton(v)
            }
            Spacer()
        }
    }

    private func specialEntryButton(_ v: VirtualFolder) -> some View {
        Button(action: { openVirtual(v) }) {
            HStack(spacing: 7) {
                MSIcon(name: v.symbolName, size: 16,
                       filled: v == .favorites)
                    .foregroundStyle(Color.juiceAccentText)
                Text(v.title)
                    .font(.system(size: 13, weight: .semibold))
                    .foregroundStyle(ink)
                Text("\(virtualSongs(v).count)")
                    .font(.system(size: 12, weight: .regular,
                                  design: .monospaced))
                    .foregroundStyle(Color.juiceFaint)
            }
            .padding(.horizontal, 14)
            .padding(.vertical, 7)
            .background(Color.juiceSurface)
            .clipShape(Capsule())
            .contentShape(Capsule())
        }
        .buttonStyle(.plain)
        .juiceHover(cornerRadius: 999)
    }

    private var searchField: some View {
        HStack(spacing: 10) {
            MSIcon(name: "search", size: 19)
                .foregroundStyle(Color.juiceMuted)
            TextField("Search the library…", text: $store.navQuery)
                .textFieldStyle(.plain)
                .font(.system(size: 17))
            if !query.isEmpty {
                Button(action: { query = "" }) {
                    MSIcon(name: "close", size: 17)
                        .foregroundStyle(Color.juiceFaint)
                        .padding(4)
                        .contentShape(Circle())
                }
                .buttonStyle(.plain)
                .juiceHover(cornerRadius: 999)
            }
        }
        .padding(.vertical, 8)
        .overlay(alignment: .bottom) {
            Rectangle().fill(Color.juiceHairlineStrong).frame(height: 1)
        }
    }

    private var filterRow: some View {
        HStack(spacing: 10) {
            // キーフィルタ: All はテキストのまま、キー数は
            // レーン線の本数＋小さな数字で図形化する
            // （2026-12-09 本人承認のモック形）
            pill(title: "All", selected: keyFilter == 0) {
                keyFilter = 0
            }
            ForEach([5, 7, 9, 10, 14], id: \.self) { mode in
                Button(action: { keyFilter = mode }) {
                    // 5/7keys のスクラッチ線はプレイ画面の
                    // スクラッチ位置設定に連動する（2026-12-10
                    // 本人指示）。設定値は body 評価のたびに
                    // 読み直すため、設定画面で切り替えて戻った
                    // 時点でアイコンにも反映される
                    LaneFigure(count: mode, selected: keyFilter == mode,
                               scratchRight: (mode == 5 || mode == 7)
                                   && AppSettings.scratchPos(keyMode: mode) == 1)
                        .padding(.horizontal, 15)
                        .padding(.vertical, 7)
                        .background(keyFilter == mode
                                    ? Color.juiceAccent : Color.juiceSurface)
                        .foregroundStyle(keyFilter == mode
                                          ? Color.juiceOnAccent : ink)
                        .clipShape(Capsule())
                }
                .buttonStyle(.plain)
                .juiceHover(cornerRadius: 999)
            }

            Spacer()

            // 列数セグメント（3列/4列は縦線の本数で図形化。
            // 本人の指定例）。変更はその場で効き、Cコア設定
            // （tile_columns）に即保存される
            HStack(spacing: 0) {
                ForEach([3, 4], id: \.self) { n in
                    Button(action: { setColumns(n) }) {
                        ColumnFigure(count: n)
                            .padding(.horizontal, 14)
                            .padding(.vertical, 7)
                            .background(columns == n ? ink : Color.clear)
                            .foregroundStyle(columns == n ? Color.juiceOnInk : ink)
                            .clipShape(Capsule())
                            // ColumnFigure は Shape なので、既定の
                            // 当たり判定はバーの塗り部分だけ（枠の
                            // 約1割）になり、大半のクリックが外れて
                            // いた（2026-12-09 本人指摘）。カプセル
                            // 全体を当たり判定にする
                            .contentShape(Capsule())
                    }
                    .buttonStyle(.plain)
                    .juiceHover(cornerRadius: 999)
                }
            }
            .padding(3)
            .background(Color.juiceSurface)
            .clipShape(Capsule())
        }
    }

    private func pill(title: String, selected: Bool,
                      action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(title)
                .font(.system(size: 13, weight: .semibold))
                .padding(.horizontal, 15)
                .padding(.vertical, 7)
                .background(selected ? Color.juiceAccent : Color.juiceSurface)
                .foregroundStyle(selected ? Color.juiceOnAccent : ink)
                .clipShape(Capsule())
        }
        .buttonStyle(.plain)
        .juiceHover(cornerRadius: 999)
    }

    @ViewBuilder
    private var content: some View {
        if store.rootPath.isEmpty {
            VStack(spacing: 14) {
                Text(L("曲フォルダが未設定です"))
                    .font(.system(size: 17, weight: .semibold))
                    .foregroundStyle(ink)
                Button(action: chooseFolder) {
                    HStack(spacing: 6) {
                        MSIcon(name: "folder_open", size: 18)
                        Text(L("フォルダを選ぶ"))
                            .font(.system(size: 15, weight: .semibold))
                    }
                    .padding(.horizontal, 10)
                    .padding(.vertical, 6)
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .foregroundStyle(Color.juiceAccentText)
                .juiceHover(cornerRadius: 999)
            }
            .padding(.vertical, 40)
        } else if isSearching {
            if filtered.isEmpty && !store.isLoading {
                emptyText(L("該当する曲がありません"))
            } else {
                groupGrid(filtered, showFolder: true)
            }
        } else if let v = virtual {
            let list = virtualSongs(v)
            if list.isEmpty && !store.isLoading {
                emptyText(v == .favorites
                    ? L("お気に入りはまだありません")
                    : L("該当する曲がありません"))
            } else {
                groupGrid(list, showFolder: true)
            }
        } else {
            let cells = hierarchyCells
            if cells.isEmpty && !store.isLoading {
                emptyText(L("このフォルダは空です"))
            } else {
                LazyVGrid(columns: gridItems, spacing: 26) {
                    ForEach(cells) { cell in
                        switch cell {
                        case .folder(let g):
                            FolderTile(group: g,
                                       thumbnailPath: representativeThumbnail(g),
                                       previewChartPath: representativeChartPath(g),
                                       previewLocked: playLoad.isLoading)
                                .juiceHoverTile { inside in
                                    cellHoverChanged(id: cell.id,
                                                     inside: inside)
                                }
                                .zIndex(hoveredCellID == cell.id ? 100 : 0)
                                .id(cell.id)
                                .onTapGesture { openFolder(g) }
                        case .group(let g):
                            GroupTile(group: g, collections: collections,
                                      upscale: upscale,
                                      isRecent: recentGroupIDs.contains(g.id),
                                      onSelect: { selectSong($0, groupID: g.id) },
                                      chartSheetOpen: chartSheetGroup?.id == g.id,
                                      previewHold: playLoad.isLoading
                                          && playLoad.loadingGroupID == g.id,
                                      previewLocked: playLoad.isLoading
                                          && playLoad.loadingGroupID != g.id,
                                      onShowCharts: { openChartSheet($0) },
                                      onSheetChange: sheetCounterChanged)
                                .juiceHoverTile { inside in
                                    cellHoverChanged(id: cell.id,
                                                     inside: inside)
                                }
                                .zIndex(hoveredCellID == cell.id ? 100 : 0)
                                .id(cell.id)
                        case .flat(let g):
                            GroupTile(group: g, collections: collections,
                                      upscale: upscale,
                                      folderLabel: folderLabel(g.representative),
                                      isRecent: recentGroupIDs.contains(g.id),
                                      onSelect: { selectSong($0, groupID: g.id) },
                                      chartSheetOpen: chartSheetGroup?.id == g.id,
                                      previewHold: playLoad.isLoading
                                          && playLoad.loadingGroupID == g.id,
                                      previewLocked: playLoad.isLoading
                                          && playLoad.loadingGroupID != g.id,
                                      onShowCharts: { openChartSheet($0) },
                                      onSheetChange: sheetCounterChanged)
                                .juiceHoverTile { inside in
                                    cellHoverChanged(id: cell.id,
                                                     inside: inside)
                                }
                                .zIndex(hoveredCellID == cell.id ? 100 : 0)
                                .id(cell.id)
                        }
                    }
                }
            }
        }
    }

    private func emptyText(_ text: String) -> some View {
        Text(text)
            .font(.system(size: 15))
            .foregroundStyle(Color.juiceMuted)
            .padding(.vertical, 40)
    }

    /// フラットな曲グリッド（検索結果・仮想フォルダ用。
    /// 1曲1グループで表示し、所属フォルダを併記する）
    private func groupGrid(_ list: [SongItem], showFolder: Bool) -> some View {
        LazyVGrid(columns: gridItems, spacing: 26) {
            ForEach(makeSongGroups(list)) { group in
                GroupTile(group: group, collections: collections,
                          upscale: upscale,
                          folderLabel: showFolder
                              ? folderLabel(group.representative) : nil,
                          isRecent: recentGroupIDs.contains(group.id),
                          onSelect: { selectSong($0, groupID: group.id) },
                          chartSheetOpen: chartSheetGroup?.id == group.id,
                          previewHold: playLoad.isLoading
                              && playLoad.loadingGroupID == group.id,
                          previewLocked: playLoad.isLoading
                              && playLoad.loadingGroupID != group.id,
                          onShowCharts: { openChartSheet($0) },
                          onSheetChange: sheetCounterChanged)
                    .juiceHoverTile { inside in
                        cellHoverChanged(id: "grid:" + group.id,
                                         inside: inside)
                    }
                    .zIndex(hoveredCellID == "grid:" + group.id ? 100 : 0)
                    .id("grid:" + group.id)
            }
        }
    }

    /// 現在の階層のセル列: サブフォルダ（フォルダタイル）の後に
    /// 直下の曲が続く。仮想フォルダはグリッドには出さず、ルート
    /// 上部の入口列（specialEntriesRow）から辿る。
    /// ルート（最上位）では曲を出さずフォルダのみ表示する
    /// （2026-12-08 本人指示。引き上げも直下の曲も対象外で、
    /// 曲はフォルダへ入ってから出す。全曲へは仮想フォルダ
    /// 「すべて」から辿れる）。フォルダ内では従来どおり
    /// 最下層の引っ張り出し（2026-12-07 本人指示）: ホバー
    /// プレビューは曲タイルでしか鳴らないため、曲タイルを
    /// 上の階層へ寄せる。引き上げの条件は2段:
    /// (a) 配下の曲グループが4曲以下の子フォルダは従来どおり
    ///     フォルダとして出さず中の曲を引き上げる。
    /// (b) 直下に譜面を持たない中間フォルダ（chartCount == 0、
    ///     BOF22 のチームフォルダ等）は、配下が12曲以下なら
    ///     同様に曲を引き上げる。
    /// 配下が13曲以上のフォルダはフォルダタイルのまま残す
    /// （BOF22 直下に全曲を無差別に並べる破綻を避けるため。
    /// 大きなフォルダも開けば内側で同じ規則が再帰的に効く）。
    /// 実フォルダ構成は変更しない表示だけの変換で、引き上げた
    /// 曲には由来フォルダ名（folderLabel）を併記する
    private var hierarchyCells: [LibraryGridCell] {
        var cells: [LibraryGridCell] = []
        // フォルダをまたぐ統合グループが、引き上げ（子フォルダ
        // 経由）と直下の両方から二重に出ないよう、表示済みの
        // グループ ID を記録して一本化する。タイルが持つ譜面は
        // 統合元の全フォルダ分（譜面選択シートで全て選べる）
        var seen = Set<String>()
        for g in childGroups(of: currentRel) {
            if !currentRel.isEmpty,
               let subs = store.subtreeGroups[g.rel],
               !subs.isEmpty,
               subs.count <= 4 || (g.chartCount == 0 && subs.count <= 12) {
                for sg in subs where !seen.contains(sg.id) {
                    let inScope = sg.charts.contains {
                        ($0.folder == g.rel
                            || $0.folder.hasPrefix(g.rel + "/"))
                            && (keyFilter == 0 || $0.keyMode == keyFilter)
                    }
                    if inScope {
                        seen.insert(sg.id)
                        cells.append(.flat(sg))
                    }
                }
            } else {
                cells.append(.folder(g))
            }
        }
        if !currentRel.isEmpty {
            for sg in store.songGroups where !seen.contains(sg.id) {
                let inScope = sg.charts.contains {
                    $0.folder == currentRel
                        && (keyFilter == 0 || $0.keyMode == keyFilter)
                }
                if inScope {
                    seen.insert(sg.id)
                    cells.append(.group(sg))
                }
            }
        }
        return cells
    }

    /// rel 直下のサブフォルダ（名称の自然順。数値接頭辞の
    /// エントリー番号順を壊さない）
    private func childGroups(of rel: String) -> [GroupItem] {
        store.groups
            .filter { $0.parentRel == rel && $0.rel != rel }
            .sorted { naturalLess($0.name, $1.name) }
    }

    /// フォルダタイルの代表サムネイル: 読み込み時に配下の曲から
    /// ランダムに選んだ1曲のサムネイルを使う（2026-12-09 本人
    /// 指示）。未計算の間は従来どおり配下で最初に見つかる曲の
    /// サムネイルにフォールバックする（§10.4）
    private func representativeThumbnail(_ g: GroupItem) -> String? {
        if let pick = store.folderThumbnails[g.rel] { return pick }
        if g.rel.isEmpty { return store.songs.first?.thumbnailPath }
        let prefix = g.rel + "/"
        return store.songs.first {
            $0.folder == g.rel || $0.folder.hasPrefix(prefix)
        }?.thumbnailPath
    }

    /// フォルダタイルのホバープレビュー用: 代表サムネイルに選ばれた
    /// 曲の譜面パス（サムネイルと GIF が同じ曲を指すよう、選出結果を
    /// そのまま引く）。未計算の間は代表サムネイルのフォールバックと
    /// 同じく、配下で最初に見つかる曲の譜面を返す
    private func representativeChartPath(_ g: GroupItem) -> String? {
        if let pick = store.folderPreviewCharts[g.rel] { return pick }
        if g.rel.isEmpty { return store.songs.first?.id }
        let prefix = g.rel + "/"
        return store.songs.first {
            $0.folder == g.rel || $0.folder.hasPrefix(prefix)
        }?.id
    }

    /// 仮想フォルダの中身（フラットな曲一覧）
    private func virtualSongs(_ v: VirtualFolder) -> [SongItem] {
        let base: [SongItem]
        switch v {
        case .all:
            base = store.songs
        case .favorites:
            base = store.songs.filter { collections.favorites.contains($0.id) }
        case .recent:
            base = recentCache ?? store.songs
        }
        return base.filter { keyFilter == 0 || $0.keyMode == keyFilter }
    }

    /// 数字チャンクを数値として比べる自然順比較
    private func naturalLess(_ a: String, _ b: String) -> Bool {
        let aa = Array(a), bb = Array(b)
        var i = 0, j = 0
        while i < aa.count && j < bb.count {
            if aa[i].isNumber && bb[j].isNumber {
                var na = "", nb = ""
                while i < aa.count && aa[i].isNumber { na.append(aa[i]); i += 1 }
                while j < bb.count && bb[j].isNumber { nb.append(bb[j]); j += 1 }
                let va = Int(na) ?? 0, vb = Int(nb) ?? 0
                if va != vb { return va < vb }
                if na.count != nb.count { return na.count < nb.count }
            } else {
                if aa[i] != bb[j] { return aa[i] < bb[j] }
                i += 1
                j += 1
            }
        }
        return aa.count - i < bb.count - j
    }

    // MARK: - 階層ナビゲーション

    /// 階層遷移モーションの対象を識別するキー（仮想フォルダと
    /// 現在の階層パス）。検索やフィルタの変更では変えない
    private var navIdentity: String {
        (virtual?.rawValue ?? "") + "|" + currentRel
    }

    /// プッシュ/ポップの遷移（モック遷移05/06、300ms ease-out）:
    /// 潜る: 新階層が右から 140pt 寄る＋フェード、旧階層は左へ
    /// 48pt＋フェード（パララックス）。戻る: その逆
    private var navTransition: AnyTransition {
        if navForward {
            return .asymmetric(
                insertion: .offset(x: 140).combined(with: .opacity),
                removal: .offset(x: -48).combined(with: .opacity))
        }
        return .asymmetric(
            insertion: .offset(x: -48).combined(with: .opacity),
            removal: .offset(x: 140).combined(with: .opacity))
    }

    private func goRoot() {
        navForward = false
        withAnimation(.easeOut(duration: 0.3)) {
            navStack = [""]
            virtual = nil
        }
    }

    private func openFolder(_ g: GroupItem) {
        navForward = true
        withAnimation(.easeOut(duration: 0.3)) {
            virtual = nil
            navStack.append(g.rel)
            // 中間フォルダの引っ張り出し: 直下に譜面がなく子フォルダが
            // 1つだけの階層は、経由せずにそのまま潜る（パンくずには
            // 全階層が残るので、戻るボタンで1段ずつ上がれる）
            while let cur = navStack.last,
                  let curGroup = groupByRel[cur],
                  curGroup.chartCount == 0 {
                let children = childGroups(of: cur)
                guard children.count == 1, let only = children.first
                else { break }
                navStack.append(only.rel)
            }
        }
    }

    /// 譜面選択シートの開閉を数える（スワイプ戻りのガード用）
    private func sheetCounterChanged(_ presented: Bool) {
        openSheetCount += presented ? 1 : -1
    }

    /// セルのホバー変化を受けて最前面セルを管理する
    private func cellHoverChanged(id: String, inside: Bool) {
        if inside {
            hoveredCellID = id
        } else if hoveredCellID == id {
            hoveredCellID = nil
        }
    }

    /// 画面左端に固定の「＜」戻るボタン（2026-12-08 本人指示）。
    /// 当たり判定はコンテンツ領域の左端 56pt × 全高（タイルの
    /// 左余白ゾーンと一致させ、タイル本体には被らない）。視覚は
    /// 縦中央の円形チップに chevron.left を載せたものだけにし、
    /// ホバー反応は手形カーソル＋帯全体に淡い地（反応範囲が
    /// 見える）に加え、chevron 自体を 1.25 倍に拡大する
    /// （2026-12-09 本人追加指示: チップ 1.02 倍では拡大が
    /// 分からないため、「＜」が少し大きくなるのが視認できる
    /// 倍率にした。チップ円の 1.02 倍は従来どおり維持）
    private var edgeBackButton: some View {
        Button(action: goBack) {
            ZStack {
                Rectangle()
                    .fill(edgeBackHovering
                          ? Color.juiceSurface.opacity(0.55)
                          : Color.clear)
                MSIcon(name: "chevron_left", size: 24)
                    .foregroundStyle(ink)
                    .scaleEffect(edgeBackHovering ? 1.25 : 1.0)
                    .frame(width: 44, height: 44)
                    .background(Color.juiceSurface)
                    .clipShape(Circle())
                    .shadow(color: .black.opacity(0.13), radius: 6, y: 2)
                    .scaleEffect(edgeBackHovering ? 1.02 : 1.0)
            }
            .frame(width: 56)
            .frame(maxHeight: .infinity)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .animation(.easeOut(duration: 0.18), value: edgeBackHovering)
        .onHover { inside in
            edgeBackHovering = inside
            if inside {
                NSCursor.pointingHand.push()
            } else {
                NSCursor.pop()
            }
        }
        .onDisappear {
            if edgeBackHovering {
                edgeBackHovering = false
                NSCursor.pop()
            }
        }
        .keyboardShortcut("[", modifiers: .command)
        .help(L("1つ上の階層へ戻る（⌘[）"))
    }

    /// 階層を1つ上がる（戻るボタン／スワイプ／⌘[ の共通処理）。
    /// 仮想フォルダ表示中はまず仮想フォルダを閉じる
    private var canGoBack: Bool {
        virtual != nil || navStack.count > 1
    }

    private func goBack() {
        navForward = false
        withAnimation(.easeOut(duration: 0.3)) {
            if virtual != nil {
                virtual = nil
            } else if navStack.count > 1 {
                navStack.removeLast()
            }
        }
    }

    private func openVirtual(_ v: VirtualFolder) {
        if v == .recent && recentCache == nil {
            recentCache = computeRecent()
        }
        navForward = true
        withAnimation(.easeOut(duration: 0.3)) {
            virtual = v
        }
    }

    /// 演奏開始の共通受け口: 戻ったときのスクロールアンカー
    /// （演奏した曲のグループ ID）を記録してから RootView へ渡す。
    /// ロード中は二重決定を防ぐため受け付けない（2026-12-09
    /// ロード方式変更）。シートはその場で閉じるが、プレビューは
    /// GroupTile 側の previewHold でロード完了まで保持される
    private func selectSong(_ song: SongItem, groupID: String) {
        guard !playLoad.isLoading else { return }
        playLoad.clearError()
        store.returnAnchorID = groupID
        // ロード保持（previewHold）を先に立ててからシートを
        // 閉じる。逆順だとシート閉じの unpin が先に効いて
        // プレビューが破棄され、ロード中保持で頭から再生し
        // 直しになることがあった（2026-12-11 本人報告）
        onSelect(song, groupID)
        closeChartSheet()
    }

    /// プレイ／リザルトから戻った直後のスクロール復帰。
    /// アンカーは1回だけ使う（通常の画面表示では発火しない）。
    /// セル ID は表示文脈ごとの接頭辞（group:/flat:/grid:）を
    /// 持つため、候補を順に試す（存在しない ID は無視される）
    private func restoreScrollAnchor(_ proxy: ScrollViewProxy) {
        guard let groupID = store.returnAnchorID else { return }
        store.returnAnchorID = nil
        // レイアウト確定後にスクロールする（即時だと対象セルが
        // まだ生成されていないことがある）
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.15) {
            withAnimation(.easeOut(duration: 0.3)) {
                for prefix in ["group:", "flat:", "grid:"] {
                    proxy.scrollTo(prefix + groupID, anchor: .center)
                }
            }
        }
    }

    /// 譜面ファイルの更新日時の新しい順（「最近追加」仮想フォルダ用）
    private func computeRecent() -> [SongItem] {
        let fm = FileManager.default
        func mtime(_ path: String) -> Date {
            let attrs = try? fm.attributesOfItem(atPath: path)
            return attrs?[.modificationDate] as? Date ?? .distantPast
        }
        return store.songs.sorted { mtime($0.id) > mtime($1.id) }
    }

    /// 「最近追加」バッジの対象グループを算出する。
    /// 判定基準（2026-12-09 本人指示で新設。従来の「最近追加」
    /// 一覧は更新日時の新しい順という並び替えのみで、範囲の
    /// 定義は無かった）: 譜面ファイルの更新日時が現在から
    /// 3日以内の譜面を1つでも持つ曲グループを対象とする
    /// （範囲は 2026-12-10 本人指示で 30日→3日に変更）。
    /// 更新日時は computeRecent と同じくファイルの mtime を使う。
    private func refreshRecentGroupIDs() {
        let cutoff = Date().addingTimeInterval(-3 * 24 * 60 * 60)
        let fm = FileManager.default
        var ids = Set<String>()
        for group in makeSongGroups(store.songs) {
            let hit = group.charts.contains { chart in
                let attrs = try? fm.attributesOfItem(atPath: chart.id)
                let mtime = attrs?[.modificationDate] as? Date
                    ?? .distantPast
                return mtime >= cutoff
            }
            if hit { ids.insert(group.id) }
        }
        recentGroupIDs = ids
    }

    /// ライブラリを読み直すときに階層・検索の状態を初期化する
    private func resetNavigation() {
        navStack = [""]
        virtual = nil
        query = ""
        recentCache = nil
        recentGroupIDs = []
    }

    // MARK: - 動作

    private func setup() {
        guard !didSetup else { return }
        didSetup = true
        AppSettings.loadConfig()
        CoreCollections.initialize()
        collections.refresh()
        columns = AppSettings.tileColumns
        autoplayOn = AppSettings.autoplay
        if let root = LibraryStore.resolveRoot() {
            // タイトル画面で先行読み込み済みなら結果をそのまま
            // 使い、階層状態も維持する。ルートが変わったときだけ
            // ナビゲーションを初期化する
            if store.rootPath != root {
                resetNavigation()
            }
            store.loadIfNeeded(root: root)
            // 先行読み込み済みで isLoading が変わらない場合は
            // onChange が発火しないため、ここでも算出する
            if !store.isLoading { refreshRecentGroupIDs() }
        }
        // 開発用: FUEKEY169_UPSCALE_CHART 指定時はその曲の変換を
        // 開始する（SSH 経由の通し確認用）
        UpscaleStore.devConvertIfRequested(store: upscale)
    }

    private func setColumns(_ n: Int) {
        columns = n
        AppSettings.setTileColumns(n)
    }

    private func chooseFolder() {
        let panel = NSOpenPanel()
        panel.canChooseDirectories = true
        panel.canChooseFiles = false
        panel.allowsMultipleSelection = false
        panel.prompt = L("選択")
        if panel.runModal() == .OK, let url = panel.url {
            AppSettings.setLibraryPath(url.path)
            resetNavigation()
            store.load(root: url.path)
        }
    }
}

/// ホバープレビュー音声の再生器（タイルごとに1つ）。
/// 音声と GIF は C 側で同じ同期ウィンドウから生成され、ホバー
/// 開始時に同時に（同じメインアクターターンで）再生を始める。
final class HoverAudioPlayer {
    private var player: AVAudioPlayer?
    private var currentPath: String?

    func play(path: String) {
        // 同じプレビューの再要求（譜面選択シート表示時のピン留め
        // など）ではプレイヤーを作り直さない。以前はここで毎回
        // stop＋再生成していたため、シートを開くたびに再生が
        // 頭からやり直しになっていた（2026-12-08 本人指摘）。
        // 止まっている場合だけ現在位置から再開する
        if let p = player, currentPath == path {
            if !p.isPlaying {
                fuekey169_shell_log(
                    "preview: resume at \(p.currentTime)s")
                p.play()
            }
            return
        }
        fuekey169_shell_log("preview: fresh start")
        stop()
        guard let p = try? AVAudioPlayer(contentsOf: URL(fileURLWithPath: path))
        else { return }
        p.numberOfLoops = -1
        // 音量はマスター音量に連動させ、プレビューは控えめに
        p.volume = Float(AppSettings.masterVolume) / 100.0 * 0.7
        p.prepareToPlay()
        p.play()
        player = p
        currentPath = path
    }

    /// 再生位置とプレイヤーを保ったまま一時停止する（ホバーが
    /// 外れた直後にシートが開くケースで、続きから再開するため）
    func pause() {
        player?.pause()
    }

    func stop() {
        player?.stop()
        player = nil
        currentPath = nil
    }
}

/// ホバープレビューの状態（タイルごとに1つ、@StateObject で保持）。
/// 以前の実装は @State＋Task.detached で、ビュー構造体の複製側に
/// 解決結果を書いていたため、ホバーしても表示へ反映されない
/// ことがあった（2026-12-07 本人報告）。こちらは ObservableObject
/// として保持し、解決は専用の直列キュー（PreviewResolveQueue）で
/// 行い、結果はメインスレッドで @Published へ反映する。
final class HoverPreviewModel: ObservableObject {
    @Published var gifPath: String?
    @Published private(set) var hovering = false
    /// プレビュー（音声／GIF）の解決・生成が進行中か。
    /// 以前はタイル左下の「生成中」アイコンの条件に使っていたが、
    /// 通常ホバーでも一瞬 true になりチップが点滅するため、
    /// アイコン条件からは外した（2026-12-08）。状態自体は
    /// 切り分け用に保持する
    @Published private(set) var resolving = false
    private var pendingResolutions = 0
    private var audioPath: String?
    private var audioRequested = false
    private var gifRequested = false
    /// ポインタが実際にタイルの上にあるか
    private var pointerInside = false
    /// 譜面選択シート表示中の固定（シートが開くとホバーが外れて
    /// プレビューが止まるため、シート表示中はこちらで保持する）
    private var pinned = false
    /// 破棄の猶予期間中も GIF を表示し続けるための保持。
    /// unpin／stopAll がロード保持（previewHold）の反映より
    /// 先に届く順序でも、猶予内に pin が割り込めば音声は
    /// 現在位置から再開し、GIF も頭出しにならない
    /// （2026-12-11 本人報告「譜面を決定した時 preview が
    /// 最初から流れてしまう」への対応）
    private var graceHold = false
    private let audio = HoverAudioPlayer()
    /// 曲名ロゴのフォールバックに使う曲メタデータ（曲タイルが
    /// setHover で渡す。フォルダタイルはパスだけなので nil の
    /// ままで、その場合はロゴ解決をしない）
    private var logoSong: SongItem?

    private func refreshHovering() {
        hovering = pointerInside || pinned || graceHold
    }

    /// ホバー解除時の破棄を遅らせる世代カウンタ。シート表示の
    /// ピン留めや再ホバーが割り込んだら予約済みの破棄を取り消す
    private var stopGeneration = 0

    func setHover(_ inside: Bool, chartPath: String,
                  song: SongItem? = nil) {
        if let song { logoSong = song }
        pointerInside = inside
        if inside {
            stopGeneration += 1   // 予約済みの破棄を取り消す
            graceHold = false
            refreshHovering()
            startPreview(chartPath: chartPath)
        } else {
            refreshHovering()
            if !pinned {
                pauseAndScheduleStop()
            }
        }
    }

    /// ホバーが外れたら即破棄せず、一時停止して少し待つ。シート
    /// を開く操作では onHover(false) がピン留めより先に届くこと
    /// があり、即破棄すると再生位置が失われて頭出しに戻って
    /// しまう（2026-12-08 本人指摘）。猶予内にピン留め／再ホバー
    /// が来れば現在位置から再開し、来なければ従来どおり止める
    private func pauseAndScheduleStop() {
        audio.pause()
        graceHold = true
        refreshHovering()
        stopGeneration += 1
        let gen = stopGeneration
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.6) {
            [weak self] in
            guard let self, self.stopGeneration == gen,
                  !self.pointerInside, !self.pinned else { return }
            self.graceHold = false
            self.refreshHovering()
            self.audio.stop()
        }
    }

    private func startPreview(chartPath: String) {
        // 音声と GIF は独立に解決する。以前は GIF→音声の順に
        // 直列で解決していたため、GIF 生成が重い曲（動画 BGA の
        // デコード）や、素材欠落で生成できない曲では、音声の
        // 開始が GIF の試行が終わるまでブロックされ、「ホバー
        // しても preview が流れない」状態になっていた
        // （2026-12-07 本人報告）。音声を先に解決して即再生し、
        // GIF は用意でき次第差し替える
        if let audioPath {
            audio.play(path: audioPath)
        } else if !audioRequested {
            audioRequested = true
            beginResolution()
            PreviewResolveQueue.shared.async { [weak self] in
                let aud = CoreCollections.previewAudio(
                    chartPath: chartPath)
                DispatchQueue.main.async { [weak self] in
                    guard let self else { return }
                    self.audioPath = aud
                    // 猶予保持（graceHold）だけでは再生を始め
                    // ない: ロック／解除直後に解決が終わっても
                    // 鳴り出さないようにする
                    if self.pointerInside || self.pinned, let aud {
                        self.audio.play(path: aud)
                    }
                    self.endResolution()
                }
            }
        }
        if gifPath == nil && !gifRequested {
            gifRequested = true
            beginResolution()
            PreviewResolveQueue.shared.async { [weak self] in
                var gif = CoreCollections.previewGIF(
                    chartPath: chartPath)
                if gif == nil, let self, let song = self.logoSong,
                   song.id == chartPath {
                    // BGA 素材が無い曲は曲名ロゴ GIF にフォール
                    // バックする。音声プレビューが解決できている
                    // 場合は従来どおり並行して流れ、GIF は自前の
                    // 約2.9秒ループで独立に回る。音声が無い場合は
                    // GIF だけがホバー中ループする
                    gif = CoreLogo.gif(song: song)
                }
                DispatchQueue.main.async { [weak self] in
                    guard let self else { return }
                    self.gifPath = gif
                    self.endResolution()
                }
            }
        }
    }

    private func beginResolution() {
        pendingResolutions += 1
        resolving = true
    }

    private func endResolution() {
        pendingResolutions = max(0, pendingResolutions - 1)
        if pendingResolutions == 0 {
            resolving = false
        }
    }

    /// 譜面選択シートが開いたらプレビューを固定する: シート表示で
    /// ホバーが外れても GIF＋音声はループし続ける（2026-12-07
    /// 本人指示）。シートを閉じたら通常のホバー挙動に戻る
    func pin(chartPath: String) {
        stopGeneration += 1   // ホバー解除で予約された破棄を取り消す
        pinned = true
        graceHold = false
        refreshHovering()
        // startPreview → audio.play は同一パスなら再生成せず、
        // 一時停止中なら現在位置から再開する（頭出しにならない）
        startPreview(chartPath: chartPath)
    }

    func unpin() {
        pinned = false
        refreshHovering()
        if !pointerInside {
            // 即破棄せず一時停止＋猶予付き破棄にする。譜面決定
            // 時はシートを閉じる unpin とロード保持の pin が
            // ほぼ同時に届くため、先に unpin が効いても猶予内
            // の pin で現在位置から再開できる（2026-12-11
            // 本人報告への対応）。決定でない通常のシート閉じ
            // では一時停止で即無音になり、猶予後に破棄される
            // ため、聞こえ方は従来どおり
            pauseAndScheduleStop()
        }
    }

    func stopAll() {
        pointerInside = false
        pinned = false
        pendingResolutions = 0
        resolving = false
        // ロック／タイル消滅でも即破棄せず、一時停止＋猶予
        // 付き破棄にする（無音化は一時停止で即時。猶予内に
        // pin／再ホバーが来れば現在位置から再開する）
        pauseAndScheduleStop()
    }
}

/// 生成中ステータス帯（2026-12-08 本人決定「案下」: 画面下端に
/// 固定、スクロールに追従しない）。高さ 38pt の細い帯で、地は
/// juiceSurface、上のヘアライン1本だけ。左は進捗リング＋ラベル＋
/// 件数、右は細いプログレスバー＋パーセント。文字は muted/faint
/// 系、アクセントは進捗部だけに使う（モック gen-status 準拠）
struct GenerationStatusBar: View {
    let label: String
    let done: Int
    let total: Int

    private var fraction: Double {
        total > 0 ? Double(done) / Double(total) : 0
    }

    var body: some View {
        HStack(spacing: 10) {
            ZStack {
                Circle()
                    .stroke(Color.juiceHairlineStrong, lineWidth: 2)
                Circle()
                    .trim(from: 0, to: max(fraction, 0.02))
                    .stroke(Color.juiceAccent,
                            style: StrokeStyle(lineWidth: 2,
                                               lineCap: .round))
                    .rotationEffect(.degrees(-90))
            }
            .frame(width: 16, height: 16)
            Text(label)
                .font(.system(size: 13))
                .foregroundStyle(Color.juiceMuted)
            Text("\(done) / \(total)")
                .font(.system(size: 13, design: .monospaced))
                .foregroundStyle(Color.juiceMuted)
            Spacer(minLength: 0)
            HStack(spacing: 8) {
                ZStack(alignment: .leading) {
                    RoundedRectangle(cornerRadius: 2)
                        .fill(Color.juiceHairlineStrong)
                        .frame(width: 150, height: 4)
                    RoundedRectangle(cornerRadius: 2)
                        .fill(Color.juiceAccent)
                        .frame(width: 150 * fraction, height: 4)
                }
                Text("\(Int((fraction * 100).rounded()))%")
                    .font(.system(size: 12, design: .monospaced))
                    .foregroundStyle(Color.juiceFaint)
            }
        }
        .padding(.horizontal, 56)
        .frame(height: 38)
        .background(Color.juiceSurface)
        .overlay(alignment: .top) {
            Rectangle()
                .fill(Color.juiceHairline)
                .frame(height: 1)
        }
    }
}

/// 曲ロードの進捗帯（2026-12-09 ロード方式変更）。GenerationStatusBar
/// と同じ意匠（38pt・地 juiceSurface・リング＋ラベル・右に細い
/// バー＋%）で、左に曲名と工程名、工程内件数（数値が取れる工程
/// のみ）、右端にキャンセルのヒントを出す。割合は C 側で工程を
/// またいで推定した全体進捗を使う
struct ChartLoadStatusBar: View {
    let stage: String
    let fraction: Double
    let done: Int
    let total: Int
    var songTitle: String = ""

    var body: some View {
        HStack(spacing: 10) {
            ZStack {
                Circle()
                    .stroke(Color.juiceHairlineStrong, lineWidth: 2)
                Circle()
                    .trim(from: 0, to: max(fraction, 0.02))
                    .stroke(Color.juiceAccent,
                            style: StrokeStyle(lineWidth: 2,
                                               lineCap: .round))
                    .rotationEffect(.degrees(-90))
            }
            .frame(width: 16, height: 16)
            if !songTitle.isEmpty {
                Text(songTitle)
                    .font(.system(size: 13, weight: .semibold))
                    .foregroundStyle(Color.juiceInk)
                    .lineLimit(1)
            }
            Text(L(stage.isEmpty ? "読み込み中" : stage))
                .font(.system(size: 13))
                .foregroundStyle(Color.juiceMuted)
                .lineLimit(1)
            if total > 0 {
                Text("\(done) / \(total)")
                    .font(.system(size: 13, design: .monospaced))
                    .foregroundStyle(Color.juiceMuted)
            }
            Spacer(minLength: 0)
            Text(L("Esc でキャンセル"))
                .font(.system(size: 12))
                .foregroundStyle(Color.juiceFaint)
            HStack(spacing: 8) {
                ZStack(alignment: .leading) {
                    RoundedRectangle(cornerRadius: 2)
                        .fill(Color.juiceHairlineStrong)
                        .frame(width: 150, height: 4)
                    RoundedRectangle(cornerRadius: 2)
                        .fill(Color.juiceAccent)
                        .frame(width: 150 * fraction, height: 4)
                }
                Text("\(Int((fraction * 100).rounded()))%")
                    .font(.system(size: 12, design: .monospaced))
                    .foregroundStyle(Color.juiceFaint)
            }
        }
        .padding(.horizontal, 56)
        .frame(height: 38)
        .background(Color.juiceSurface)
        .overlay(alignment: .top) {
            Rectangle()
                .fill(Color.juiceHairline)
                .frame(height: 1)
        }
    }
}

/// ロード失敗の通知帯（ChartLoadStatusBar と同じ高さ・地）。
/// 選曲画面に留まったまま理由を示し、閉じるボタンで消す
struct LoadErrorBar: View {
    let message: String
    var onClose: () -> Void = {}

    var body: some View {
        HStack(spacing: 10) {
            MSIcon(name: "error", size: 16)
                .foregroundStyle(Color.juiceDanger)
            Text(Lf("読み込めませんでした: %@", message))
                .font(.system(size: 13))
                .foregroundStyle(Color.juiceDanger)
                .lineLimit(1)
            Spacer(minLength: 0)
            Button(action: onClose) {
                MSIcon(name: "close", size: 15)
                    .foregroundStyle(Color.juiceMuted)
                    .padding(4)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .help(L("閉じる"))
        }
        .padding(.horizontal, 56)
        .frame(height: 38)
        .background(Color.juiceSurface)
        .overlay(alignment: .top) {
            Rectangle()
                .fill(Color.juiceHairline)
                .frame(height: 1)
        }
    }
}

/// 生成中を示す小さな回転アイコン（sync グリフを回す。
/// アイコン化に伴い従来の自作リングから置き換えた）
struct GeneratingRing: View {
    var size: CGFloat = 13
    @State private var spinning = false

    var body: some View {
        MSIcon(name: "sync", size: size)
            .rotationEffect(.degrees(spinning ? 360 : 0))
            .onAppear {
                withAnimation(.linear(duration: 1.0)
                    .repeatForever(autoreverses: false)) {
                    spinning = true
                }
            }
    }
}

/// 曲タイル（1曲＝1タイル）。サムネイル（16:9）＋右下の演奏時間
/// バッジ、下にタイトル／アーティスト／スペック、右端に ⋯ メニュー。
/// 複数譜面がある曲はタップで譜面選択シートを開く。
/// ホバーすると BGA の GIF（15fps ループ）とプレビュー音声が
/// 同じ区間で同時にループ再生される（生成できない曲は静止画のみ）。
struct GroupTile: View {
    let group: SongGroup
    @ObservedObject var collections: CollectionsStore
    @ObservedObject var upscale: UpscaleStore
    var folderLabel: String? = nil
    /// 「最近追加」バッジ（サムネイル左上）の表示有無。
    /// 判定は LibraryView.refreshRecentGroupIDs が担う
    var isRecent: Bool = false
    var onSelect: (SongItem) -> Void = { _ in }
    /// このグループの譜面選択シートが開いているか（提示は
    /// LibraryView 側のカスタムモーダルが担う）
    var chartSheetOpen: Bool = false
    /// このグループの曲がロード中か。ロード中はシートを閉じて
    /// もプレビューを保持し、選曲画面で流れ続けさせる
    /// （2026-12-09 ロード方式変更）
    var previewHold: Bool = false
    /// 他グループの曲がロード中はホバープレビューを開始しない
    /// ためのロック。ロード中はポインタを他のタイルへ動かして
    /// も、決定した譜面のプレビューが切り替わらないようにする
    /// （2026-12-09 本人指示）。保持対象のタイル自身には渡らない
    var previewLocked: Bool = false
    /// ポインタが実際にタイル上にあるか（ロック中も素の状態を
    /// 覚えておき、ロック解除時に通常のホバー挙動へ戻す）
    @State private var pointerInside = false
    /// タップで譜面選択シートの表示を LibraryView へ依頼する
    var onShowCharts: ((SongGroup) -> Void)? = nil
    /// 譜面選択シートの開閉通知（LibraryView 側のスワイプ戻り
    /// ガード用）
    var onSheetChange: ((Bool) -> Void)? = nil

    @StateObject private var preview = HoverPreviewModel()
    /// 一括生成／自動変換の処理中集合（生成中アイコン用）
    @ObservedObject private var previewGen = PreviewGenStore.shared
    @ObservedObject private var videoConvert = VideoConvertStore.shared

    private var song: SongItem { group.representative }

    /// この曲のプレビュー／GIF／動画変換が処理中か（サムネイル
    /// 左下の「生成中」アイコンの表示条件）。一括生成と自動変換の
    /// 各ストアの処理中集合だけを見る。
    /// ホバープレビューの解決中フラグ（HoverPreviewModel.resolving）
    /// は条件に入れない: 通常のホバーでも音声／GIFの解決が一瞬
    /// 走るため、チップがホバーのたびに点滅して見えた
    /// （2026-12-08 本人指摘）。ホバー起因の解決・生成では
    /// チップを出さず、本物の生成作業（一括／自動）だけを示す
    private var isGenerating: Bool {
        let ids = group.charts.map { $0.id }
        return ids.contains { previewGen.activeChartIDs.contains($0) }
            || ids.contains { videoConvert.activeChartIDs.contains($0) }
    }

    /// サムネイル左下の「生成中」チップ（演奏時間バッジと同じ
    /// 黒地チップの作法で、回転リング＋文言）
    private var generatingChip: some View {
        HStack(spacing: 5) {
            GeneratingRing()
            Text(L("生成中"))
                .font(.system(size: 11, weight: .semibold))
                .foregroundStyle(.white)
        }
        .padding(.horizontal, 7)
        .padding(.vertical, 3)
        .background(Color.black.opacity(0.65))
        .clipShape(RoundedRectangle(cornerRadius: 5))
    }

    /// サムネイル/GIF のステージ: 外形（16:9）はこの入れ物だけで
    /// 決め、中身（静止画サムネイル／GIF）は全面に広げてサイズ
    /// 交渉へ一切関与させない。ホバーで GIF に差し替わっても
    /// タイルの寸法は変わらず、グリッドの他の要素は動かない
    /// （2026-12-07 本人指摘「他の要素がガタガタ動く」への対応）
    private var thumbnailStage: some View {
        ZStack {
            Color.juiceSurfaceAlt
            if preview.hovering, let gif = preview.gifPath {
                AnimatedGIFView(path: gif)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            } else {
                LocalThumbnail(path: song.thumbnailPath)
            }
        }
        .frame(maxWidth: .infinity)
        .aspectRatio(16.0 / 9.0, contentMode: .fit)
        .clipped()
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 9) {
            ZStack(alignment: .bottomTrailing) {
                thumbnailStage
                // 左下のバッジ列: 生成中チップ（処理中のみ）と
                // アップスケール状態バッジを横に並べる
                HStack(spacing: 6) {
                    if isGenerating {
                        generatingChip
                    }
                    if let pct = upscale.progress[song.id] {
                        badge(text: Lf("変換中 %d%%", Int32(pct * 100)))
                    } else if upscale.isConverted(song.id) {
                        badge(text: "×\(upscale.effectiveScale)",
                              glyph: "auto_fix_high")
                    }
                }
                .frame(maxWidth: .infinity, maxHeight: .infinity,
                       alignment: .bottomLeading)
                .padding(8)
                // 左上の「最近追加」バッジ（2026-12-09 本人指示）:
                // 左下の生成中チップ／アップスケールバッジ、右下の
                // 演奏時間バッジと衝突しない位置に置く。見た目は
                // 提案の案2（auto_awesome のキラキラ、塗り）を
                // 色反転で採用（2026-12-09 本人決定）: 明色の地
                // （juiceChipPaper）に濃色のグリフ（juiceOnAccent）
                if isRecent {
                    MSIcon(name: "auto_awesome", size: 13, filled: true)
                        .foregroundStyle(Color.juiceOnAccent)
                        .frame(width: 22, height: 22)
                        .background(Color.juiceChipPaper)
                        .clipShape(Circle())
                        .frame(maxWidth: .infinity, maxHeight: .infinity,
                               alignment: .topLeading)
                        .padding(8)
                        .help(L("最近追加"))
                }
                Text(song.durationText)
                    .font(.system(size: 11, weight: .semibold, design: .monospaced))
                    .foregroundStyle(.white)
                    .padding(.horizontal, 7)
                    .padding(.vertical, 3)
                    .background(Color.black.opacity(0.65))
                    .clipShape(RoundedRectangle(cornerRadius: 5))
                    .padding(8)
            }
            .clipShape(RoundedRectangle(cornerRadius: 14))
            .onHover { inside in
                pointerInside = inside
                // ロード中はポインタの反応をプレビューに関して
                // 止める: 他タイルへ動かしても決定曲のプレビュー
                // が切り替わらない（2026-12-09 本人指示）
                if !previewLocked {
                    preview.setHover(inside, chartPath: song.id,
                                     song: song)
                }
            }

            HStack(alignment: .top, spacing: 8) {
                VStack(alignment: .leading, spacing: 2) {
                    Text(group.title)
                        .font(.system(size: 16, weight: .bold))
                        .foregroundStyle(Color.juiceInk)
                        .lineLimit(1)
                    Text(group.artist)
                        .font(.system(size: 13))
                        .foregroundStyle(Color.juiceMuted)
                        .lineLimit(1)
                    if let folderLabel {
                        Text(folderLabel)
                            .font(.system(size: 11, weight: .semibold))
                            .foregroundStyle(Color.juiceAccentText)
                            .lineLimit(1)
                    }
                    Text(specText)
                        .font(.system(size: 11, weight: .regular, design: .monospaced))
                        .foregroundStyle(Color.juiceFaint)
                        .lineLimit(1)
                        .padding(.top, 2)
                }
                Spacer(minLength: 0)
                SongMenuView(song: song, collections: collections,
                             upscale: upscale)
            }
        }
        .contentShape(Rectangle())
        .onTapGesture {
            // 譜面数によらず常に譜面選択シートを開く（2026-12-07 本人指示で統一）
            onShowCharts?(group)
        }
        .onChange(of: chartSheetOpen) { presented in
            // シート表示中もプレビュー（GIF＋音声）をループさせる。
            // シートを閉じたら通常のホバー挙動へ戻す。ただし
            // ロード中（previewHold）は閉じても保持する。
            // ロード中に他曲のシートを開いた場合は、決定曲の
            // 保持を優先して pin しない（ロック解除時に
            // onChange(of: previewLocked) 側で pin する）
            if presented {
                if !previewLocked {
                    preview.pin(chartPath: song.id)
                }
            } else if !previewHold {
                preview.unpin()
            }
            onSheetChange?(presented)
        }
        .onChange(of: previewHold) { hold in
            // ロード開始で保持に入り、ロード終了（成功・失敗・
            // キャンセル）で通常のホバー挙動へ戻す。シート表示中
            // はシート側の pin が正なので触らない
            if chartSheetOpen { return }
            if hold {
                preview.pin(chartPath: song.id)
            } else {
                preview.unpin()
            }
        }
        .onChange(of: previewLocked) { locked in
            if locked {
                // ロード開始の時点でこのタイルのプレビューが
                // 残っていたら止める（決定曲の保持を優先する）
                preview.stopAll()
            } else if chartSheetOpen {
                // ロード中に開いたシートは pin を見送っている
                // ので、解除時にシート側の保持へ移す
                preview.pin(chartPath: song.id)
            } else if pointerInside {
                // ロード終了後、ポインタがまだタイル上にあれば
                // 通常のホバー挙動へ復帰する（終了で isLoading
                // が落ちる全経路＝成功・失敗・キャンセル共通）
                preview.setHover(true, chartPath: song.id, song: song)
            }
        }
        .onAppear { upscale.refresh(chartPath: song.id) }
        .onDisappear {
            preview.stopAll()
        }
    }

    private func badge(text: String, glyph: String? = nil) -> some View {
        HStack(spacing: 4) {
            if let glyph {
                MSIcon(name: glyph, size: 12)
            }
            Text(text)
                .font(.system(size: 11, weight: .semibold,
                              design: .monospaced))
        }
        .foregroundStyle(Color.juiceOnAccent)
        .padding(.horizontal, 7)
        .padding(.vertical, 3)
        .background(Color.juiceAccent.opacity(0.9))
        .clipShape(RoundedRectangle(cornerRadius: 5))
    }

    private var specText: String {
        var parts = [song.keyLabel, song.difficultyLabel]
        if song.playlevel >= 0 { parts.append("Lv\(song.playlevel)") }
        if song.bpm > 0 { parts.append("BPM \(Int(song.bpm.rounded()))") }
        if song.totalNotes > 0 { parts.append("\(song.totalNotes) notes") }
        if group.charts.count > 1 {
            parts.append(Lf("%d譜面", Int32(group.charts.count)))
        }
        if let best = CoreScores.best(path: song.id) {
            parts.append(best.shortText)
        }
        return parts.joined(separator: " · ")
    }
}

/// 譜面選択シート: 1曲の全譜面を、キーモード／難易度名／レベル／
/// ノーツ数／演奏時間／ベストスコア付きで並べ、タップで演奏開始。
struct ChartSelectSheet: View {
    let group: SongGroup
    @ObservedObject var collections: CollectionsStore
    @ObservedObject var upscale: UpscaleStore
    var onSelect: (SongItem) -> Void
    /// 閉じる操作（提示は LibraryView のカスタムモーダルが担う
    /// ため、dismiss ではなくコールバックで受ける）
    var onClose: () -> Void = {}

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            VStack(alignment: .leading, spacing: 3) {
                Text(group.title)
                    .font(.system(size: 22, weight: .bold))
                    .foregroundStyle(Color.juiceInk)
                    .lineLimit(1)
                Text(group.artist)
                    .font(.system(size: 14))
                    .foregroundStyle(Color.juiceMuted)
                    .lineLimit(1)
                Text(L("譜面を選んでください"))
                    .font(.system(size: 12, weight: .semibold,
                                  design: .monospaced))
                    .foregroundStyle(Color.juiceAccentText)
                    .padding(.top, 4)
            }
            .padding(.horizontal, 24)
            .padding(.top, 22)
            .padding(.bottom, 12)

            Divider()

            // 全譜面を表示してセンタリング（2026-12-07 本人指示）:
            // シートは内容に合わせて大きくなり、内部スクロールは
            // しない。ただし譜面数が極端に多い曲（11以上）だけは
            // 画面に収まらなくなるため、高さ上限＋スクロールで
            // 破綻を回避する（例外扱い）
            if group.charts.count <= 10 {
                chartRows
            } else {
                ScrollView { chartRows }
                    .frame(height: 620)
            }
            HStack {
                Spacer()
                // Esc は LibraryView 側の監視が一元的に扱う
                // （二重に閉じないよう、ここに cancelAction は付けない）
                Button(action: { onClose() }) {
                    HStack(spacing: 5) {
                        MSIcon(name: "close", size: 15)
                        Text(L("閉じる"))
                    }
                }
            }
            .padding(16)
        }
        .frame(width: 560)
        .background(Color.juiceBackground)
    }

    /// 譜面行の一覧（シート本体: 原則スクロールなしで
    /// 全譜面を並べる）
    private var chartRows: some View {
        VStack(spacing: 0) {
            ForEach(group.charts) { chart in
                HStack(spacing: 12) {
                    Button(action: {
                        collections.toggleFavorite(chart.id)
                    }) {
                        MSIcon(name: "star", size: 18,
                               filled: collections.favorites
                                   .contains(chart.id))
                            .foregroundStyle(collections.favorites
                                .contains(chart.id)
                                ? Color.juiceAccent
                                : Color.juiceFaint)
                    }
                    .buttonStyle(.plain)
                    VStack(alignment: .leading, spacing: 2) {
                        Text("\(chart.keyLabel)  \(chart.difficultyLabel)")
                            .font(.system(size: 15, weight: .bold))
                            .foregroundStyle(Color.juiceInk)
                        Text(chartSpec(chart))
                            .font(.system(size: 12,
                                          design: .monospaced))
                            .foregroundStyle(Color.juiceMuted)
                    }
                    Spacer()
                    MSIcon(name: "play_arrow", size: 18)
                        .foregroundStyle(Color.juiceAccentText)
                }
                .padding(.horizontal, 24)
                .padding(.vertical, 11)
                .contentShape(Rectangle())
                .juiceHoverRow()
                .onTapGesture {
                    // シートを閉じるのは selectSong 側（ロード
                    // 保持を立ててから閉じる順序を守るため、
                    // ここでは閉じない）
                    onSelect(chart)
                }
                Divider().padding(.leading, 24)
            }
        }
    }

    private func chartSpec(_ chart: SongItem) -> String {
        var parts: [String] = []
        if chart.playlevel >= 0 { parts.append("Lv\(chart.playlevel)") }
        if chart.bpm > 0 { parts.append("BPM \(Int(chart.bpm.rounded()))") }
        if chart.totalNotes > 0 { parts.append("\(chart.totalNotes) notes") }
        parts.append(chart.durationText)
        if let best = CoreScores.best(path: chart.id) {
            parts.append(best.shortText)
        }
        // 統合グループでは、どのフォルダ由来の譜面かを行ごとに
        // 示す（同名フォルダの末尾要素で区別する）
        if group.spansMultipleFolders {
            parts.append(chart.folder.isEmpty
                ? L("ルート")
                : (chart.folder as NSString).lastPathComponent)
        }
        return parts.joined(separator: " · ")
    }
}

/// ⋯ メニュー: お気に入りのトグルと、プレイリストへの追加、
/// BGA アップスケール。タイルと譜面選択シートで共有する。
struct SongMenuView: View {
    let song: SongItem
    @ObservedObject var collections: CollectionsStore
    @ObservedObject var upscale: UpscaleStore

    var body: some View {
        Menu {
            Button(action: { collections.toggleFavorite(song.id) }) {
                Label(collections.favorites.contains(song.id)
                        ? L("お気に入りから外す") : L("お気に入りに追加"),
                      systemImage: collections.favorites.contains(song.id)
                        ? "star.fill" : "star")
            }
            Menu(L("プレイリストへ追加")) {
                ForEach(collections.playlists, id: \.self) { name in
                    Button(name) {
                        collections.addToPlaylist(name, path: song.id)
                    }
                }
                if !collections.playlists.isEmpty {
                    Divider()
                }
                Button(L("新規プレイリスト…")) {
                    _ = collections.createPlaylist(with: song.id)
                }
            }
            Divider()
            upscaleMenuItem
        } label: {
            MSIcon(name: "more_horiz", size: 19)
                .foregroundStyle(Color.juiceMuted)
                .padding(.horizontal, 8)
                .padding(.vertical, 3)
                .contentShape(Rectangle())
                .juiceHover(cornerRadius: 999)
        }
        .menuStyle(.borderlessButton)
        .menuIndicator(.hidden)
        .fixedSize()
    }

    @ViewBuilder
    private var upscaleMenuItem: some View {
        if upscale.isConverted(song.id) {
            Button(action: {}) {
                Label(L("BGAアップスケール済み"), systemImage: "checkmark.circle")
            }
            .disabled(true)
        } else if let pct = upscale.progress[song.id] {
            Button(action: {}) {
                Label(Lf("変換中… %d%%", Int32(pct * 100)),
                      systemImage: "arrow.triangle.2.circlepath")
            }
            .disabled(true)
        } else if upscale.settingsScale == 0 {
            Button(action: {}) {
                Label(L("BGAをアップスケール（設定でOFF）"),
                      systemImage: "wand.and.stars")
            }
            .disabled(true)
        } else if !UpscaleTools.isAvailable {
            Button(action: {}) {
                Label(L("変換ツールが見つかりません"),
                      systemImage: "exclamationmark.triangle")
            }
            .disabled(true)
        } else if upscale.failures[song.id] != nil {
            Button(action: { upscale.convert(chartPath: song.id) }) {
                Label(L("変換に失敗しました（再試行）"),
                      systemImage: "wand.and.stars")
            }
        } else {
            Button(action: { upscale.convert(chartPath: song.id) }) {
                Label(Lf("BGAをアップスケール（×%d）",
                         Int32(upscale.effectiveScale)),
                      systemImage: "wand.and.stars")
            }
        }
    }
}

/// フォルダタイル。曲タイルと同じ意匠（16:9 サムネイル＋下段テキスト）
/// で、代表サムネイル（配下の最初の曲の BGA 静止画）の右下ではなく
/// 左下にフォルダバッジ（folder グリフのみ）を置き、配下の
/// 譜面数を併記する。
struct FolderTile: View {
    let group: GroupItem
    let thumbnailPath: String?
    /// ホバープレビュー用に代表曲（配下の最初の譜面）のパス。
    /// フォルダタイルでも曲タイルと同じプレビューが出るように
    var previewChartPath: String? = nil
    /// 曲がロード中はホバープレビューを開始しないためのロック
    /// （GroupTile の previewLocked と同じ。2026-12-09 本人指示）
    var previewLocked: Bool = false
    /// ポインタが実際にタイル上にあるか（ロック解除時の復帰用）
    @State private var pointerInside = false

    @StateObject private var preview = HoverPreviewModel()

    /// GroupTile と同じ固定寸法のステージ（寸法の決め方はそちら
    /// のコメント参照）
    private var thumbnailStage: some View {
        ZStack {
            Color.juiceSurfaceAlt
            if preview.hovering, let gif = preview.gifPath {
                AnimatedGIFView(path: gif)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            } else {
                LocalThumbnail(path: thumbnailPath)
            }
        }
        .frame(maxWidth: .infinity)
        .aspectRatio(16.0 / 9.0, contentMode: .fit)
        .clipped()
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 9) {
            ZStack(alignment: .bottomLeading) {
                thumbnailStage
                // フォルダバッジは folder グリフのみ（2026-12-09
                // 本人指示で「FOLDER」文字を撤廃）。地・位置は従来
                // どおりで、文字が無くなった分パディングを詰め、
                // 代替としてツールチップを付ける（最近追加バッジ
                // と同じ作法）
                MSIcon(name: "folder", size: 14)
                    .foregroundStyle(Color.juiceOnAccent)
                    .padding(.horizontal, 5)
                    .padding(.vertical, 4)
                    .background(Color.juiceAccent.opacity(0.9))
                    .clipShape(RoundedRectangle(cornerRadius: 5))
                    .padding(8)
                    .help(L("フォルダ"))
            }
            .clipShape(RoundedRectangle(cornerRadius: 14))
            .onHover { inside in
                pointerInside = inside
                // ロード中はプレビューに関してポインタに反応
                // しない（GroupTile と同じ。2026-12-09 本人指示）
                if !previewLocked, let previewChartPath {
                    preview.setHover(inside, chartPath: previewChartPath)
                }
            }
            .onChange(of: previewLocked) { locked in
                if locked {
                    preview.stopAll()
                } else if pointerInside, let previewChartPath {
                    preview.setHover(true, chartPath: previewChartPath)
                }
            }
            .onDisappear { preview.stopAll() }

            VStack(alignment: .leading, spacing: 2) {
                Text(group.name)
                    .font(.system(size: 16, weight: .bold))
                    .foregroundStyle(Color.juiceInk)
                    .lineLimit(1)
                Text(countText)
                    .font(.system(size: 11, weight: .regular,
                                  design: .monospaced))
                    .foregroundStyle(Color.juiceFaint)
                    .lineLimit(1)
                    .padding(.top, 2)
            }
        }
    }

    private var countText: String {
        var parts = ["\(group.totalCharts) charts"]
        if group.subfolderCount > 0 {
            parts.append("\(group.subfolderCount) folders")
        }
        return parts.joined(separator: " · ")
    }
}

/// ローカルファイルのサムネイルを非同期に読み込むビュー。
struct LocalThumbnail: View {
    let path: String?
    @State private var image: NSImage?

    /// デコード済みサムネイルの共有キャッシュ（2026-12-10
    /// 最適化）。タイルはスクロールで生成／破棄を繰り返すため、
    /// キャッシュが無いと表示のたびにファイルを読み直して
    /// NSImage を作り直していた。上限付きで、メモリが逼迫すれば
    /// NSCache が自動で追い出す。サムネイルのキャッシュファイルは
    /// 生成後に書き換わらない（write-once）前提
    private static let decodedCache: NSCache<NSString, NSImage> = {
        let c = NSCache<NSString, NSImage>()
        c.countLimit = 256
        c.totalCostLimit = 64 * 1024 * 1024
        return c
    }()

    var body: some View {
        ZStack {
            Color.juiceSurfaceAlt
            if let image {
                Image(nsImage: image)
                    .resizable()
                    .scaledToFill()
            }
        }
        .frame(maxWidth: .infinity)
        .aspectRatio(16.0 / 9.0, contentMode: .fit)
        .clipped()
        .task(id: path) {
            guard let path else { return }
            if let hit = Self.decodedCache.object(
                forKey: path as NSString) {
                image = hit
                return
            }
            // Data 経由で読み込む（NSImage は Sendable でないため）
            let data = await Task.detached(priority: .utility) {
                FileManager.default.contents(atPath: path)
            }.value
            if let data, let img = NSImage(data: data) {
                // デコード後ビットマップの概算バイト数をコストに
                let cost = img.representations.first.map {
                    $0.pixelsWide * $0.pixelsHigh * 4
                } ?? data.count
                Self.decodedCache.setObject(
                    img, forKey: path as NSString, cost: cost)
                image = img
            }
        }
    }
}

/// アニメーション GIF を再生するビュー（ホバープレビュー用）。
/// NSImageView は animates=true で GIF のフレームを再生する。
struct AnimatedGIFView: NSViewRepresentable {
    let path: String

    func makeCoordinator() -> Coordinator { Coordinator() }

    /// 画像の固有サイズ（ポイント寸法）をレイアウトへ一切主張
    /// させず、親（16:9 ステージ）の提案寸法をそのまま返す。
    /// 固有サイズを返す既定動作では、GIF のポイント寸法が
    /// ステージより大きいとステージ自体が画像サイズまで広がって
    /// しまう（2026-12-09 本人報告「モノクロのサムネをホバー
    /// するとかなり大きく表示される」）。実測: BGA プレビュー
    /// GIF は 320x180pt でステージ提案幅 430pt 内に収まるため
    /// 430x242 に全面表示されるが、曲名ロゴ GIF は 480x270pt が
    /// 提案幅を超え、ステージが 480x270 に膨らんでいた。寸法の
    /// 違う GIF でもホバー表示が一致するよう、ここで寸法決定を
    /// ステージ側だけに一本化する
    func sizeThatFits(_ proposal: ProposedViewSize,
                      nsView: NSImageView,
                      context: Context) -> CGSize? {
        proposal.replacingUnspecifiedDimensions(
            by: CGSize(width: 160, height: 90))
    }

    func makeNSView(context: Context) -> NSImageView {
        let view = NSImageView()
        view.animates = true
        view.imageScaling = .scaleAxesIndependently
        return view
    }

    func updateNSView(_ view: NSImageView, context: Context) {
        if context.coordinator.path != path {
            context.coordinator.path = path
            view.image = NSImage(contentsOfFile: path)
            view.animates = true
        }
    }

    final class Coordinator {
        var path: String?
    }
}

#Preview {
    LibraryView(store: LibraryStore())
        .frame(width: 1280, height: 720)
}
