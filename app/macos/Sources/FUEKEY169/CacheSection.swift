import AppKit
import SwiftUI

/// キャッシュ節（設定画面の一部、2026-12-10 本人指示）。
/// 現在のキャッシュ容量（合計＋種類別内訳）を表示し、確認の上で
/// 削除できる。対象は再生成可能なキャッシュのみで、曲データ本体・
/// 設定・お気に入り／プレイリスト・スコアには触れない。
///
/// 対象の所在（実コードで確認した全て）:
/// - App Support/FUEKEY169/cache/ 以下すべて
///   （previews／thumbs／logos／upscale／genbga／
///   videoconv_ng／library_cache.tsv、その他残存ファイル）
/// - 曲フォルダ内の cache/upscale にある変換出力
///   （動画変換 {stem}__{元拡張子}.mp4 と、アップスケール
///   {stem}__realesr…__x{n}__{hash16}.mp4/.png(+.json) の
///   生成命名に一致するファイルだけ。曲フォルダ内の他の
///   ファイルには触れない）
/// - 音源キャッシュ qoacache/*.fqoa
///   （FUEKEY_QOACACHE_DIR、無ければ作業ディレクトリ直下。
///   sound.c の snd_qoacache_base と同じ解決）
enum CacheStore {
    struct Category: Identifiable {
        let id: String
        let label: String
        var bytes: Int64 = 0
        var files: Int = 0
    }

    struct Snapshot {
        var categories: [Category] = []
        var totalBytes: Int64 = 0
        var totalFiles: Int = 0
    }

