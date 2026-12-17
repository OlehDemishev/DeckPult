import DeckPultCore
import DeckPultLink
import DeckPultProtocol
import SwiftUI
import os

/// Sets a deck connected by cable up for Wi-Fi: network name and password typed by the user, sent once in
/// `WifiConfig`, never stored or logged. Shows the deck's `WifiStatus` as it changes.
struct WifiSetupView: View {
    let model: AppModel
    let deviceId: String
    let dismiss: () -> Void

    @State private var ssid = ""
    @State private var password = ""
    @State private var busy = false
    @State private var errorKey: String?

    private static let log = Logger(subsystem: "org.deckpult.app", category: "wifi-setup")
    private var strings: Strings { model.strings }

    private var device: DeckDevice? {
        model.links.registry.devices.first { $0.id == deviceId }
    }

    private var hasCable: Bool {
        device?.links.contains { WifiService.setupLinks.contains($0) } ?? false
    }

    /// Wi-Fi allows no longer names and passwords, and the deck could not decode them.
    private var inputFits: Bool {
        !ssid.isEmpty && ssid.utf8.count <= 32 && password.utf8.count <= 64
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text(strings["wifi.explain"])
                .fixedSize(horizontal: false, vertical: true)
            Form {
                TextField(strings["wifi.network"], text: $ssid)
                SecureField(strings["wifi.password"], text: $password)
            }
            if !hasCable {
                Text(strings["wifi.needs_cable"]).foregroundStyle(.secondary)
            }
            if let errorKey {
                Text(strings[errorKey]).foregroundStyle(.red)
            } else if let state = device?.wifiStatus.map(\.state), let key = Self.stateKey(state) {
                Text(strings[key])
                    .foregroundStyle(state == .connected ? .green : .secondary)
            }
            HStack {
                Button(strings["wifi.turn_off"], role: .destructive) { run { try await model.links.wifi.turnOff(deviceId: deviceId) } }
                    .disabled(busy || !hasCable)
                Spacer()
                Button(strings["common.cancel"], action: dismiss)
                    .keyboardShortcut(.cancelAction)
                Button(strings["wifi.connect"]) {
                    let ssid = ssid, password = password
                    self.password = ""
                    run { try await model.links.wifi.setUp(deviceId: deviceId, ssid: ssid, password: password) }
                }
                .keyboardShortcut(.defaultAction)
                .disabled(busy || !hasCable || !inputFits)
            }
        }
        .padding(20)
        .frame(width: 380)
    }

    private func run(_ action: @escaping @MainActor () async throws -> Void) {
        busy = true
        errorKey = nil
        Task {
            do {
                try await action()
            } catch {
                Self.log.error("Wi-Fi set-up failed: \(String(describing: error), privacy: .public)")
                errorKey = (error as? WifiService.SetupError) == .noListener ? "wifi.error.listen" : "wifi.error.send"
            }
            busy = false
        }
    }

    static func stateKey(_ state: DPWifiState) -> String? {
        switch state {
        case .off: "wifi.state.off"
        case .connecting: "wifi.state.connecting"
        case .wrongPassword: "wifi.state.wrong_password"
        case .networkNotFound: "wifi.state.not_found"
        case .searchingHost: "wifi.state.searching"
        case .connected: "wifi.state.connected"
        case .unspecified, .UNRECOGNIZED: nil
        }
    }
}
