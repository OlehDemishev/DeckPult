import CryptoKit
import Foundation
import Observation
import os

/// The complete firmware for new boards that came with the app (`scripts/build-board-images.sh`): unlike the update
/// files these also hold the bootloader and the partition table, and replace everything on the board.
public struct BoardImages: Sendable {
    public struct Board: Sendable, Equatable, Identifiable, Codable {
        public var id: String
        public var name: String
        /// As esptool names it: "esp32s3".
        public var chip: String
        public var flashMB: Int
        var file: String
        var sha256: String

        enum CodingKeys: String, CodingKey {
            case id, name, chip, file, sha256
            case flashMB = "flash_mb"
        }
    }

    public let boards: [Board]
    let folder: URL?

    /// No folder, no boards: a build without them is fine.
    public init(folder: URL?) {
        let data = folder.flatMap { try? Data(contentsOf: $0.appending(path: "boards.json", directoryHint: .notDirectory)) }
        boards = data.flatMap { try? JSONDecoder().decode([Board].self, from: $0) } ?? []
        self.folder = folder
    }

    /// The image, if it is there and whole.
    func image(for board: Board) -> URL? {
        guard let url = folder?.appending(path: board.file, directoryHint: .notDirectory), let data = try? Data(contentsOf: url),
              SHA256.hash(data: data).map({ String(format: "%02x", $0) }).joined() == board.sha256
        else { return nil }
        return url
    }
}

/// Puts DeckPult on a new board with esptool (D-043): asks the board what it is, then erases it and writes the image.
@MainActor
@Observable
public final class BoardFlasher {
    public enum Problem: String, Sendable, CaseIterable {
        /// The board does not answer: not in download mode, or another program holds the port.
        case noAnswer = "no_answer"
        case wrongChip = "wrong_chip"
        case smallFlash = "small_flash"
        /// Nothing in the app to write, or the file is damaged.
        case noImage = "no_image"
        case interrupted
    }

    public enum State: Sendable, Equatable {
        case idle
        case checking
        /// This board already is one of the user's decks; `install` with `replacing` goes on.
        case knownDeck(deviceId: String)
        case erasing
        case writing(Double)
        case done(deviceId: String)
        case failed(Problem)

        public var isRunning: Bool {
            switch self {
            case .checking, .erasing, .writing: true
            default: false
            }
        }
    }

    /// What esptool says about a board.
    struct Report: Equatable {
        var chip: String
        var flashMB: Int
        var deviceId: String

        init?(_ text: String) {
            guard let chip = text.firstMatch(of: /Chip type:\s+(ESP32[-A-Z0-9]*)/)?.1,
                  let mac = text.firstMatch(of: /MAC:\s+((?:[0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2})\s/)?.1,
                  let flash = text.firstMatch(of: /Detected flash size:\s+(\d+)MB/).flatMap({ Int($0.1) })
            else { return nil }
            self.chip = chip.lowercased().replacing("-", with: "")
            flashMB = flash
            // The firmware makes its id from the same address.
            deviceId = "dp-" + mac.lowercased().replacing(":", with: "")
        }
    }

    private static let log = Logger(subsystem: "org.deckpult.app", category: "board-flasher")

    public let boards: [BoardImages.Board]
    public private(set) var state: State = .idle
    @ObservationIgnored private let images: BoardImages
    @ObservationIgnored private let esptool: URL?
    @ObservationIgnored private let hold: @MainActor (Bool) -> Void
    @ObservationIgnored private let isKnown: @MainActor (String) -> Bool

    /// - Parameters:
    ///   - hold: keeps the app itself off the serial ports (true) and lets it look at them again (false).
    ///   - isKnown: whether a deck with this id has been used with this Mac.
    public init(images: BoardImages, esptool: URL?, hold: @escaping @MainActor (Bool) -> Void,
                isKnown: @escaping @MainActor (String) -> Bool) {
        self.images = images
        self.esptool = esptool
        self.hold = hold
        self.isKnown = isKnown
        boards = esptool == nil ? [] : images.boards
    }

