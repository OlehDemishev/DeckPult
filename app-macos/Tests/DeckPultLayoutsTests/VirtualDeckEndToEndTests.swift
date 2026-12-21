import DeckPultLayouts
import DeckPultProtocol
import Foundation
import Testing
import os

@testable import DeckPultLink

/// The real virtual deck (tools/virtual-deck) behind a pseudo terminal, opened like a USB port: a layout with icons goes
/// out, then a second computer (an empty data folder) reads it back. Needs Node and `npm ci` in tools/virtual-deck;
/// skipped otherwise. Only the pseudo terminal's path is opened, never a real port.
@MainActor
@Suite(.serialized, .timeLimit(.minutes(2))) struct VirtualDeckEndToEndTests {
    nonisolated static let deckFolder = repoRoot.appending(path: "tools/virtual-deck")
    nonisolated static let deviceId = "dp-0a1b2c3d4e5f"

    /// `node` from PATH, else the usual Homebrew places.
    nonisolated static var node: URL? {
        let path = ProcessInfo.processInfo.environment["PATH"] ?? ""
        let folders = path.split(separator: ":").map(String.init)
            + ["/opt/homebrew/bin", "/opt/homebrew/opt/node@22/bin", "/usr/local/bin"]
        for folder in folders where FileManager.default.isExecutableFile(atPath: "\(folder)/node") {
            return URL(filePath: "\(folder)/node")
        }
        return nil
    }

    nonisolated static var available: Bool {
        node != nil && FileManager.default.fileExists(atPath: deckFolder.appending(path: "node_modules/.bin/tsc").path)
    }

    /// The virtual deck process and what it printed.
    final class DeckProcess: @unchecked Sendable {
        let process = Process()
        private let output = OSAllocatedUnfairLock(initialState: "")

        /// Builds the virtual deck and starts it. The build takes seconds on a slow machine, and every test that runs on the
        /// main actor at the same time would miss its deadlines if this one waited for it there.
        static func start(node: URL) async throws -> DeckProcess {
            let tsc = VirtualDeckEndToEndTests.deckFolder.appending(path: "node_modules/.bin/tsc")
            let build = Process()
            build.executableURL = node
            build.arguments = [tsc.path, "-p", "tsconfig.build.json"]
            build.currentDirectoryURL = VirtualDeckEndToEndTests.deckFolder
            let status = try await withCheckedThrowingContinuation { continuation in
                build.terminationHandler = { continuation.resume(returning: $0.terminationStatus) }
                do { try build.run() } catch {
                    build.terminationHandler = nil
                    continuation.resume(throwing: error)
                }
            }
            guard status == 0 else { throw POSIXError(.ENOEXEC) }
            return try DeckProcess(node: node)
        }

        private init(node: URL) throws {
            process.executableURL = node
            process.arguments = ["dist/bin/deck.js", "--pty", "--board", "lcdwiki-es3c35p",
                                 "--device-id", VirtualDeckEndToEndTests.deviceId]
            process.currentDirectoryURL = VirtualDeckEndToEndTests.deckFolder
            let pipe = Pipe()
            process.standardOutput = pipe
            process.standardError = pipe
            pipe.fileHandleForReading.readabilityHandler = { [output] handle in
                let text = String(decoding: handle.availableData, as: UTF8.self)
                output.withLock { $0 += text }
            }
            try process.run()
        }

        var text: String { output.withLock { $0 } }

        /// The pseudo terminal the deck printed ("pty: /dev/ttys012").
        func ptyPath() async -> String? {
            let deadline = ContinuousClock.now + .seconds(20)
            while ContinuousClock.now < deadline {
                if let line = text.split(separator: "\n").first(where: { $0.hasPrefix("pty: ") }) {
                    return String(line.dropFirst(5))
                }
                try? await Task.sleep(for: .milliseconds(20))
            }
            return nil
        }

        func stop() {
            if process.isRunning { process.terminate() }
        }
    }

    /// One computer: its own registry, USB manager, data folder and sync engine.
    @MainActor
    final class Computer {
        let registry = DeviceRegistry(identity: testIdentity)
        let manager: USBManager
        let folder = scratchFolder()
        let store: DocumentStore
        let sync: LayoutSync

        init(records: [DeckRecord] = [], icons: [Data] = []) {
            manager = USBManager(registry: registry, policy: .init(retry: .milliseconds(200), reopenDelay: .milliseconds(100)))
            store = DocumentStore(root: folder)
            for record in records { try! store.save(record) }
            for icon in icons { _ = try! store.putIcon(icon) }
            sync = LayoutSync(store: store, registry: registry)
            sync.start()
        }

        func open(_ path: String) { manager.portAppeared(id: 1, path: path) }

        func close() {
            manager.stop()
            sync.stop()
            try? FileManager.default.removeItem(at: folder)
        }

        var status: SyncStatus { sync.status(VirtualDeckEndToEndTests.deviceId) }
    }

    @Test(.enabled(if: available, "needs Node and npm ci in tools/virtual-deck"))
    func sendAndReadBackOverAPseudoTerminal() async throws {
        let deck = try await DeckProcess.start(node: try #require(Self.node))
        defer { deck.stop() }
        let path = try #require(await deck.ptyPath())

        let pages = twoPages(icons: [bigIcon.key, smallIcon.key])
        let layout = LayoutDocument(layoutId: ourId, startPageId: "home", pages: pages)
        let first = Computer(records: [DeckRecord(deviceId: Self.deviceId, layout: layout, edited: true, sendRequested: true)],
                             icons: [bigIcon.value, smallIcon.value])
        first.open(path)
        #expect(await eventually(timeout: .seconds(20)) {
            first.status.state == .synced && first.sync.deckLayoutState(Self.deviceId)?.missingIcons.isEmpty == true
        }, "deck output:\n\(deck.text)")
        #expect(first.store.loadDecks()[Self.deviceId]?.syncedRevision == 1)
        #expect(deck.text.contains("layout \(ourId) revision 1 active (2 pages)"))
        first.close()
        #expect(await eventually { first.registry.devices.isEmpty })

        // A second computer with nothing stored reads the layout and its icons back.
        let second = Computer()
        defer { second.close() }
        second.open(path)
        #expect(await eventually(timeout: .seconds(20)) {
            second.status.state == .synced && second.store.hasIcon(bigIcon.key) && second.store.hasIcon(smallIcon.key)
        }, "deck output:\n\(deck.text)")
        let pulled = try #require(second.store.loadDecks()[Self.deviceId]?.layout)
        #expect(pulled.layoutId == ourId)
        #expect(pulled.revision == 1)
        #expect(pulled.startPageId == "home")
        #expect(pulled.pages == pages)
        #expect(second.store.icon(bigIcon.key) == bigIcon.value)
    }
}
