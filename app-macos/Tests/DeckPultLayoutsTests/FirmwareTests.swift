import CryptoKit
import DeckPultProtocol
import Foundation
import Testing

@testable import DeckPultLayouts
@testable import DeckPultLink

/// An update file as scripts/sign-firmware.py makes it.
func updateFile(board: String = "lcdwiki-es3c35p", version: String, image: Data, key: P256.Signing.PrivateKey) -> Data {
    func padded(_ text: String, _ size: Int) -> Data { Data(text.utf8) + Data(count: size - text.utf8.count) }
    func number(_ value: Int) -> Data { Data((0..<4).map { UInt8(value >> (8 * $0) & 0xff) }) }
    let header = Data("DPFW".utf8) + number(1) + number(image.count) + padded(board, 48) + padded(version, 24)
        + Data(SHA256.hash(data: image)) + Data(count: 12)
    return header + (try! key.signature(for: header).rawRepresentation) + image
}

private let testImage = Data((0..<10_000).map { UInt8(truncatingIfNeeded: $0 &* 31 &+ $0 / 256) })

@MainActor
@Suite("Firmware update", .timeLimit(.minutes(1))) struct FirmwareTests {
    /// The updater, a registry and a deck whose answers the test chooses.
    @MainActor final class Rig {
        let registry = DeviceRegistry(identity: testIdentity, autoTick: false)
        let folder = scratchFolder()
        let updater: FirmwareUpdater
        let deck = FakeDeck()
        var image = Data()
        var begun = 0
        /// Answers message number n (from 0) with this instead of the right answer; nil = no answer.
        var instead: [Int: DPFirmwareStatus?] = [:]
        var onFinish: (() -> Void)?

        init(version: String = "0.4.0", timing: FirmwareUpdater.Timing = .init(trial: .milliseconds(150)), damaged: Bool = false,
             kind: LinkKind = .usb) {
            var file = updateFile(version: version, image: testImage, key: .init())
            if damaged { file[file.count - 1] ^= 1 }
            try! file.write(to: folder.appending(path: "a.dpfw"))
            try! Data("junk".utf8).write(to: folder.appending(path: "b.dpfw"))
            updater = FirmwareUpdater(registry: registry, library: FirmwareLibrary(folder: folder), timing: timing)
            updater.start()
            deck.hello.capabilities.firmwareUpdate = true
            var count = 0
            deck.intercept = { [weak self] envelope, link in
                guard let self else { return true }
                var status = DPFirmwareStatus.with { $0.state = .receiving }
                switch envelope.body {
                case .firmwareBegin: self.begun += 1; self.image = Data(); count = 0
                case .firmwareChunk(let chunk):
                    #expect(Int(chunk.offset) == self.image.count && (1...4096).contains(chunk.data.count))
                    self.image.append(chunk.data)
                case .firmwareFinish: status.state = .restarting
                default: return true
                }
                status.written = UInt32(self.image.count)
                defer { count += 1 }
                if let other = self.instead[count] {
                    if let other { self.answer(other, link) }
                    return false
                }
                self.answer(status, link)
                if status.state == .restarting { self.onFinish?() }
                return false
            }
            deck.connect(registry, kind: kind)
        }

        func answer(_ status: DPFirmwareStatus, _ link: FakeDeck.Link) {
            link.seq += 1
            link.channel.deliver(.with { $0.seq = link.seq; $0.ack = link.lastReceived; $0.firmwareStatus = status })
        }

        func restart(version: String) {
            deck.disconnectAll()
            deck.hello.firmwareVersion = version
            deck.connect(registry, kind: .usb)
        }

        var state: FirmwareUpdater.State? { updater.states[deck.deviceId] }
        func ready() async -> Bool { await eventually { self.registry.devices.count == 1 } }
        func close() {
            updater.stop()
            try? FileManager.default.removeItem(at: folder)
        }
    }

    @Test func aGoodUpdate() async throws {
        let rig = Rig()
        defer { rig.close() }
        #expect(await rig.ready())
        #expect(rig.updater.offer(for: rig.deck.deviceId) == .init(version: "0.4.0", needsUSB: false))
        #expect(rig.begun == 0, "never by itself")
        rig.updater.update(rig.deck.deviceId)
        rig.updater.update(rig.deck.deviceId)  // a second click changes nothing
        #expect(await eventually { rig.state == .restarting })
        #expect(rig.image == testImage && rig.begun == 1)
        rig.restart(version: "0.4.0")
        #expect(await eventually { rig.registry.devices.first?.hello.firmwareVersion == "0.4.0" })
        #expect(await eventually { rig.state == .done(version: "0.4.0") })
        #expect(rig.updater.offer(for: rig.deck.deviceId) == nil)
    }

    @Test func theDeckGoesBackAtOnceOrDuringItsTrial() async throws {
        for late in [false, true] {
            let rig = Rig(timing: .init(trial: .seconds(30)))
            defer { rig.close() }
            #expect(await rig.ready())
            rig.updater.update(rig.deck.deviceId)
            #expect(await eventually { rig.state == .restarting })
            if late {
                rig.restart(version: "0.4.0")
                #expect(await eventually { rig.registry.devices.first?.hello.firmwareVersion == "0.4.0" })
                #expect(rig.state == .restarting, "not done before the deck keeps it")
            }
            rig.restart(version: "0.3.0")
            #expect(await eventually { rig.state == .failed(.wentBack) })
        }
    }

    @Test func aCablePulledDuringTheTrialIsNoSuccess() async throws {
        let rig = Rig(timing: .init(restart: .seconds(1), trial: .milliseconds(300)))
        defer { rig.close() }
        #expect(await rig.ready())
        rig.updater.update(rig.deck.deviceId)
        #expect(await eventually { rig.state == .restarting })
        rig.restart(version: "0.4.0")
        #expect(await eventually { rig.registry.devices.first?.hello.firmwareVersion == "0.4.0" })
        rig.deck.disconnectAll()
        #expect(await eventually { rig.state == .failed(.silent) })
    }

    @Test func refusalsAndLostLinks() async throws {
        func refused(_ problem: DPFirmwareProblem) -> DPFirmwareStatus { .with { $0.state = .refused; $0.problem = problem } }
        let answers: [(Int, DPFirmwareStatus?, FirmwareUpdater.Problem)] = [
            (0, refused(.badSignature), .refused), (0, refused(.wrongBoard), .refused), (2, refused(.flash), .notWritten),
            (4, refused(.badImage), .notWritten), (0, nil, .interrupted), (3, nil, .interrupted), (4, nil, .interrupted),
        ]
        for (index, answer, problem) in answers {
            // Short only where the answer is missing, and long enough for the next try on a busy computer.
            let rig = Rig(timing: answer == nil ? .init(answer: .seconds(2)) : .init())
            defer { rig.close() }
            #expect(await rig.ready())
            rig.instead[index] = .some(answer)
            rig.updater.update(rig.deck.deviceId)
            #expect(await eventually { rig.state == .failed(problem) }, "message \(index)")
            // The next try starts over and works.
            rig.instead = [:]
            rig.updater.update(rig.deck.deviceId)
            #expect(await eventually { rig.state == .restarting })
            #expect(rig.image == testImage)
        }
        let rig = Rig()
        defer { rig.close() }
        #expect(await rig.ready())
        rig.instead[2] = .some(nil)
        rig.updater.update(rig.deck.deviceId)
        #expect(await eventually { rig.image.count == 8192 })
        rig.deck.disconnectAll()  // the cable is pulled
        #expect(await eventually { rig.state == .failed(.interrupted) })
    }

    @Test func aLostLastAnswerAndADeckThatStaysAway() async throws {
        let rig = Rig(timing: .init(restart: .milliseconds(200)))
        defer { rig.close() }
        #expect(await rig.ready())
        rig.instead[4] = .some(nil)
        rig.updater.update(rig.deck.deviceId)
        #expect(await eventually { rig.deck.received.contains { if case .firmwareFinish = $0.body { true } else { false } } })
        rig.deck.disconnectAll()
        #expect(await eventually { rig.state == .failed(.silent) })
    }

    @Test func whatIsOffered() async throws {
        for (version, offered) in [("0.3.0", false), ("0.2.9", false), ("0.3.0-dev", false), ("0.3.1", true), ("0.10.0", true)] {
            let rig = Rig(version: version)
            defer { rig.close() }
            #expect(await rig.ready())
            #expect((rig.updater.offer(for: rig.deck.deviceId) != nil) == offered, "\(version)")
        }
        let wifi = Rig(kind: .wifi)
        defer { wifi.close() }
        #expect(await wifi.ready())
        #expect(wifi.updater.offer(for: wifi.deck.deviceId)?.needsUSB == true)
        wifi.updater.update(wifi.deck.deviceId)
        #expect(wifi.state == nil)
        let damaged = Rig(damaged: true)
        defer { damaged.close() }
        #expect(await damaged.ready())
        damaged.updater.update(damaged.deck.deviceId)
        #expect(damaged.state == .failed(.refused) && damaged.begun == 0)
        #expect(FirmwareLibrary(folder: nil).boards.isEmpty)
    }

    @Test func aDeckWithAnotherProtocolVersionIsUpdatedToo() async throws {
        let rig = Rig()
        defer { rig.close() }
        rig.deck.disconnectAll()
        #expect(await eventually { rig.registry.devices.isEmpty })
        rig.deck.hello.protocolVersion += 1
        rig.deck.connect(rig.registry, kind: .usb)
        #expect(await eventually { rig.registry.devices.first?.firmwareMismatch == true })
        rig.updater.update(rig.deck.deviceId)
        #expect(await eventually { rig.state == .restarting })
        #expect(rig.image == testImage)
    }

    @Test func versions() {
        for bad in ["", "1", "1.2", "1.2.", "1.2.3.4", "1.2.3x", "v1.2.3", "1..3", "1.2.123456", "-1.2.3", "1.+2.3"] {
            #expect(FirmwareVersion(bad) == nil, "\(bad)")
        }
        #expect(FirmwareVersion("1.9.9")! < FirmwareVersion("1.10.0-dev")!)
        #expect(FirmwareVersion("1.0.0-dev") == FirmwareVersion("1.0.0"))
    }
}
