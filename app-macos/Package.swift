// swift-tools-version: 6.0
import Foundation
import PackageDescription

// `swift run` starts a bare executable, not an .app bundle. macOS ends a process that uses CoreBluetooth without
// `NSBluetoothAlwaysUsageDescription` in its Info.plist, so the app's Info.plist is linked into the executable's
// `__TEXT,__info_plist` section, where `Bundle.main` (and the system) read it. The absolute path keeps the flag
// independent of the linker's working directory.
let infoPlist = URL(fileURLWithPath: #filePath).deletingLastPathComponent()
    .appendingPathComponent("Support/DeckPult-Info.plist").path

let package = Package(
    name: "DeckPult",
    platforms: [.macOS(.v14), .iOS(.v17)],
    products: [
        .library(name: "DeckPultProtocol", targets: ["DeckPultProtocol"]),
        // For app-ios: what the iPhone and iPad app shares with this one.
        .library(name: "DeckPultWire", targets: ["DeckPultWire"]),
        .library(name: "DeckPultCore", targets: ["DeckPultCore"]),
        .library(name: "DeckPultLink", targets: ["DeckPultLink"]),
        .library(name: "DeckPultLayouts", targets: ["DeckPultLayouts"]),
        .executable(name: "DeckPult", targets: ["DeckPultApp"]),
    ],
    dependencies: [
        // Exact: scripts/gen-proto.sh builds protoc-gen-swift from this package, so it pins the generated code too.
        .package(url: "https://github.com/apple/swift-protobuf.git", exact: "1.44.0"),
    ],
    targets: [
        .target(
            name: "DeckPultProtocol",
            dependencies: [.product(name: "SwiftProtobuf", package: "swift-protobuf")]
        ),
        // Platform-neutral logic (i18n). The string catalogs are copied in from ../i18n at build time.
        .target(
            name: "DeckPultCore",
            plugins: ["BundleI18n"]
        ),
        // Size limits, handshake and encryption of the Wi-Fi link, for both of its ends.
        .target(name: "DeckPultWire"),
        // Links to decks (USB, Bluetooth, Wi-Fi): framing, encryption, sessions, device registry.
        // No UI; everything that can run without hardware is covered by DeckPultLinkTests.
        .target(
            name: "DeckPultLink",
            dependencies: [
                "DeckPultProtocol",
                "DeckPultWire",
                .product(name: "SwiftProtobuf", package: "swift-protobuf"),
            ],
            linkerSettings: [.linkedFramework("IOKit"), .linkedFramework("CoreBluetooth")]
        ),
        // Layouts and icons: the files, the sync with decks (docs/EDITOR.md) and the editor bridge. No UI, no WebKit.
        .target(
            name: "DeckPultLayouts",
            dependencies: [
                "DeckPultLink",
                "DeckPultProtocol",
                .product(name: "SwiftProtobuf", package: "swift-protobuf"),
            ]
        ),
        // The editor window: WKWebView, the deckpult://editor/ scheme and the bundled editor (editor/dist, copied in by
        // the BundleEditor plugin when it was built).
        .target(
            name: "DeckPultEditorHost",
            dependencies: ["DeckPultLayouts"],
            linkerSettings: [.linkedFramework("WebKit")],
            plugins: ["BundleEditor"]
        ),
        .executableTarget(
            name: "DeckPultApp",
            dependencies: ["DeckPultCore", "DeckPultLink", "DeckPultLayouts", "DeckPultEditorHost", "DeckPultProtocol"],
            linkerSettings: [
                .unsafeFlags(["-Xlinker", "-sectcreate", "-Xlinker", "__TEXT", "-Xlinker", "__info_plist",
                              "-Xlinker", infoPlist]),
            ]
        ),
        .plugin(name: "BundleI18n", capability: .buildTool()),
        .plugin(name: "BundleEditor", capability: .buildTool()),
        .testTarget(
            name: "DeckPultTests",
            dependencies: [
                "DeckPultCore",
                "DeckPultProtocol",
                .product(name: "SwiftProtobuf", package: "swift-protobuf"),
            ]
        ),
        .testTarget(
            name: "DeckPultLayoutsTests",
            dependencies: [
                "DeckPultLayouts",
                "DeckPultLink",
                "DeckPultProtocol",
                .product(name: "SwiftProtobuf", package: "swift-protobuf"),
            ]
        ),
        .testTarget(
            name: "DeckPultEditorHostTests",
            dependencies: ["DeckPultEditorHost", "DeckPultLayouts", "DeckPultLink", "DeckPultProtocol"]
        ),
        .testTarget(
            name: "DeckPultLinkTests",
            dependencies: [
                "DeckPultLink",
                "DeckPultProtocol",
                .product(name: "SwiftProtobuf", package: "swift-protobuf"),
            ]
        ),
    ]
)
