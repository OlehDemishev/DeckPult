import CryptoKit
import Foundation
import Testing
@testable import DeckPultLayouts

/// The flasher with a shell script in place of esptool: it prints what esptool 5 prints and notes how it was called.
@MainActor
@Suite(.timeLimit(.minutes(1))) struct BoardFlasherTests {
    let folder = scratchFolder()
    let image = Data("bootloader, partitions, firmware".utf8)

    private var calls: [String] {
        ((try? String(contentsOf: folder.appending(path: "calls"), encoding: .utf8)) ?? "").split(separator: "\n").map(String.init)
    }

    private final class Holds { var values: [Bool] = [] }
    private let holds = Holds()

    private func flasher(chip: String = "ESP32-S3 (QFN56) (revision v0.2)", flash: String = "16MB", check: Int = 0,
                         write: String = "echo 'Hash of data verified.'", sha: String? = nil,
                         known: Set<String> = []) throws -> BoardFlasher {
        let tool = folder.appending(path: "esptool")
        try """
        #!/bin/sh
        echo "$*" >> '\(folder.path)/calls'
        case "$*" in
        *flash-id*)
          [ \(check) = 0 ] || { echo 'A fatal error occurred: Failed to connect' >&2; exit \(check); }
          echo 'Chip type:          \(chip)'
          echo 'MAC:                AA:bb:cc:dd:ee:0f'
          echo 'Detected flash size: \(flash)' ;;
        *write-flash*)
          echo 'Flash memory erased successfully in 3.1 seconds.'
          printf '\\r\\033[KWriting at 0x00000000 [░░]   0.0%% 0/400 bytes... \\n'
          printf '\\r\\033[KWriting at 0x00001000 [█░]  50.0%% 200/400 bytes... \\n'
          \(write) ;;
        esac
        """.write(to: tool, atomically: true, encoding: .utf8)
        try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: tool.path)
        try image.write(to: folder.appending(path: "b.bin"))
        let digest = sha ?? SHA256.hash(data: image).map { String(format: "%02x", $0) }.joined()
        try Data("""
        [{"id": "b", "name": "Board", "chip": "esp32s3", "flash_mb": 16, "file": "b.bin", "sha256": "\(digest)"}]
        """.utf8).write(to: folder.appending(path: "boards.json"))
        return BoardFlasher(images: BoardImages(folder: folder), esptool: tool, hold: { [holds] in holds.values.append($0) },
                            isKnown: { known.contains($0) })
    }

    private func install(_ flasher: BoardFlasher, replacing: String? = nil) async throws {
        await flasher.install(try #require(flasher.boards.first), port: "/dev/cu.test", replacing: replacing)
    }

    @Test func erasesAndWritesAfterTheCheck() async throws {
        let flasher = try flasher(write: "sleep 0.5; echo 'Hash of data verified.'")
        let board = try #require(flasher.boards.first)
        let job = Task { await flasher.install(board, port: "/dev/cu.test") }
        #expect(await eventually { flasher.state == .writing(0.5) })
        #expect(holds.values == [true])
        await job.value
        #expect(flasher.state == .done(deviceId: "dp-aabbccddee0f"))
        #expect(holds.values == [true, false])
        #expect(calls.count == 2)
        #expect(calls.first == "--port /dev/cu.test --after no-reset flash-id")
        #expect(calls.last == "--chip esp32s3 --port /dev/cu.test --baud 460800 --after hard-reset write-flash --erase-all 0x0 \(folder.path)/b.bin")
    }

    /// Whatever is wrong with the board, it is not erased, and the ports are given back.
    @Test(arguments: [
        ("ESP32-C3 (QFN32)", "16MB", 0, BoardFlasher.Problem.wrongChip),
        ("ESP32-S3 (QFN56)", "8MB", 0, .smallFlash),
        ("ESP32-S3 (QFN56)", "16MB", 2, .noAnswer),
        ("ESP32-S3 (QFN56)", "Unknown", 0, .noAnswer),
    ])
    func leavesAnUnsuitableBoardAlone(chip: String, flash: String, check: Int, problem: BoardFlasher.Problem) async throws {
        let flasher = try flasher(chip: chip, flash: flash, check: check)
        try await install(flasher)
        #expect(flasher.state == .failed(problem))
        #expect(!calls.contains { $0.contains("write-flash") })
        #expect(holds.values == [true, false])
    }

    @Test func asksBeforeItErasesAKnownDeck() async throws {
        let flasher = try flasher(known: ["dp-aabbccddee0f"])
        try await install(flasher)
        #expect(flasher.state == .knownDeck(deviceId: "dp-aabbccddee0f"))
        #expect(!calls.contains { $0.contains("write-flash") })
        #expect(calls.last?.contains("--after hard-reset") == true, "the deck goes back to its firmware")

        // The consent holds for that deck only.
        try await install(flasher, replacing: "dp-000000000000")
        #expect(flasher.state == .knownDeck(deviceId: "dp-aabbccddee0f"))
        try await install(flasher, replacing: "dp-aabbccddee0f")
        #expect(flasher.state == .done(deviceId: "dp-aabbccddee0f"))
    }

    @Test(arguments: ["exit 1", "true"])
    func reportsAnInterruptedWrite(write: String) async throws {
        let flasher = try flasher(write: write)
        try await install(flasher)
        #expect(flasher.state == .failed(.interrupted))
        flasher.reset()
        #expect(flasher.state == .idle)
    }

    @Test func damagedImageNeverReachesTheBoard() async throws {
        let flasher = try flasher(sha: String(repeating: "0", count: 64))
        try await install(flasher)
        #expect(flasher.state == .failed(.noImage))
        #expect(calls.isEmpty)
    }

    @Test func withoutToolOrImagesThereIsNothingToOffer() throws {
        _ = try flasher()
        #expect(BoardFlasher(images: BoardImages(folder: folder), esptool: nil, hold: { _ in }, isKnown: { _ in false }).boards.isEmpty)
        #expect(BoardImages(folder: nil).boards.isEmpty)
    }
}
