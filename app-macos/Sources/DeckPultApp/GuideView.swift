import AppKit
import DeckPultCore
import DeckPultLink
import SwiftUI

/// The first run, step by step (D-043): a deck on the cable, Bluetooth, ready-made pages, what macOS will ask. No step is
/// needed to go on; each says when it is done.
struct GuideView: View {
    enum Step: Int, CaseIterable {
        case deck, bluetooth, pages, permissions
    }

    let model: AppModel
    let dismiss: () -> Void
    @State var step = Step.deck

    private var strings: Strings { model.strings }
    private var devices: [DeckDevice] { model.links.registry.devices }

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            VStack(alignment: .leading, spacing: 4) {
                Text(strings["guide.step", ["number": String(step.rawValue + 1), "count": String(Step.allCases.count)]])
                    .font(.callout).foregroundStyle(.secondary)
                Text(strings["guide.\(step).title"]).font(.title2.weight(.semibold))
            }
            .accessibilityElement(children: .combine)
            .accessibilityAddTraits(.isHeader)
            switch step {
            case .deck: deck
            case .bluetooth: bluetooth
            case .pages: pages
            case .permissions: permissions
            }
            Spacer(minLength: 0)
            Divider()
            HStack {
                if let previous = Step(rawValue: step.rawValue - 1) {
                    Button(strings["guide.back"]) { step = previous }
                }
                Spacer()
                if let next = Step(rawValue: step.rawValue + 1) {
                    Button(strings["guide.next"]) { step = next }.keyboardShortcut(.defaultAction)
                } else {
                    Button(strings["guide.done"], action: dismiss).keyboardShortcut(.defaultAction)
                }
            }
        }
        .padding(20)
        .frame(width: 560, height: 570)
    }

    @ViewBuilder private var deck: some View {
        text(strings["guide.deck.text"])
        if let device = devices.first {
            done(strings["guide.deck.connected", ["name": model.name(of: device.id)]])
        } else {
            waiting(strings["guide.deck.waiting"])
            if !model.flasher.boards.isEmpty {
                text(strings["guide.deck.new"])
                Button(strings["board.menu"]) { model.openBoardSetup() }
            }
        }
    }

    @ViewBuilder private var bluetooth: some View {
        text(strings["guide.bluetooth.text"])
        if let device = devices.first(where: { $0.links.contains(.bluetooth) }) {
            done(strings["guide.bluetooth.connected", ["name": model.name(of: device.id)]])
        } else {
            // A deck on the cable is not waiting for Bluetooth: say so, and show no warning and no spinner (issue 91).
            let cabled = devices.first { $0.links.contains(.usb) }
            if let cabled { done(strings["guide.bluetooth.cable", ["name": model.name(of: cabled.id)]]) }
            switch model.links.bluetoothAvailability {
            case .unknown: Button(strings["guide.bluetooth.use"]) { model.links.startBluetooth() }
            case .poweredOn, .resetting:
                text(strings["guide.bluetooth.pair"])
                Button(strings["settings.permissions.open"]) { open("x-apple.systempreferences:com.apple.BluetoothSettings") }
                if cabled == nil { waiting(strings["guide.deck.waiting"]) }
            case .poweredOff:
                if cabled == nil { problem(strings["guide.bluetooth.off"]) } else { text(strings["guide.bluetooth.off"]) }
                Button(strings["settings.permissions.open"]) { open("x-apple.systempreferences:com.apple.BluetoothSettings") }
            case .unauthorized:
                if cabled == nil { problem(strings["guide.bluetooth.denied"]) } else { text(strings["guide.bluetooth.denied"]) }
                Button(strings["settings.permissions.open"]) {
                    open("x-apple.systempreferences:com.apple.preference.security?Privacy_Bluetooth")
                }
            case .unsupported, .notConfigured: if cabled == nil { problem(strings["guide.bluetooth.none"]) }
            }
        }
    }

    @ViewBuilder private var pages: some View {
        text(strings["guide.pages.text"])
        if devices.isEmpty { waiting(strings["guide.deck.waiting"]) }
        // One button for each deck: the pages go to that one.
        ForEach(devices) { device in
            HStack {
                if devices.count > 1 { Text(model.name(of: device.id)).lineLimit(1) }
                Button(strings["guide.pages.choose"]) { model.openPresets(for: device.id) }
                Button(strings["shell.editor.edit_deck"]) { model.openEditor(selecting: device.id) }
            }
        }
    }

    @ViewBuilder private var permissions: some View {
        text(strings["guide.permissions.text"])
        // The same group as in Settings; it scrolls if the texts are long.
        Form { PermissionRows(strings: strings) }
            .formStyle(.grouped)
            .scrollContentBackground(.hidden)
            .padding(.horizontal, -20)
            .padding(.top, -14)
            .frame(height: 330)
        text(strings["guide.permissions.end"]).foregroundStyle(.secondary)
    }

    private func text(_ value: String) -> some View { Text(value).fixedSize(horizontal: false, vertical: true) }

    private func done(_ value: String) -> some View {
        Label { text(value) } icon: { Image(systemName: "checkmark.circle.fill").foregroundStyle(.green) }
    }

    private func problem(_ value: String) -> some View {
        Label { text(value) } icon: { Image(systemName: "exclamationmark.triangle").foregroundStyle(.orange) }
    }

    private func waiting(_ value: String) -> some View {
        HStack(spacing: 8) {
            ProgressView().controlSize(.small)
            text(value)
        }
    }
}
