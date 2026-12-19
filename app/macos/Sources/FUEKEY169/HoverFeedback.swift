import AppKit
import SwiftUI

/// ホバー反応の共通部品（2026-12-06 本人要望: 「要素をマウスホバー
/// した時に反応がほしい。それでクリックしたら何か起こるとわかる」）。
///
/// 初版（枠＋1.02倍拡大＋影）は本人の実機確認で「実装が雑。文字
/// 要素に被っている」と差し戻された。拡大と影は隣接要素の領域へ
/// はみ出し、密集したタイル/行では隣の文字に重なって見えるため。
///
/// 作り直し方針（同日）:
/// - **スケール拡大と影は全廃**。レイアウトは一切動かさない
/// - 反応は「要素自身の外周の内側に描く枠（strokeBorder）＋
///   要素自身のわずかな明度変化＋手形カーソル」だけ。枠は要素の
///   境界の内側に収まるので、隣の要素や文字には重ならない
/// - 色は JuiceTheme のトークンのみ。枠は文字用アクセント
///   （juiceAccentText、白地 5.2:1）でコントラスト基準を保つ
/// - 遷移は控えめに速く（0.18s ease-out）
///
/// 枠の形は 2026-12-09 の本人指示でカプセル形に統一した:
/// 選曲画面のキーフィルタ（7KEYS 等のピル）の左右が半円になる
/// 曲線を、タブやボタン等のホバー枠にも採用する。全呼び出し
/// 側が cornerRadius: 999 を渡し、既定値も 999 に揃える
struct JuiceHover: ViewModifier {
    /// 枠の角丸（カプセル形 = 999 に統一。経緯は上のコメント）
    var cornerRadius: CGFloat = 999
    /// 旧 API 互換のため残す（拡大は全廃したので値は使わない）
    var scales: Bool = false

    @State private var hovering = false
    /// NSCursor.push 済みか。push/pop が常に対になるよう、
    /// 自分が push した分だけを pop する（onHover(false) が
    /// 先に来たり、消失と解除が重なったりしても他者の
    /// カーソルを pop しない）
    @State private var cursorPushed = false

    func body(content: Content) -> some View {
        content
            .brightness(hovering ? 0.035 : 0)
            .overlay(
                RoundedRectangle(cornerRadius: cornerRadius)
                    .strokeBorder(Color.juiceAccentText,
                                  lineWidth: hovering ? 1.5 : 0)
            )
            .animation(.easeOut(duration: 0.18), value: hovering)
            .onHover { inside in
                hovering = inside
                if inside {
                    if !cursorPushed {
                        cursorPushed = true
                        NSCursor.pointingHand.push()
                    }
                } else if cursorPushed {
                    cursorPushed = false
                    NSCursor.pop()
                }
            }
            .onDisappear {
                hovering = false
                if cursorPushed {
                    cursorPushed = false
                    NSCursor.pop()
                }
            }
    }
}

/// タイル／サムネイル専用のホバー（2026-12-07 本人指示で差し替え）:
/// 枠（strokeBorder）は撤廃し、以前の「少し拡大（1.02倍）」に戻す。
/// 対象はタイル系のみ。
///
/// 2026-12-07 追加修正（本人の実機指摘2件への対応）:
/// - **他の要素がガタガタ動く**: 初版は `.animation(value: hovering)`
///   をタイル全体に掛けていたため、ホバー切替と同時に起きる
///   サムネイル→GIF の差し替えやグリッドの再配置までアニメーション
///   対象になり、周囲が動いて見えた。アニメーションは withAnimation
///   でこのモディファイア自身の scale だけに限定する（レイアウトは
///   scaleEffect では変わらない。タイル寸法の固定は GroupTile /
///   FolderTile 側のステージ構造で行う）
/// - **右隣のタイルが上に来る**: モディファイア内側の zIndex は
///   グリッドのセル境界を越えて効かないため、最前面化は呼び出し側
///   （グリッドのセル直付けの zIndex）へ移した。こちらはホバー
///   状態を onHoverChange で呼び出し側へ通知するだけにする
/// - 影は付けない（前回の「雑」評価の主因のひとつ）
struct JuiceHoverTile: ViewModifier {
    /// ホバー状態の変化を呼び出し側へ通知する（グリッド側の
    /// zIndex 制御用）。nil なら通知しない
    var onHoverChange: ((Bool) -> Void)? = nil

    @State private var hovering = false
    /// NSCursor.push 済みか。push/pop が常に対になるよう、
    /// 自分が push した分だけを pop する（onHover(false) が
    /// 先に来たり、消失と解除が重なったりしても他者の
    /// カーソルを pop しない）
    @State private var cursorPushed = false

    func body(content: Content) -> some View {
        content
            .scaleEffect(hovering ? 1.02 : 1.0)
            .onHover { inside in
                withAnimation(.easeOut(duration: 0.18)) {
                    hovering = inside
                }
                onHoverChange?(inside)
                if inside {
                    if !cursorPushed {
                        cursorPushed = true
                        NSCursor.pointingHand.push()
                    }
                } else if cursorPushed {
                    cursorPushed = false
                    NSCursor.pop()
                }
            }
            .onDisappear {
                if hovering {
                    hovering = false
                    onHoverChange?(false)
                }
                if cursorPushed {
                    cursorPushed = false
                    NSCursor.pop()
                }
            }
    }
}

extension View {
    /// クリック可能な要素へホバー反応（内側の枠＋明度＋手形カーソル。
    /// 拡大・影は無く、隣接要素に被らない）を付ける
    func juiceHover(cornerRadius: CGFloat = 12, scales: Bool = false) -> some View {
        modifier(JuiceHover(cornerRadius: cornerRadius, scales: scales))
    }

    /// 曲タイル／サムネイル専用: 枠なし・1.02倍拡大。
    /// 最前面化（zIndex）はグリッドのセル直付けで呼び出し側が
    /// 行う（onHoverChange でホバー中のセル ID を受け取る）
    func juiceHoverTile(onHoverChange: ((Bool) -> Void)? = nil) -> some View {
        modifier(JuiceHoverTile(onHoverChange: onHoverChange))
    }

    /// 行全体など、背景の明度変化だけで示すホバー反応
    /// （juiceSurface の淡い地を敷く。枠と拡大は付けない）
    func juiceHoverRow() -> some View {
        modifier(JuiceHoverRow())
    }
}

/// 行用のホバー: 行自身の地が juiceSurface に変わり、手形カーソルに
/// なる。地の変化は行の境界の内側だけで、隣にはみ出さない。
/// 行そのものがクリック対象の画面（お気に入り等）向け。
struct JuiceHoverRow: ViewModifier {
    @State private var hovering = false
    /// NSCursor.push 済みか。push/pop が常に対になるよう、
    /// 自分が push した分だけを pop する（onHover(false) が
    /// 先に来たり、消失と解除が重なったりしても他者の
    /// カーソルを pop しない）
    @State private var cursorPushed = false

    func body(content: Content) -> some View {
        content
            .background(hovering ? Color.juiceSurface : Color.clear)
            .animation(.easeOut(duration: 0.18), value: hovering)
            .onHover { inside in
                hovering = inside
                if inside {
                    if !cursorPushed {
                        cursorPushed = true
                        NSCursor.pointingHand.push()
                    }
                } else if cursorPushed {
                    cursorPushed = false
                    NSCursor.pop()
                }
            }
            .onDisappear {
                hovering = false
                if cursorPushed {
                    cursorPushed = false
                    NSCursor.pop()
                }
            }
    }
}
