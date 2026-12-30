// swift-tools-version: 6.0
import PackageDescription

// Everything of the iPhone and iPad app except its entry point (App/, built by project.yml). It also builds for macOS, so
// the tests and the pictures of the screens need no simulator.
let package = Package(
    name: "DeckPultDeck",
    platforms: [.iOS(.v17), .macOS(.v14)],
    products: [.library(name: "DeckUI", targets: ["DeckUI"])],
    dependencies: [
        .package(path: "../app-macos"),
        .package(url: "https://github.com/apple/swift-protobuf.git", exact: "1.44.0"),
    ],
    targets: [
        // The deck itself: pairing, the link to the computer, pages and their state, where everything goes. No views.
        .target(name: "DeckKit", dependencies: [
            .product(name: "DeckPultProtocol", package: "app-macos"),
            .product(name: "DeckPultWire", package: "app-macos"),
        ]),
        .target(name: "DeckUI", dependencies: ["DeckKit", .product(name: "DeckPultCore", package: "app-macos")]),
        .testTarget(name: "DeckKitTests", dependencies: [
            "DeckKit", "DeckUI",
            .product(name: "DeckPultProtocol", package: "app-macos"),
            .product(name: "DeckPultLink", package: "app-macos"),
            .product(name: "SwiftProtobuf", package: "swift-protobuf"),
        ]),
    ]
)
