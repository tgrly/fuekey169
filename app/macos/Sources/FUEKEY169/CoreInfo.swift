import CFuekeyCore
import Foundation

/// C コア（CFuekeyCore）への最小アクセス層。
/// フェーズ2土台では「リンクできて呼べる」ことの確認が目的で、
/// 返す値は実コアの定義（bms.h の BMS_LANE_COUNT 等）から来る。
enum CoreInfo {
    static var version: String {
        guard let cString = fuekey169_core_version() else { return "(unknown)" }
        return String(cString: cString)
    }

    static var laneCount: Int {
        Int(fuekey169_core_lane_count())
    }

    static var laneCountMax: Int {
        Int(fuekey169_core_lane_count_max())
    }
}
