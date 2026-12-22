import DeckPultLink
import DeckPultProtocol
import Foundation
import Observation
import os

/// Sends a deck the firmware that came with the app (docs/FIRMWARE-UPDATE.md) and says how it went. Only when the user asks for it,
/// and only over USB. The deck checks the file and goes back by itself if the new firmware does not work.
@MainActor
@Observable
public final class FirmwareUpdater {
    public enum Problem: String, Sendable, CaseIterable {
        /// The file in the app is damaged, or the deck does not accept it.
        case refused
        /// The deck could not write it.
        case notWritten = "not_written"
        /// The cable or the deck went away while the firmware was sent, or the deck stopped answering.
        case interrupted
        /// The deck started its old firmware again.
        case wentBack = "went_back"
        /// Nothing was heard from the deck after its restart.
        case silent
    }

    public enum State: Sendable, Equatable {
        /// 0…1
        case sending(Double)
        /// Restarting, or running the new firmware but not yet for good.
        case restarting
        case done(version: String)
        case failed(Problem)

        public var isRunning: Bool {
            switch self {
            case .sending, .restarting: true
            case .done, .failed: false
            }
        }
    }

    public struct Timing: Sendable {
        /// An answer to one message. The last one takes longest: the deck reads the whole image back.
        public var answer: Duration
        /// From the restart to the deck's next Hello.
        public var restart: Duration
        /// The deck keeps a new firmware after 20 s (firmware/src/update/fw_trial.h); until then it can still go back.
        public var trial: Duration
        public init(answer: Duration = .seconds(20), restart: Duration = .seconds(60), trial: Duration = .seconds(25)) {
            self.answer = answer
            self.restart = restart
            self.trial = trial
        }
    }

    private static let log = Logger(subsystem: "org.deckpult.app", category: "firmware")
    static let chunkSize = 4096

    /// The latest update of each deck since the app started.
    public private(set) var states: [String: State] = [:]

    @ObservationIgnored private let registry: DeviceRegistry
    @ObservationIgnored private let library: FirmwareLibrary
    @ObservationIgnored private let timing: Timing
    @ObservationIgnored private var task: Task<Void, Never>?
    @ObservationIgnored private var runs: [String: Run] = [:]

    private final class Run {
        let file: FirmwareFile
        let link: LinkID
        /// The message waiting for an answer.
        var seq: UInt32 = 0
        var finishing = false
        var restarted = false
        var deadline: Task<Void, Never>?
        init(file: FirmwareFile, link: LinkID) {
            self.file = file
            self.link = link
        }
    }

    public init(registry: DeviceRegistry, library: FirmwareLibrary, timing: Timing = .init()) {
        self.registry = registry
        self.library = library
        self.timing = timing
    }

    public func start() {
        guard task == nil else { return }
        let stream = registry.events()
        task = Task { [weak self] in
            for await event in stream {
                guard let self else { return }
                self.handle(event)
            }
        }
    }

    public func stop() {
        task?.cancel()
        task = nil
        for run in runs.values { run.deadline?.cancel() }
        runs.removeAll()
    }

    public struct Offer: Sendable, Equatable {
        public var version: String
        /// Updates go over a cable only.
        public var needsUSB: Bool
    }

    /// The newer firmware the app has for this connected deck.
    public func offer(for deviceId: String) -> Offer? {
        guard let device = registry.devices.first(where: { $0.id == deviceId }),
              device.hello.capabilities.firmwareUpdate,
              let entry = library.entries[device.hello.boardID],
              let new = FirmwareVersion(entry.version), let old = FirmwareVersion(device.hello.firmwareVersion), new > old
        else { return nil }
        return Offer(version: entry.version, needsUSB: !device.links.contains(.usb))
    }

