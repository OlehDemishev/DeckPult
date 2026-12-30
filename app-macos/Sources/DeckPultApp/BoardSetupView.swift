import DeckPultCore
import DeckPultLayouts
import DeckPultLink
import SwiftUI

/// Puts DeckPult on a new board: which board, which port, what is lost, then the progress.
struct BoardSetupView: View {
    let model: AppModel
    let dismiss: () -> Void

    @State private var boardId = ""
    @State private var port = ""
    /// The ports without a deck, looked up once a second.
    @State private var ports: [String] = []

    private var strings: Strings { model.strings }
    private var flasher: BoardFlasher { model.flasher }
    private var board: BoardImages.Board? { flasher.boards.first { $0.id == boardId } }

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            switch flasher.state {
            case .idle: choice
            case .checking: running(strings["board.checking"], part: nil)
            case .erasing: running(strings["board.erasing"], part: nil)
            case .writing(let part): running(strings["board.writing", ["percent": String(Int(part * 100))]], part: part)
            case .knownDeck(let deviceId): known(deviceId)
            case .done(let deviceId): done(deviceId)
            case .failed(let problem): failed(problem)
            }
        }
        .padding(20)
        .frame(width: 440)
        .task {
            if boardId.isEmpty { boardId = flasher.boards.first?.id ?? "" }
            while !Task.isCancelled {
                ports = USBSerialMonitor.boardPorts().filter { !model.links.hasDeck(onPath: $0) }
                if !ports.contains(port), !flasher.state.isRunning { port = ports.first ?? "" }
                try? await Task.sleep(for: .seconds(1))
            }
        }
    }

    @ViewBuilder private var choice: some View {
        text(strings["board.explain"])
        Picker(strings["board.which"], selection: $boardId) {
            ForEach(flasher.boards) { Text($0.name).tag($0.id) }
        }
        .pickerStyle(.radioGroup)
        text(strings["board.cable"]).foregroundStyle(.secondary)
        if ports.isEmpty {
            HStack(spacing: 8) {
                ProgressView().controlSize(.small)
                text(strings["board.waiting"])
            }
            // Some makers' programs show no port at all until then.
            text(strings["board.boot_button"]).foregroundStyle(.secondary)
        } else {
            Picker(strings["board.port"], selection: $port) {
                ForEach(ports, id: \.self) { Text($0.replacing("/dev/cu.", with: "")).tag($0) }
            }
        }
        Label { text(strings["board.warning"]) } icon: { Image(systemName: "exclamationmark.triangle").foregroundStyle(.orange) }
        buttons {
            Button(strings["board.install"]) { install() }
                .keyboardShortcut(.defaultAction)
                .disabled(board == nil || port.isEmpty)
        }
    }

    @ViewBuilder private func running(_ title: String, part: Double?) -> some View {
        if let part { ProgressView(value: part) { Text(title) } } else { ProgressView { Text(title) }.frame(maxWidth: .infinity) }
        text(strings["board.keep_cable"]).foregroundStyle(.secondary)
    }

    @ViewBuilder private func known(_ deviceId: String) -> some View {
        Label { text(strings["board.known", ["name": model.name(of: deviceId)]]) } icon: {
            Image(systemName: "exclamationmark.triangle").foregroundStyle(.orange)
        }
        buttons { Button(strings["board.replace"], role: .destructive) { install(replacing: deviceId) }.disabled(port.isEmpty) }
    }

    @ViewBuilder private func done(_ deviceId: String) -> some View {
        let connected = model.links.registry.devices.contains { $0.id == deviceId }
        Label(strings[connected ? "board.connected" : "board.done"], systemImage: "checkmark.circle").foregroundStyle(.green)
        if connected {
            text(strings["board.next"])
        } else {
            text(strings["board.replug"])
        }
        HStack {
            Spacer()
            if connected {
                Button(strings["common.close"], action: dismiss)
                Button(strings["shell.editor.edit_deck"]) {
                    model.openEditor(selecting: deviceId)
                    dismiss()
                }
                .keyboardShortcut(.defaultAction)
            } else {
                Button(strings["common.close"], action: dismiss).keyboardShortcut(.defaultAction)
            }
        }
    }

    @ViewBuilder private func failed(_ problem: BoardFlasher.Problem) -> some View {
        Label { text(strings["board.failed.\(problem.rawValue)"]) } icon: {
            Image(systemName: "exclamationmark.triangle").foregroundStyle(.orange)
        }
        if problem == .noAnswer || problem == .interrupted { text(strings["board.boot_button"]) }
        buttons { Button(strings["board.again"]) { flasher.reset() }.keyboardShortcut(.defaultAction) }
    }

    private func text(_ value: String) -> some View { Text(value).fixedSize(horizontal: false, vertical: true) }

    private func buttons(@ViewBuilder _ action: () -> some View) -> some View {
        HStack {
            Spacer()
            Button(strings["common.cancel"], action: dismiss).keyboardShortcut(.cancelAction)
            action()
        }
    }

    private func install(replacing: String? = nil) {
        guard let board, !port.isEmpty else { return }
        let port = port
        Task { await model.flasher.install(board, port: port, replacing: replacing) }
    }
}
