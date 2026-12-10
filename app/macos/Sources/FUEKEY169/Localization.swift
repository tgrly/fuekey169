import CFuekeyCore
import Combine
import Foundation

/// 表示言語のローカライズ。翻訳表の正本は C コアの i18n
/// （src/library/i18n.c）ひとつだけで、ここはその薄いラッパ。
/// ルールは Miyoo版（design.md §20）の引き継ぎ:
///   - 対象は日本語で書かれている UI 文言だけ。元々英語の文言と
///     譜面データ（タイトル/アーティスト/ジャンル）は対象外
///   - キーは日本語の原文。日本語選択時と表に無い文字列は
///     原文をそのまま返す
///   - 言語の並びは English → 简体中文 → 日本語 → 한국어、
///     表示名は各言語自身の表記（endonym）。既定は日本語
func L(_ jp: String) -> String {
    // fuekey169_tr は日本語選択時と表に無い文字列で入力ポインタを
    // そのまま返す。Swift String → CChar ポインタのブリッジ用
    // 一時バッファは呼び出し中しか生きていないため、戻り値を
    // 呼び出し後に読むと、リテラルでない文字列（引数経由等）が
    // 空文字になる（2026-12-10 マニュアルの説明文が表示されない
    // 不具合の原因。実機の小テストで再現確認済み）。
    // withCString の中でのみポインタを扱い、入力と同一ポインタが
    // 返ってきたら原文をそのまま返す
    jp.withCString { cstr in
        guard let c = fuekey169_tr(cstr) else { return jp }
        if c == cstr { return jp }
        return String(cString: c)
    }
}

/// 書式付き版。原文に %d / %@ 等の書式指定を含むものに使う
/// （訳文も同じ書式指定を持つ。%d の引数は Int32 で渡すこと）
func Lf(_ jpFormat: String, _ args: CVarArg...) -> String {
    String(format: L(jpFormat), arguments: args)
}

/// 言語の表示名（その言語自身の表記）。lang は LANG_* の値
func languageName(_ lang: Int) -> String {
    guard let c = fuekey169_language_name(Int32(lang)) else { return "" }
    return String(cString: c)
}

/// 表示言語の即時反映のための観測可能な状態。AppearanceState と
/// 同じ作法: 正本は C コア config（AppSettings.language）で、
/// これはその SwiftUI 購読用の鏡像。AppSettings.setLanguage が
/// 保存と同時にここへも流し、RootView が購読することで、設定で
/// 切り替えた瞬間にアプリ全体の文言が切り替わる（Miyoo版と同じ
/// 即時反映。2026-12-10 本人指示で追加）
final class LanguageState: ObservableObject {
    static let shared = LanguageState()

    @Published private(set) var language: Int

    private init() {
        language = AppSettings.language
    }

    func update(language: Int) {
        if self.language != language {
            self.language = language
        }
    }

    /// config の現在値へ寄せる（起動時・画面遷移時の再読み込み用）
    func reload() {
        update(language: AppSettings.language)
    }
}