    /// The app's own esptool; for a development build PlatformIO's.
    public nonisolated static func findEsptool(app: URL? = PluginHostProcess.appBundle) -> URL? {
        let url = app?.appending(path: "Contents/Helpers/esptool")
            ?? FileManager.default.homeDirectoryForCurrentUser.appending(path: ".platformio/penv/bin/esptool")
        return FileManager.default.isExecutableFile(atPath: url.path) ? url : nil
    }

    public func reset() {
        if !state.isRunning { state = .idle }
    }

    /// Erases the board on `port` and installs DeckPult.
    /// - Parameter replacing: the deck the user agreed to erase, after `knownDeck`.
    public func install(_ board: BoardImages.Board, port: String, replacing: String? = nil) async {
        guard !state.isRunning else { return }
        state = .checking
        guard let image = images.image(for: board) else {
            state = .failed(.noImage)
            return
        }
        hold(true)
        defer { hold(false) }
        // The app's own channel may still be closing the port.
        try? await Task.sleep(for: .milliseconds(300))

        // Reads only. Nothing is erased before the board has proved to be the chosen kind.
        let found = await run(["--port", port, "--after", "no-reset", "flash-id"], timeout: .seconds(40))
        guard let found, found.status == 0, let report = Report(found.text) else {
            state = .failed(.noAnswer)
            return
        }
        let refusal: State? = if report.chip != board.chip {
            .failed(.wrongChip)
        } else if report.flashMB < board.flashMB {
            .failed(.smallFlash)
        } else if isKnown(report.deviceId), replacing != report.deviceId {
            .knownDeck(deviceId: report.deviceId)
        } else {
            nil
        }
        if let refusal {
            // Back to its own firmware: the check left it waiting in its loader.
            _ = await run(["--port", port, "--after", "hard-reset", "read-mac"], timeout: .seconds(40))
            state = refusal
            return
        }

        state = .erasing
        let written = await run(["--chip", board.chip, "--port", port, "--baud", "460800", "--after", "hard-reset",
                                 "write-flash", "--erase-all", "0x0", image.path], timeout: .seconds(600)) { [weak self] text in
            guard let part = Self.progress(in: text) else { return }
            Task { @MainActor in self?.wrote(part) }
        }
        // esptool compares what is on the board with the file before it says so.
        guard let written, written.status == 0, written.text.contains("Hash of data verified") else {
            state = .failed(.interrupted)
            return
        }
        state = .done(deviceId: report.deviceId)
    }

    /// "Writing at 0x00010000 [███░░░]  12.3% 4096/33000 bytes..." -> 0.123, the last one in `text`.
    nonisolated static func progress(in text: String) -> Double? {
        guard let last = text.matches(of: /(\d+\.\d)%/).last, let percent = Double(String(last.1)) else { return nil }
        return percent / 100
    }

    private func wrote(_ part: Double) {
        switch state {
        case .erasing: state = .writing(part)
        case .writing(let before) where part > before: state = .writing(part)
        default: break
        }
    }

    private func run(_ arguments: [String], timeout: Duration,
                     onText: (@Sendable (String) -> Void)? = nil) async -> ProcessRunner.Output? {
        guard let esptool else { return nil }
        var environment = ProcessInfo.processInfo.environment
        environment["TERM"] = "dumb"  // whole lines, no cursor movement
        environment["PYTHONUNBUFFERED"] = "1"
        do {
            let output = try await ProcessRunner.run(
                esptool, arguments, environment: environment, mergeErrors: true, timeout: timeout, maxOutput: 1024 * 1024,
                onOutput: { data in onText?(String(decoding: data, as: UTF8.self)) })
            if output.status != 0 {
                Self.log.error("esptool ended with \(output.status): \(output.text.suffix(600), privacy: .public)")
            }
            return output
        } catch {
            Self.log.error("esptool: \(String(describing: error), privacy: .public)")
            return nil
        }
    }
}
