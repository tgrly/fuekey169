import SwiftUI

/// プレイリスト画面 — Juice B（Editorial）準拠。
/// 一覧 → 中身の2階層。どちらも編集番号リストで、
/// 中身では並び替え（↑↓）と削除ができる。
/// 中身の「再生」ボタン／行クリックで連続再生を開始し、
/// タイトルのダブルクリックで名前を変更できる。
struct PlaylistsView: View {
    let songs: [SongItem]
    @ObservedObject var collections: CollectionsStore
    /// 開いているプレイリスト名（LibraryStore が正本。プレイから
    /// 戻ったときに詳細画面へ復帰するため、画面遷移で消える
    /// @State には置かない）
    @Binding var selected: String?
    /// 連続再生の開始（再生可能な曲だけのキューと開始位置を
    /// LibraryView → RootView へ渡す）
    var onPlayQueue: ([SongItem], Int) -> Void = { _, _ in }

    @State private var entries: [PlaylistEntryItem] = []
    @State private var counts: [String: Int] = [:]
    /// 名前編集中のドラフト（nil = 非編集）
    @State private var editingName: String?
    @State private var renameFailed = false
    // フォーカス喪失で確定に失敗した直後か（同じクリックで
    // 「TOP」の action まで走り、理由表示を見せずに一覧へ
    // 戻ってしまうのを防ぐ）
    @State private var renameFailedOnFocusLoss = false
    @FocusState private var titleFocused: Bool

    private let ink = Color.juiceInk