    /// 曲フォルダ内 cache/upscale の生成ファイル命名
    private static let songCachePattern = try! NSRegularExpression(
        pattern: #"(__[a-z0-9]+\.mp4|__realesr[^/]*__x[0-9]+__[0-9a-f]{16}\.(mp4|png)(\.json)?)$"#)

    private static var qoaCacheDir: String {
        // FUEKEY_QOACACHE_DIR は開発用フックで、配布ビルドでは
        // C 側（sound.c）も読まない。表示・削除先がずれないよう
        // ここでも同じ条件でだけ参照する
        #if DEBUG || FUEKEY169_DEV_HOOKS
        if let env = ProcessInfo.processInfo
            .environment["FUEKEY_QOACACHE_DIR"], !env.isEmpty {
            return env
        }
        #endif
        return FileManager.default.currentDirectoryPath + "/qoacache"
    }

    /// 容量を測る（バックグラウンドで呼ぶこと。曲フォルダの
    /// 走査を含むため数百 ms〜数秒かかり得る）
    static func measure(libraryPath: String) -> Snapshot {
        var snap = Snapshot()
        let fm = FileManager.default
        let cacheDir = AppSettings.cacheDir

        // App Support/cache 直下の既知サブディレクトリ＋ファイル
        // （genbga は旧・事前生成方式のキャッシュ。現行は
        // リアルタイム描画で新規作成されないが、旧分を
        // 消せるよう表示・削除対象として残す）
        let known: [(String, String)] = [
            ("previews", "プレビュー"),
            ("thumbs", "サムネイル"),
            ("logos", "曲名ロゴ"),
            ("upscale", "アップスケール変換"),
            ("genbga", "生成BGA映像"),
            ("videoconv_ng", "動画変換マーカー"),
        ]
        var accounted = Set<String>()
        for (sub, label) in known {
            accounted.insert(sub)
            var cat = Category(id: sub, label: label)
            accumulate(dir: cacheDir + "/" + sub, into: &cat)
            snap.categories.append(cat)
        }
        var index = Category(id: "library_cache", label: "ライブラリ索引")
        let indexPath = cacheDir + "/library_cache.tsv"
        accounted.insert("library_cache.tsv")
        if let size = fileSize(indexPath) {
            index.bytes = size
            index.files = 1
        }
        snap.categories.append(index)

        // cache/ 直下のその他残存（旧機能の残り等）も対象に含める
        var other = Category(id: "other", label: "その他")
        if let names = try? fm.contentsOfDirectory(atPath: cacheDir) {
            for name in names where !accounted.contains(name) {
                let path = cacheDir + "/" + name
                var isDir: ObjCBool = false
                if fm.fileExists(atPath: path, isDirectory: &isDir),
                   isDir.boolValue {
                    accumulate(dir: path, into: &other)
                } else if let size = fileSize(path) {
                    other.bytes += size
                    other.files += 1
                }
            }
        }
        snap.categories.append(other)

        // 曲フォルダ内の変換キャッシュ
        var song = Category(id: "song_cache",
                            label: "曲フォルダ内の変換キャッシュ")
        for path in songCacheFiles(libraryPath: libraryPath) {
            if let size = fileSize(path) {
                song.bytes += size
                song.files += 1
            }
        }
        snap.categories.append(song)

        // 音源キャッシュ（*.fqoa のみ）
        var qoa = Category(id: "qoacache", label: "音源キャッシュ")
        if let names = try? fm.contentsOfDirectory(atPath: qoaCacheDir) {
            for name in names where name.hasSuffix(".fqoa") {
                if let size = fileSize(qoaCacheDir + "/" + name) {
                    qoa.bytes += size
                    qoa.files += 1
                }
            }
        }
        snap.categories.append(qoa)

        snap.totalBytes = snap.categories.reduce(0) { $0 + $1.bytes }
        snap.totalFiles = snap.categories.reduce(0) { $0 + $1.files }
        return snap
    }

    /// キャッシュを削除する（バックグラウンドで呼ぶこと）。
    /// 削除できたバイト数を返す。生成処理の停止は呼び出し側で
    /// 先に行うこと
    @discardableResult
    static func clear(libraryPath: String) -> Int64 {
        let fm = FileManager.default
        let before = measure(libraryPath: libraryPath).totalBytes

        // App Support/cache の中身をすべて消す（cache 自体は残し、
        // upscale は環境変数の指す先なので作り直す）
        let cacheDir = AppSettings.cacheDir
        if let names = try? fm.contentsOfDirectory(atPath: cacheDir) {
            for name in names {
                try? fm.removeItem(atPath: cacheDir + "/" + name)
            }
        }
        try? fm.createDirectory(atPath: cacheDir + "/upscale",
                                withIntermediateDirectories: true)

        // 曲フォルダ内は生成命名に一致するファイルだけ消し、
        // 空になった cache/upscale・cache は畳む
        var touchedDirs = Set<String>()
        for path in songCacheFiles(libraryPath: libraryPath) {
            try? fm.removeItem(atPath: path)
            touchedDirs.insert((path as NSString)
                .deletingLastPathComponent)
        }
        for dir in touchedDirs {
            removeIfEmpty(dir)
            removeIfEmpty((dir as NSString).deletingLastPathComponent)
        }

        // 音源キャッシュは *.fqoa だけ消す
        if let names = try? fm.contentsOfDirectory(atPath: qoaCacheDir) {
            for name in names where name.hasSuffix(".fqoa") {
                try? fm.removeItem(atPath: qoaCacheDir + "/" + name)
            }
        }

        let after = measure(libraryPath: libraryPath).totalBytes
        return max(before - after, 0)
    }

    // MARK: - 部品

    private static func fileSize(_ path: String) -> Int64? {
        guard let attrs = try? FileManager.default
            .attributesOfItem(atPath: path),
              let size = attrs[.size] as? NSNumber,
              attrs[.type] as? FileAttributeType == .typeRegular
        else { return nil }
        return size.int64Value
    }

    private static func accumulate(dir: String, into cat: inout Category) {
        let fm = FileManager.default
        guard let en = fm.enumerator(
            at: URL(fileURLWithPath: dir),
            includingPropertiesForKeys: [.fileSizeKey, .isRegularFileKey],
            options: []) else { return }
        for case let url as URL in en {
            guard let vals = try? url.resourceValues(
                forKeys: [.fileSizeKey, .isRegularFileKey]),
                  vals.isRegularFile == true,
                  let size = vals.fileSize else { continue }
            cat.bytes += Int64(size)
            cat.files += 1
        }
    }

    /// 曲フォルダ配下の cache/upscale にある生成ファイル一覧
    private static func songCacheFiles(libraryPath: String) -> [String] {
        let fm = FileManager.default
        guard !libraryPath.isEmpty,
              let en = fm.enumerator(
                at: URL(fileURLWithPath: libraryPath),
                includingPropertiesForKeys: [.isDirectoryKey],
                options: [.skipsHiddenFiles]) else { return [] }
        var out: [String] = []
        for case let url as URL in en {
            guard (try? url.resourceValues(forKeys: [.isDirectoryKey]))?
                    .isDirectory == true else { continue }
            let path = url.path
            if path.hasSuffix("/cache/upscale") {
                if let names = try? fm.contentsOfDirectory(atPath: path) {
                    for name in names {
                        let range = NSRange(name.startIndex...,
                                            in: name)
                        if songCachePattern.firstMatch(
                            in: name, range: range) != nil {
                            out.append(path + "/" + name)
                        }
                    }
                }
                en.skipDescendants()
            } else if url.lastPathComponent == "cache" {
                // cache 直下は upscale 以外を走査しない
                // （upscale 自体は次に列挙される）
                continue
            }
        }
        return out
    }

    private static func removeIfEmpty(_ dir: String) {
        let fm = FileManager.default
        if let names = try? fm.contentsOfDirectory(atPath: dir),
           names.isEmpty {
            try? fm.removeItem(atPath: dir)
        }
    }

    static func formatBytes(_ bytes: Int64) -> String {
        let f = ByteCountFormatter()
        f.countStyle = .file
        return f.string(fromByteCount: bytes)
    }
}

extension Notification.Name {
    /// キャッシュ削除完了（アップスケール済み判定等の
    /// 画面側キャッシュを捨てる合図）
    static let fuekeyCacheCleared =
        Notification.Name("FUEKEY169CacheCleared")
}

struct CacheSection: View {
    @State private var snapshot: CacheStore.Snapshot?
    @State private var measuring = false
    @State private var deleting = false
    @State private var confirming = false
    @State private var resultText = ""

