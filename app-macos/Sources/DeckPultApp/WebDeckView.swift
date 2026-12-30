import AppKit
import CoreImage.CIFilterBuiltins
import DeckPultCore
import DeckPultLayouts
import DeckPultLink
import SwiftUI

/// Makes a tablet or phone a deck of this Mac: a QR code to open in its browser, then what is next. The code holds the
/// deck's key; it is made for this window, and closing the window before anything connected ends it.
struct WebDeckView: View {
    let model: AppModel
    /// Shows the code of this web deck again; nil makes a new one.
    let existing: String?
    let dismiss: () -> Void

    @State private var invitation: WebDeckInvitation?
    @State private var failed = false
    @State private var useAddress = false
    /// Stays once it was true: the device may well go to sleep while the text is being read.
    @State private var connected = false
    @State private var canPress = MacKeys.allowed

    private var strings: Strings { model.strings }

    private var isConnected: Bool {
        guard let invitation else { return false }
        return model.links.registry.devices.contains { $0.id == invitation.deviceId }
    }

    private var url: String? {
        guard let invitation else { return nil }
        let name = useAddress ? HostAddress.current() : WebDeckInvitation.localName() ?? HostAddress.current()
        return name.map(invitation.url(host:))
    }

    var body: some View {
        VStack(spacing: 14) {
            if failed {
                Label(strings["wifi.error.listen"], systemImage: "exclamationmark.triangle").foregroundStyle(.orange)
            } else if connected, let invitation {
                Label(strings["webdeck.connected"], systemImage: "checkmark.circle.fill").font(.title3).foregroundStyle(.green)
                Text(strings["webdeck.next"]).multilineTextAlignment(.center)
                Text(strings["webdeck.home_screen"]).font(.callout).foregroundStyle(.secondary).multilineTextAlignment(.center)
                if !canPress {
                    Text(strings["webdeck.permission"]).font(.callout).foregroundStyle(.orange).multilineTextAlignment(.center)
                    Button(strings["settings.permissions.open"]) {
                        if let pane = URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility") {
                            NSWorkspace.shared.open(pane)
                        }
                    }
                }
                Button(strings["webdeck.choose_pages"]) {
                    dismiss()
                    model.openEditor(selecting: invitation.deviceId)
                }
                .keyboardShortcut(.defaultAction)
            } else {
                Text(strings["webdeck.scan"]).multilineTextAlignment(.center)
                if let url, let code = Self.code(url) {
                    Image(nsImage: code).interpolation(.none).resizable().frame(width: 220, height: 220)
                        .padding(12).background(.white, in: RoundedRectangle(cornerRadius: 16))
                        .accessibilityLabel(strings["webdeck.code"])
                } else {
                    ProgressView().frame(width: 244, height: 244)
                }
                Text(strings["webdeck.private"]).font(.callout).foregroundStyle(.secondary).multilineTextAlignment(.center)
                Toggle(strings["webdeck.use_address"], isOn: $useAddress).font(.callout)
            }
        }
        .fixedSize(horizontal: false, vertical: true)
        .padding(24)
        .frame(width: 400)
        .onChange(of: isConnected) { if isConnected { connected = true } }
        .task {
            do {
                if let existing {
                    invitation = try await model.links.wifi.invitation(for: existing)
                } else {
                    let made = try await model.links.inviteWebDeck()
                    // The window was closed meanwhile.
                    if Task.isCancelled { return await model.links.wifi.withdraw(made.deviceId) }
                    invitation = made
                }
            } catch {
                failed = true
            }
        }
        .onDisappear {
            // Does nothing for a deck that connected.
            if let invitation { Task { await model.links.wifi.withdraw(invitation.deviceId) } }
        }
        .onReceive(NotificationCenter.default.publisher(for: NSApplication.didBecomeActiveNotification)) { _ in
            canPress = MacKeys.allowed
        }
    }

    private static func code(_ text: String) -> NSImage? {
        let filter = CIFilter.qrCodeGenerator()
        filter.message = Data(text.utf8)
        filter.correctionLevel = "M"
        guard let image = filter.outputImage else { return nil }
        let rep = NSCIImageRep(ciImage: image)
        let result = NSImage(size: rep.size)
        result.addRepresentation(rep)
        return result
    }
}