    /// 譜面パス → SongItem（行ごとの線形探索を避ける。
    /// 構築は呼び出しごとに1回で、行数×曲数の走査にしない）
    private var songByPath: [String: SongItem] {
        Dictionary(songs.map { ($0.id, $0) },
                   uniquingKeysWith: { first, _ in first })
    }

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
            .contentShape(Rectangle())
            // macOS では空白部分のクリックで TextField の
            // フォーカスが外れないため、編集中の空白クリックで
            // 明示的にフォーカスを外して確定させる（確定自体は
            // titleFocused の onChange が行う）。非編集中は
            // ジェスチャ自体を無効化し、タイトルのダブルクリック
            // 判定に干渉しない（.none は配下のジェスチャまで
            // 無効化するため使わない）。ボタン・行など子要素の
            // 操作が優先されるため、それらのクリックでは発火しない
            .gesture(TapGesture().onEnded {
                if editingName != nil { titleFocused = false }
            }, including: editingName != nil ? .all : .subviews)
        }
        .background(Color.juiceBackground)
        .onAppear {
            // プレイから戻った直後は collections が作り直されて
            // いるため、ここで読み直してから選択状態を復元する
            // （詳細画面へ戻れるようにする）
            collections.refresh()
            refreshCounts()
            if let selected {
                if collections.playlists.contains(selected) {
                    entries = CoreCollections.playlistEntries(selected)
                } else {
                    self.selected = nil
                }
            }
        }
        .onDisappear {
            // タブ切替などで画面を離れる場合もフォーカス喪失と
            // 同じく確定する（削除時は editingName を消して
            // あるため確定しない）
            if let selected { commitRename(selected) }
        }
        .onChange(of: collections.playlists) { names in
            refreshCounts()
            // 開いていたプレイリストが消えていたら一覧へ戻す
            // （名前変更時は selected を新名へ更新済みなので
            // ここでは消えない）
            if let selected, !names.contains(selected) {
                self.selected = nil
            }
        }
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
            Button(action: {
                // 編集中に離れる場合はフォーカス喪失として確定
                // する。重複・不正名で確定できなかった場合は
                // 理由表示を見せるため詳細画面に留まる。
                // フォーカス喪失側で先に失敗していた場合も
                // 同じクリックでは離れない
                if renameFailedOnFocusLoss {
                    renameFailedOnFocusLoss = false
                    return
                }
                guard commitRename(name) else { return }
                renameFailed = false
                selected = nil
            }) {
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
                if editingName != nil {
                    // 名前変更のインライン編集（Enter で確定、
                    // Esc でキャンセル、フォーカスが外れたら
                    // 確定を試みる）
                    TextField("", text: Binding(
                        get: { editingName ?? name },
                        set: { editingName = $0 }))
                        .textFieldStyle(.plain)
                        .font(.system(size: 40, weight: .bold))
                        .foregroundStyle(ink)
                        .focused($titleFocused)
                        .onSubmit { commitRename(name) }
                        .onExitCommand { cancelRename() }
                        .onChange(of: titleFocused) { focused in
                            // Esc キャンセル時はドラフトを先に
                            // 消してあるため、ここでは何もしない
                            if !focused, !commitRename(name) {
                                renameFailedOnFocusLoss = true
                            }
                        }
                        .frame(minWidth: 240, maxWidth: 480,
                               alignment: .leading)
                } else {
                    Text(name)
                        .font(.system(size: 40, weight: .bold))
                        .foregroundStyle(ink)
                        .help(L("ダブルクリックで名前を変更"))
                        .onTapGesture(count: 2) { beginRename(name) }
                }
                Text("\(entries.count) charts")
                    .font(.system(size: 13, weight: .regular, design: .monospaced))
                    .foregroundStyle(Color.juiceMuted)
                Spacer()
                Button(action: {
                    // 編集中の再生開始もフォーカス喪失として
                    // 確定を試みる（失敗しても再生は止めない。
                    // 理由表示は戻ったときに見える）
                    commitRename(name)
                    playFrom(entryIndex: nil)
                }) {
                    HStack(spacing: 6) {
                        MSIcon(name: "play_arrow", size: 17)
                        Text(L("再生"))
                            .font(.system(size: 13, weight: .semibold))
                    }
                    .padding(.horizontal, 15)
                    .padding(.vertical, 7)
                    .background(ink)
                    .foregroundStyle(Color.juiceOnInk)
                    .clipShape(Capsule())
                }
                .buttonStyle(.plain)
                .disabled(!hasPlayable)
                .opacity(hasPlayable ? 1 : 0.4)
                .juiceHover(cornerRadius: 999)
                .help(L("先頭から連続再生"))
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
            if renameFailed {
                Text(L("その名前は使えません（重複または不正な名前）"))
                    .font(.system(size: 13, weight: .semibold))
                    .foregroundStyle(Color.juiceDanger)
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
            let byPath = songByPath
            VStack(spacing: 0) {
                ForEach(entries) { entry in
                    PlaylistEntryRow(
                        entry: entry,
                        song: byPath[entry.path],
                        isFirst: entry.index == 0,
                        isLast: entry.index == entries.count - 1,
                        onMoveUp: { commitRename(name); move(selected ?? name, entry.index, -1) },
                        onMoveDown: { commitRename(name); move(selected ?? name, entry.index, 1) },
                        onRemove: { commitRename(name); remove(selected ?? name, entry.index) },
                        onPlay: {
                            commitRename(name)
                            playFrom(entryIndex: entry.index)
                        })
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
        editingName = nil
        renameFailed = false
        selected = name
    }

    /// 再生可能な曲（ライブラリにある譜面）が1曲でもあるか
    private var hasPlayable: Bool {
        let byPath = songByPath
        return entries.contains { byPath[$0.path] != nil }
    }

    /// 連続再生の開始。ライブラリに無い譜面はキューから外し、
    /// クリックした行（entryIndex）から始める。entryIndex が
    /// nil のときは先頭から
    private func playFrom(entryIndex: Int?) {
        var queue: [SongItem] = []
        var start = 0
        let byPath = songByPath
        for entry in entries {
            guard let song = byPath[entry.path]
            else { continue }
            if let entryIndex, entry.index < entryIndex {
                start += 1
            }
            queue.append(song)
        }
        guard !queue.isEmpty else { return }
        onPlayQueue(queue, min(start, queue.count - 1))
    }

    // MARK: - 名前変更

    private func beginRename(_ name: String) {
        renameFailed = false
        editingName = name
        // TextField が生成されてからフォーカスする
        DispatchQueue.main.async { titleFocused = true }
    }

    private func cancelRename() {
        editingName = nil
        titleFocused = false
    }

    /// 編集中の名前を確定する。Enter・フォーカス喪失・画面を
    /// 離れる操作のいずれからも呼ばれる。戻り値は「離れて
    /// よいか」で、重複・不正名で確定できなかった場合だけ
    /// false（理由表示のため画面に留まる用途）
    @discardableResult
    private func commitRename(_ oldName: String) -> Bool {
        // 非編集中、または削除等で詳細画面を離れていたら
        // 何もしない
        guard let draft = editingName, selected == oldName else {
            return true
        }
        // フォーカス喪失時の再入で二重確定しないよう先に消す
        editingName = nil
        titleFocused = false
        let newName = draft
            .trimmingCharacters(in: .whitespacesAndNewlines)
        // 空文字と無変更は確定しない（元の名前のまま）
        guard !newName.isEmpty, newName != oldName else { return true }
        guard CoreCollections.renamePlaylist(oldName, newName) else {
            // 重複・不正名: 元の名前へ戻し、理由を表示する
            renameFailed = true
            return false
        }
        renameFailed = false
        collections.refresh()
        selected = newName
        reload(newName)
        counts[oldName] = nil
        return true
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
        // 編集中に削除された場合、フォーカス喪失で名前変更が
        // 確定してしまわないよう先に編集を打ち切る
        editingName = nil
        titleFocused = false
        renameFailed = false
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
    /// 行クリックでこの曲から連続再生を開始する
    var onPlay: () -> Void = {}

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
        .contentShape(Rectangle())
        .juiceHoverRow()
        .onTapGesture {
            // ライブラリに無い譜面（song == nil）は開始できない。
            // ↑↓✕ ボタンはボタン側がタップを消費するため、
            // ここには届かない（FavoritesView と同じ作法）
            if song != nil { onPlay() }
        }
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
