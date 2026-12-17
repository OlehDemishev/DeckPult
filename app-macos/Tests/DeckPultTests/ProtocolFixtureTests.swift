import DeckPultProtocol
import Foundation
import SwiftProtobuf
import Testing

/// Golden messages from `tests/protocol-fixtures/` (see its README).
enum Fixtures {
    static let root = URL(filePath: #filePath)
        .deletingLastPathComponent()  // DeckPultTests
        .deletingLastPathComponent()  // Tests
        .deletingLastPathComponent()  // app-macos
        .deletingLastPathComponent()  // repo root
        .appending(path: "tests/protocol-fixtures")

    /// Fixture names without extension, e.g. "hello".
    static let names: [String] = {
        let pb = root.appending(path: "pb")
        let files = (try? FileManager.default.contentsOfDirectory(at: pb, includingPropertiesForKeys: nil)) ?? []
        return files.filter { $0.pathExtension == "pb" }
            .map { $0.deletingPathExtension().lastPathComponent }
            .sorted()
    }()

    static func data(_ name: String, _ ext: String) throws -> Data {
        try Data(contentsOf: root.appending(path: "\(ext)/\(name).\(ext)"))
    }
}

@Suite struct ProtocolFixtureTests {
    @Test func fixturesExist() {
        #expect(!Fixtures.names.isEmpty, "no .pb fixtures found in \(Fixtures.root.path)")
    }

    @Test(arguments: Fixtures.names)
    func binaryRoundTrip(_ name: String) throws {
        let bytes = try Fixtures.data(name, "pb")
        let message = try DPEnvelope(serializedBytes: bytes)
        let reencoded: Data = try message.serializedBytes()
        #expect(reencoded == bytes)
    }

    @Test(arguments: Fixtures.names)
    func jsonMatchesBinary(_ name: String) throws {
        let fromBinary = try DPEnvelope(serializedBytes: Fixtures.data(name, "pb"))
        let fromJSON = try DPEnvelope(jsonUTF8Data: Fixtures.data(name, "json"))
        #expect(fromJSON == fromBinary)
    }
}
