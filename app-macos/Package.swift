// swift-tools-version: 6.0
import PackageDescription

let package = Package(
    name: "DeckPult",
    platforms: [.macOS(.v14)],
    products: [
        .library(name: "DeckPultProtocol", targets: ["DeckPultProtocol"]),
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
    ]
)
