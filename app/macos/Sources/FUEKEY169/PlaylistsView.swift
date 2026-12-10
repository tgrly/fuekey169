import SwiftUI

/// プレイリスト画面 — Juice B（Editorial）準拠。
/// 一覧 → 中身の2階層。どちらも編集番号リストで、
/// 中身では並び替え（↑↓）と削除ができる。
struct PlaylistsView: View {
    let songs: [SongItem]
    @ObservedObject var collections: CollectionsStore

    @State private var selected: String?
    @State private var entries: [PlaylistEntryItem] = []
    @State private var counts: [String: Int] = [:]

    private let ink = Color.juiceInk

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 22) {
                if let selected {
                    detailHeader(selected)
                    detailList(selected)
                } else {
                    listHeader
                    playlistList
                }
            }
            .padding(.horizontal, 56)
            .padding(.vertical, 28)
            .frame(maxWidth: .infinity, alignment: .leading)
        }
        .background(Color.juiceBackground)
        .onAppear(perform: refreshCounts)
    }

    // MARK: - 一覧

    private var listHeader: some View {
        HStack(alignment: .lastTextBaseline, spacing: 16) {
            // 大見出し「Playlists.」は撤廃済み（2026-12-09 本人
            // 指示。タブと文言が重複するため）。件数表示は他に
            // 表示場所がないため残す
            Text("\(collections.playlists.count) lists")
                .font(.system(size: 13, weight: .regular, design: .monospaced))
                .foregroundStyle(Color.juiceMuted)
            Spacer()
            Button(action: createPlaylist) {
                HStack(spacing: 6) {
                    MSIcon(name: "add", size: 17)
                    Text(L("新規プレイリスト"))
                        .font(.system(size: 13, weight: .semibold))
                }
                .padding(.horizontal, 15)
                .padding(.vertical, 7)
                .background(ink)
                .foregroundStyle(Color.juiceOnInk)
                .clipShape(Capsule())
            }
            .buttonStyle(.plain)
            .juiceHover(cornerRadius: 999)
        }
    }

    @ViewBuilder
    private var playlistList: some View {
        if collections.playlists.isEmpty {
            Text(L("まだプレイリストがありません。Library の ⋯ からも作れます"))
                .font(.system(size: 15))
                .foregroundStyle(Color.juiceMuted)
                .padding(.vertical, 40)
        } else {
            VStack(spacing: 0) {
                ForEach(Array(collections.playlists.enumerated()),
                        id: \.element) { i, name in
                    Button(action: { open(name) }) {
                        HStack(spacing: 18) {
                            Text(String(format: "%02d", i + 1))
                                .font(.system(size: 15, weight: .bold, design: .monospaced))
                                .foregroundStyle(Color.juiceAccentText)
                                .frame(width: 34, alignment: .leading)
                            Text(name)
                                .font(.system(size: 17, weight: .bold))
                                .foregroundStyle(ink)
                            Text("\(counts[name] ?? 0) charts")
                                .font(.system(size: 12, weight: .regular, design: .monospaced))
                                .foregroundStyle(Color.juiceMuted)
                            Spacer(minLength: 0)
                            MSIcon(name: "arrow_forward", size: 18)
                                .foregroundStyle(Color.juiceMuted)
                        }
                        .padding(.vertical, 16)
                        .padding(.horizontal, 10)
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .juiceHoverRow()
                    if i < collections.playlists.count - 1 {
                        Rectangle().fill(Color.juiceHairline).frame(height: 1)
                    }
                }
            }
        }
    }

    // MARK: - 中身

    private func detailHeader(_ name: String) -> some View {
        VStack(alignment: .leading, spacing: 10) {
            Button(action: { selected = nil }) {
                HStack(spacing: 5) {
                    MSIcon(name: "arrow_back", size: 16)
                    // 階層のルート表記は 2026-12-09 本人指示で
                    // 「TOP」に統一（Library のパンくずと同様）
                    Text("TOP")
                        .font(.system(size: 13, weight: .semibold))
                }
                .foregroundStyle(Color.juiceAccentText)
                .padding(.horizontal, 8)
                .padding(.vertical, 5)
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .juiceHover(cornerRadius: 999)
            HStack(alignment: .lastTextBaseline, spacing: 16) {
                Text(name)
                    .font(.system(size: 40, weight: .bold))
                    .foregroundStyle(ink)
                Text("\(entries.count) charts")
                    .font(.system(size: 13, weight: .regular, design: .monospaced))
                    .foregroundStyle(Color.juiceMuted)
                Spacer()
                Button(action: { deletePlaylist(name) }) {
                    HStack(spacing: 5) {
                        MSIcon(name: "delete", size: 16)
                        Text(L("このリストを削除"))
                            .font(.system(size: 13, weight: .semibold))
                    }
                    .foregroundStyle(Color.juiceDanger)
                    .padding(.horizontal, 8)
                    .padding(.vertical, 5)
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .juiceHover(cornerRadius: 999)
            }
        }
    }

    @ViewBuilder
    private func detailList(_ name: String) -> some View {
        if entries.isEmpty {
            Text(L("曲が入っていません。Library の ⋯ から追加できます"))
                .font(.system(size: 15))
                .foregroundStyle(Color.juiceMuted)
                .padding(.vertical, 40)
        } else {
            VStack(spacing: 0) {
                ForEach(entries) { entry in
                    PlaylistEntryRow(
                        entry: entry,
                        song: songs.first(where: { $0.id == entry.path }),
                        isFirst: entry.index == 0,
                        isLast: entry.index == entries.count - 1,
                        onMoveUp: { move(name, entry.index, -1) },
                        onMoveDown: { move(name, entry.index, 1) },
                        onRemove: { remove(name, entry.index) })
                    if entry.index < entries.count - 1 {
                        Rectangle().fill(Color.juiceHairline).frame(height: 1)
                    }
                }
            }
        }
    }

    // MARK: - 動作

    private func refreshCounts() {
        var c: [String: Int] = [:]
        for name in collections.playlists {
            c[name] = CoreCollections.playlistEntries(name).count
        }
        counts = c
    }

    private func open(_ name: String) {
        entries = CoreCollections.playlistEntries(name)
        selected = name
    }

    private func reload(_ name: String) {
        entries = CoreCollections.playlistEntries(name)
        counts[name] = entries.count
    }

    private func createPlaylist() {
        if let name = CoreCollections.createPlaylist() {
            collections.refresh()
            counts[name] = 0
            open(name)
        }
    }

    private func deletePlaylist(_ name: String) {
        CoreCollections.deletePlaylist(name)
        selected = nil
        collections.refresh()
        refreshCounts()
    }

    private func move(_ name: String, _ index: Int, _ delta: Int) {
        _ = CoreCollections.moveInPlaylist(name, index: index, delta: delta)
        reload(name)
    }

    private func remove(_ name: String, _ index: Int) {
        CoreCollections.removeFromPlaylist(name, index: index)
        reload(name)
    }
}

private struct PlaylistEntryRow: View {
    let entry: PlaylistEntryItem
    let song: SongItem?
    let isFirst: Bool
    let isLast: Bool
    var onMoveUp: () -> Void = {}
    var onMoveDown: () -> Void = {}
    var onRemove: () -> Void = {}

    private let ink = Color.juiceInk

    var body: some View {
        HStack(spacing: 18) {
            Text(String(format: "%02d", entry.index + 1))
                .font(.system(size: 15, weight: .bold, design: .monospaced))
                .foregroundStyle(Color.juiceAccentText)
                .frame(width: 34, alignment: .leading)

            LocalThumbnail(path: song?.thumbnailPath)
                .frame(width: 128)
                .clipShape(RoundedRectangle(cornerRadius: 8))

            VStack(alignment: .leading, spacing: 2) {
                Text(song?.title ?? entry.title)
                    .font(.system(size: 16, weight: .bold))
                    .foregroundStyle(ink)
                    .lineLimit(1)
                Text(song?.artist ?? "")
                    .font(.system(size: 13))
                    .foregroundStyle(Color.juiceMuted)
                    .lineLimit(1)
                Text(metaText)
                    .font(.system(size: 11, design: .monospaced))
                    .foregroundStyle(Color.juiceFaint)
                    .lineLimit(1)
                    .padding(.top, 2)
            }

            Spacer(minLength: 0)

            HStack(spacing: 10) {
                Button(action: onMoveUp) {
                    MSIcon(name: "keyboard_arrow_up", size: 18)
                        .padding(5)
                        .contentShape(Circle())
                }
                .disabled(isFirst)
                .juiceHover(cornerRadius: 999)
                Button(action: onMoveDown) {
                    MSIcon(name: "keyboard_arrow_down", size: 18)
                        .padding(5)
                        .contentShape(Circle())
                }
                .disabled(isLast)
                .juiceHover(cornerRadius: 999)
                Button(action: onRemove) {
                    MSIcon(name: "close", size: 17)
                        .padding(5)
                        .contentShape(Circle())
                }
                .juiceHover(cornerRadius: 999)
            }
            .buttonStyle(.plain)
            .font(.system(size: 13, weight: .semibold))
            .foregroundStyle(Color.juiceMuted)
        }
        .padding(.vertical, 14)
        .padding(.horizontal, 10)
        .juiceHoverRow()
    }

    private var metaText: String {
        var parts: [String] = []
        if let song {
            parts.append(song.keyLabel)
            if song.playlevel >= 0 { parts.append("Lv\(song.playlevel)") }
            parts.append(song.durationText)
        } else {
            if entry.playlevel >= 0 { parts.append("Lv\(entry.playlevel)") }
            parts.append((entry.path as NSString).lastPathComponent)
        }
        return parts.joined(separator: " · ")
    }
}