    public func update(_ deviceId: String) {
        guard runs[deviceId] == nil, let offer = offer(for: deviceId), !offer.needsUSB,
              let board = registry.devices.first(where: { $0.id == deviceId })?.hello.boardID,
              let link = registry.bestLinkID(for: deviceId)  // USB is the best kind
        else { return }
        guard let file = library.file(for: board) else {
            Self.log.error("the firmware file for \(board, privacy: .public) is damaged")
            states[deviceId] = .failed(.refused)
            return
        }
        let run = Run(file: file, link: link)
        runs[deviceId] = run
        states[deviceId] = .sending(0)
        Self.log.notice("sending firmware \(file.header.version, privacy: .public) to \(deviceId, privacy: .public)")
        send(.firmwareBegin(.with { $0.header = file.header.bytes }), run, deviceId)
    }

    // MARK: - One update

    private func handle(_ event: RegistryEvent) {
        switch event {
        case .message(let message):
            guard let run = runs[message.deviceId], !run.restarted, message.linkID == run.link else { return }
            switch message.envelope.body {
            case .firmwareStatus(let status): answered(status, run, message.deviceId)
            case .error(let error) where error.inReplyTo == run.seq: end(message.deviceId, .failed(.refused))
            default: break
            }
        case .linkDown(let deviceId, let link):
            guard let run = runs[deviceId] else { return }
            if run.restarted {
                // Power lost during the trial means the old firmware, so nothing is certain before the next Hello.
                if !registry.devices.contains(where: { $0.id == deviceId }) { wait(timing.restart, run, deviceId, then: .failed(.silent)) }
                return
            }
            guard link == run.link else { return }
            // The answer to the last message can get lost in the restart it announces.
            if run.finishing { restarting(run, deviceId) } else { end(deviceId, .failed(.interrupted)) }
        case .linkUp(let deviceId, _, let hello):
            guard let run = runs[deviceId], run.restarted else { return }
            guard hello.firmwareVersion == run.file.header.version else { return end(deviceId, .failed(.wentBack)) }
            wait(timing.trial, run, deviceId, then: .done(version: hello.firmwareVersion))
        }
    }

    private func answered(_ status: DPFirmwareStatus, _ run: Run, _ deviceId: String) {
        switch status.state {
        case .restarting:
            restarting(run, deviceId)
        case .receiving where !run.finishing:
            let image = run.file.image
            let offset = Int(status.written)
            guard offset <= image.count else { return end(deviceId, .failed(.refused)) }
            states[deviceId] = .sending(Double(offset) / Double(image.count))
            if offset == image.count {
                run.finishing = true
                send(.firmwareFinish(.init()), run, deviceId)
            } else {
                let data = image.dropFirst(offset).prefix(Self.chunkSize)
                send(.firmwareChunk(.with {
                    $0.offset = status.written
                    $0.data = Data(data)
                }), run, deviceId)
            }
        default:
            Self.log.error("\(deviceId, privacy: .public) refused the firmware: problem \(status.problem.rawValue)")
            end(deviceId, .failed(status.problem == .flash || status.problem == .badImage ? .notWritten : .refused))
        }
    }

    private func restarting(_ run: Run, _ deviceId: String) {
        run.restarted = true
        states[deviceId] = .restarting
        wait(timing.restart, run, deviceId, then: .failed(.silent))
    }

    private func send(_ body: DPEnvelope.OneOf_Body, _ run: Run, _ deviceId: String) {
        do {
            run.seq = try registry.sendTracked(body, to: deviceId, over: [.usb], on: run.link).seq
            wait(timing.answer, run, deviceId, then: .failed(.interrupted))
        } catch {
            end(deviceId, .failed(.interrupted))
        }
    }

    private func wait(_ time: Duration, _ run: Run, _ deviceId: String, then state: State) {
        run.deadline?.cancel()
        run.deadline = Task { [weak self] in
            try? await Task.sleep(for: time)
            guard !Task.isCancelled else { return }
            self?.end(deviceId, state)
        }
    }

    private func end(_ deviceId: String, _ state: State) {
        guard let run = runs.removeValue(forKey: deviceId) else { return }
        run.deadline?.cancel()
        states[deviceId] = state
        Self.log.notice("firmware of \(deviceId, privacy: .public): \(String(describing: state), privacy: .public)")
    }
}
