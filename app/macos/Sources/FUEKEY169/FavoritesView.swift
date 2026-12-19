import SwiftUI

/// お気に入り画面 — Juice B（Editorial）準拠。
/// 純白、編集番号（01, 02…）のリスト。
/// 大見出しは 2026-12-09 本人指示で撤廃（タブと文言が重複する
/// ため。Library／Playlists と同様）。
/// スクロールはこの画面の中身だけ（選曲と同じ文脈）。
struct FavoritesView: View {
    let songs: [SongItem]
    @ObservedObject var collections: CollectionsStore
    /// 行クリックでその譜面の演奏を開始する（2026-12-19
    /// 本人指示。お気に入りは譜面単位の登録なので、譜面選択
    /// シートを経由せず直接プレイ画面へ推移する）
    var onSelect: (SongItem) -> Void = { _ in }

    private var byPath: [String: SongItem] {
        Dictionary(songs.map { ($0.id, $0) },
                   uniquingKeysWith: { first, _ in first })
    }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 22) {
                // 大見出し「Favorites.」は撤廃済み（2026-12-09
                // 本人指示）。件数表示は他に表示場所がないため残す
                HStack(alignment: .lastTextBaseline, spacing: 16) {
                    Text("\(collections.favoriteOrder.count) charts")
                        .font(.system(size: 13, weight: .regular, design: .monospaced))
                        .foregroundStyle(Color.juiceMuted)
                    Spacer()
                }

                if collections.favoriteOrder.isEmpty {
                    Text(L("まだ登録がありません。Library の ⋯ から追加できます"))
                        .font(.system(size: 15))
                        .foregroundStyle(Color.juiceMuted)
                        .padding(.vertical, 40)
                } else {
                    VStack(spacing: 0) {
                        ForEach(Array(collections.favoriteOrder.enumerated()),
                                id: \.element) { i, path in
                            FavoriteRow(number: i + 1,
                                        path: path,
                                        song: byPath[path],
                                        onSelect: {
                                            if let song = byPath[path] {
                                                onSelect(song)
                                            }
                                        },
                                        onRemove: {
                                            collections.toggleFavorite(path)
                                        })
                            if i < collections.favoriteOrder.count - 1 {
                                Rectangle()
                                    .fill(Color.juiceHairline)
                                    .frame(height: 1)
                            }
                        }
                    }
                }
            }
            .padding(.horizontal, 56)
            .padding(.vertical, 28)
            .frame(maxWidth: .infinity, alignment: .leading)
        }
        .background(Color.juiceBackground)
    }
}

private struct FavoriteRow: View {
    let number: Int
    let path: String
    let song: SongItem?
    var onSelect: () -> Void = {}
    var onRemove: () -> Void = {}

    private let ink = Color.juiceInk

    var body: some View {
        HStack(spacing: 18) {
            Text(String(format: "%02d", number))
                .font(.system(size: 15, weight: .bold, design: .monospaced))
                .foregroundStyle(Color.juiceAccentText)
                .frame(width: 34, alignment: .leading)

            LocalThumbnail(path: song?.thumbnailPath)
                .frame(width: 128)
                .clipShape(RoundedRectangle(cornerRadius: 8))

            VStack(alignment: .leading, spacing: 2) {
                Text(song?.title ?? fallbackTitle)
                    .font(.system(size: 16, weight: .bold))
                    .foregroundStyle(ink)
                    .lineLimit(1)
                Text(song?.artist ?? "")
                    .font(.system(size: 13))
                    .foregroundStyle(Color.juiceMuted)
                    .lineLimit(1)
                if let song {
                    Text(specText(song))
                        .font(.system(size: 11, weight: .regular, design: .monospaced))
                        .foregroundStyle(Color.juiceFaint)
                        .padding(.top, 2)
                } else {
                    Text(path)
                        .font(.system(size: 11, design: .monospaced))
                        .foregroundStyle(Color.juiceFaint)
                        .lineLimit(1)
                        .padding(.top, 2)
                }
            }

            Spacer(minLength: 0)

            Button(action: onRemove) {
                MSIcon(name: "star", size: 19, filled: true)
                    .foregroundStyle(Color.juiceAccent)
                    .padding(6)
                    .contentShape(Circle())
            }
            .buttonStyle(.plain)
            .help(L("お気に入りから外す"))
            .juiceHover(cornerRadius: 999)
        }
        .padding(.vertical, 14)
        .padding(.horizontal, 10)
        .contentShape(Rectangle())
        .juiceHoverRow()
        .onTapGesture {
            // ライブラリに無い譜面（song == nil）は開始できない
            if song != nil { onSelect() }
        }
    }

    private var fallbackTitle: String {
        let name = (path as NSString).lastPathComponent
        return (name as NSString).deletingPathExtension
    }

    private func specText(_ song: SongItem) -> String {
        var parts = [song.keyLabel]
        if song.playlevel >= 0 { parts.append("Lv\(song.playlevel)") }
        if song.bpm > 0 { parts.append("BPM \(Int(song.bpm.rounded()))") }
        if song.totalNotes > 0 { parts.append("\(song.totalNotes) notes") }
        parts.append(song.durationText)
        if let best = CoreScores.best(path: song.id) {
            var bestText = best.shortText
            if let date = best.dateText { bestText += " · \(date)" }
            parts.append(bestText)
        }
        return parts.joined(separator: " · ")
    }
}
