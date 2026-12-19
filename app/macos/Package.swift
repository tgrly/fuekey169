// swift-tools-version:5.9
import PackageDescription
import Foundation

// FUEKEY169 macOS アプリ（フェーズ2）。
// SwiftUI シェル（FUEKEY169 ターゲット）+ C コアのブリッジ（CFuekeyCore）。
// .app バンドルの組み立ては build_app.sh が担う。
//
// SDL2 は Air 上の自前ビルド（~/fuekey169-build/sdl2-prefix）を参照する。
// 置き場所が違う環境では環境変数 FUEKEY169_SDL2_PREFIX で差し替える。
let sdl2Prefix = ProcessInfo.processInfo.environment["FUEKEY169_SDL2_PREFIX"]
    ?? (NSHomeDirectory() + "/fuekey169-build/sdl2-prefix")

let package = Package(
    name: "FUEKEY169",
    platforms: [
        .macOS(.v13)
    ],
    products: [
        .executable(name: "FUEKEY169", targets: ["FUEKEY169"])
    ],
    targets: [
        .target(
            name: "CFuekeyCore",
            path: "Sources/CFuekeyCore",
            publicHeadersPath: "include",
            cSettings: [
                // core_bridge.c と src_gen/ の各 .c が正本ヘッダを引ける
                // ようにする。SwiftPM はパッケージ外の検索パスを許可
                // しないため、build_app.sh が正本ヘッダを headers_gen/
                // へ、ソースを src_gen/ へ生成コピーする
                .headerSearchPath("headers_gen"),
                .define("HAVE_STB_VORBIS"),
                .define("HAVE_STB_TRUETYPE"),
                .unsafeFlags([
                    "-I\(sdl2Prefix)/include",
                    "-I\(sdl2Prefix)/include/SDL2",
                    // movie_avf.m は CFBridgingRetain/Release による
                    // 手動管理（MRC）前提で書かれているため ARC を切る
                    "-fno-objc-arc"
                ])
            ],
            linkerSettings: [
                .unsafeFlags([
                    "-L\(sdl2Prefix)/lib",
                    "-lSDL2"
                ]),
                // 動画BGA の AVFoundation バックエンド（movie_avf.m）用
                .linkedFramework("AVFoundation"),
                .linkedFramework("CoreMedia"),
                .linkedFramework("CoreVideo")
            ]
        ),
        .executableTarget(
            name: "FUEKEY169",
            dependencies: ["CFuekeyCore"],
            path: "Sources/FUEKEY169",
            linkerSettings: [
                // zidoeizo 生成映像（ZidoeizoEngine / ZidoeizoCanvas）用
                .linkedFramework("JavaScriptCore"),
                .linkedFramework("AVFoundation"),
                .linkedFramework("CoreMedia"),
                .linkedFramework("CoreVideo"),
                .linkedFramework("CoreText"),
                .linkedFramework("ImageIO")
            ]
        )
    ]
)