    private let ink = Color.juiceInk
    private let muted = Color.juiceMuted

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            sectionTitle
            HStack(alignment: .top, spacing: 24) {
                VStack(alignment: .leading, spacing: 2) {
                    Text(L("キャッシュ容量"))
                        .font(.system(size: 15, weight: .semibold))
                        .foregroundStyle(ink)
                        .fixedSize(horizontal: false, vertical: true)
                    Text(L("プレビュー・サムネイル・曲名ロゴ・アップスケール変換・曲フォルダ内の変換キャッシュ等の合計です。削除しても曲データ・設定・お気に入りは消えず、必要なものは自動で再生成されます"))
                        .font(.system(size: 12))
                        .foregroundStyle(muted)
                        .fixedSize(horizontal: false, vertical: true)
                }
                .frame(width: 260, alignment: .leading)
                breakdown
                Spacer(minLength: 0)
            }
        }
        .onAppear(perform: refresh)
        .confirmationDialog(
            L("キャッシュを削除しますか？"),
            isPresented: $confirming, titleVisibility: .visible
        ) {
            Button(L("削除する"), role: .destructive) { clearCache() }
            Button(L("キャンセル"), role: .cancel) {}
        } message: {
            Text(Lf("合計 %@ を削除します。プレビュー・サムネイル・曲名ロゴ・アップスケール変換・曲フォルダ内の変換キャッシュが対象で、必要なものは自動で再生成されます（再生成には時間がかかる場合があります）。曲データ・設定・お気に入り・プレイリスト・スコアは消えません",
                    CacheStore.formatBytes(snapshot?.totalBytes ?? 0)))
        }
    }

    private var sectionTitle: some View {
        HStack(spacing: 7) {
            MSIcon(name: "storage", size: 16)
            Text("CACHE")
                .font(.system(size: 13, weight: .semibold,
                              design: .monospaced))
                .tracking(3)
        }
        .foregroundStyle(Color.juiceAccentText)
    }

    @ViewBuilder
    private var breakdown: some View {
        VStack(alignment: .leading, spacing: 8) {
            if let snapshot {
                if snapshot.totalBytes == 0 {
                    Text(L("キャッシュはありません"))
                        .font(.system(size: 13))
                        .foregroundStyle(muted)
                } else {
                    // 合計を大きく、内訳を下に並べる
                    HStack(alignment: .firstTextBaseline, spacing: 10) {
                        Text(CacheStore.formatBytes(snapshot.totalBytes))
                            .font(.system(size: 20, weight: .bold,
                                          design: .monospaced))
                            .foregroundStyle(ink)
                        Text(Lf("%d ファイル",
                                Int32(snapshot.totalFiles)))
                            .font(.system(size: 12, design: .monospaced))
                            .foregroundStyle(muted)
                    }
                    VStack(alignment: .leading, spacing: 3) {
                        ForEach(snapshot.categories.filter {
                            $0.bytes > 0
                        }) { cat in
                            HStack(spacing: 10) {
                                Text(L(cat.label))
                                    .font(.system(size: 12))
                                    .foregroundStyle(muted)
                                    .frame(width: 210,
                                           alignment: .leading)
                                Text(CacheStore.formatBytes(cat.bytes))
                                    .font(.system(size: 12,
                                                  design: .monospaced))
                                    .foregroundStyle(ink)
                            }
                        }
                    }
                }
            } else {
                HStack(spacing: 10) {
                    ProgressView().controlSize(.small)
                    Text(L("計測中…"))
                        .font(.system(size: 13))
                        .foregroundStyle(muted)
                }
            }
            HStack(spacing: 14) {
                Button(action: { confirming = true }) {
                    HStack(spacing: 6) {
                        MSIcon(name: "delete", size: 17)
                        Text(L("キャッシュを削除"))
                            .font(.system(size: 14, weight: .semibold))
                    }
                    .padding(.horizontal, 8)
                    .padding(.vertical, 5)
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .foregroundStyle(Color.juiceDanger)
                .juiceHover(cornerRadius: 999)
                .disabled(deleting || measuring
                          || (snapshot?.totalBytes ?? 0) == 0)
                .opacity(deleting || measuring
                         || (snapshot?.totalBytes ?? 0) == 0 ? 0.4 : 1)
                if deleting {
                    ProgressView().controlSize(.small)
                    Text(L("削除中…"))
                        .font(.system(size: 13))
                        .foregroundStyle(muted)
                } else if !resultText.isEmpty {
                    Text(resultText)
                        .font(.system(size: 13))
                        .foregroundStyle(muted)
                }
            }
        }
    }

    private func refresh() {
        guard !measuring, !deleting else { return }
        measuring = true
        let root = AppSettings.libraryPath
        DispatchQueue.global(qos: .utility).async {
            let snap = CacheStore.measure(libraryPath: root)
            DispatchQueue.main.async {
                snapshot = snap
                measuring = false
            }
        }
    }

    private func clearCache() {
        guard !deleting else { return }
        deleting = true
        resultText = ""
        // 生成処理と競合しないよう、先に止める
        // （アップスケール変換は LibraryView 所有で停止口が無いため、
        // 変換中ファイルは削除後に再生成され得る。画面側の
        // 「変換済み」判定は通知で捨てる）
        PreviewGenStore.shared.cancel()
        VideoConvertStore.shared.cancel()
        let root = AppSettings.libraryPath
        DispatchQueue.global(qos: .utility).async {
            let freed = CacheStore.clear(libraryPath: root)
            let snap = CacheStore.measure(libraryPath: root)
            DispatchQueue.main.async {
                snapshot = snap
                deleting = false
                resultText = Lf("削除しました（%@）",
                                CacheStore.formatBytes(freed))
                NotificationCenter.default.post(
                    name: .fuekeyCacheCleared, object: nil)
            }
        }
    }
}
