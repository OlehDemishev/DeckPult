import DeckPultCore
import DeckPultLayouts
import DeckPultLink
import DeckPultProtocol
import SwiftUI

/// The panel under the menu bar icon: the deck at a glance and what is changed most often (page, brightness, following
/// the app in front). Everything else is in Settings.
struct MenuPanel: View {
    let model: AppModel
    @State private var chosen: String?
    /// The page last shown from here, per deck: the deck does not report its page.
    @State private var brightness: Double?
    @State private var panel = FoundWindow()

    private var strings: Strings { model.strings }
    private var devices: [DeckDevice] { model.links.registry.devices }
    private var device: DeckDevice? { devices.first { $0.id == chosen } ?? devices.first }

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            ForEach(model.plugins.requests.waiting) { request in
                RequestCard(request: request, plugin: pluginName(request.pluginId), strings: strings) { allow in
                    model.plugins.answer(request, allow: allow)
                }
            }
            if KeyPermission.shared.refused { keysRefused }
            if devices.count > 1 {
                Picker(strings["settings.decks.deck"], selection: Binding(get: { device?.id ?? "" }, set: { chosen = $0 })) {
                    ForEach(devices) { Text(model.name(of: $0.id)).tag($0.id) }
                }
                .labelsHidden()
                .pickerStyle(.segmented)
            }
            if let device {
                deckCard(device)
                if !device.firmwareMismatch {
                    brightnessRow(device.id)
                    HStack {
                        Text(strings["menu.screen"])
                        Spacer()
                        Button {
                            model.displaySettings.setScreen(on: false, for: device.id)
                        } label: {
                            Label(strings["menu.screen.off"], systemImage: "moon")
                        }
                        Button {
                            model.displaySettings.setScreen(on: true, for: device.id)
                        } label: {
                            Label(strings["menu.screen.wake"], systemImage: "sun.max")
                        }
                    }
                    .controlSize(.small)
                    HStack {
                        Text(strings["menu.follow_apps"])
                        Spacer()
                        Toggle(strings["menu.follow_apps"], isOn: followApps(device.id))
                            .labelsHidden()
                            .toggleStyle(.switch)
                            .controlSize(.small)
                    }
                }
            } else {
                VStack(spacing: 8) {
                    Text(strings["menu.no_device"]).foregroundStyle(.secondary)
                    Button(strings["guide.connect"]) {
                        closePanel()
                        model.openGuide()
                    }
                }
                .frame(maxWidth: .infinity, minHeight: 60)
            }
            Divider()
            // A row of its own: the footer has no room for it in German and Ukrainian.
            Button {
                closePanel()
                model.openSmartHome()
            } label: {
                Label(strings["editor.home.button"], systemImage: "house")
            }
            .buttonStyle(.borderless)
            if model.links.wifi.hasWebDeck {
                Button {
                    closePanel()
                    model.openWebDeck()
                } label: {
                    Label(strings["webdeck.menu"], systemImage: "ipad")
                }
                .buttonStyle(.borderless)
            }
            footer
        }
        .padding(14)
        .frame(width: 340)
        .background(WindowReader(found: panel))
        .onAppear { KeyPermission.shared.refresh() }
        .onReceive(NotificationCenter.default.publisher(for: NSWindow.didBecomeKeyNotification)) { _ in KeyPermission.shared.refresh() }
    }

    private var keysRefused: some View {
        VStack(alignment: .leading, spacing: 8) {
            Label(strings["menu.keys_refused"], systemImage: "exclamationmark.triangle.fill").foregroundStyle(.orange)
            Text(strings["menu.keys_refused.hint"]).font(.caption).foregroundStyle(.secondary)
            Button(strings["settings.permissions.open"]) {
                closePanel()
                if let pane = URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility") {
                    NSWorkspace.shared.open(pane)
                }
            }
            .controlSize(.small)
        }
        .fixedSize(horizontal: false, vertical: true)
    }

    /// First-party plugins name an i18n key, a third-party one its own text.
    private func pluginName(_ pluginId: String) -> String {
        let name = model.plugins.manifests.first { $0["id"]?.stringValue == pluginId }?["name"]?.stringValue
        return name.map { strings[$0] } ?? pluginId
    }

    // MARK: Deck

    private func deckCard(_ device: DeckDevice) -> some View {
        let pages = (try? model.layouts.document(for: device.id))?.layout?.pages ?? []
        return VStack(alignment: .leading, spacing: 10) {
            HStack(alignment: .top, spacing: 12) {
                VStack(alignment: .leading, spacing: 3) {
                    Text(model.name(of: device.id)).font(.headline).lineLimit(1)
                    HStack(spacing: 5) {
                        Circle().fill(device.firmwareMismatch ? Color.orange : Color.green).frame(width: 7, height: 7)
                        Text(device.links.map { strings[$0.stringKey] }.joined(separator: " · "))
                            .font(.callout).foregroundStyle(.secondary)
                    }
                    if device.firmwareMismatch {
                        Text(strings["device.update_needed", ["name": model.name(of: device.id)]])
                            .font(.caption).foregroundStyle(.orange).fixedSize(horizontal: false, vertical: true)
                    }
                }
                Spacer(minLength: 0)
            }
            if let state = model.firmware.states[device.id], state.isRunning {
                FirmwareStateView(state: state, strings: strings).font(.callout)
            } else if model.firmware.offer(for: device.id) != nil {
                Button(strings["firmware.menu"]) {
                    closePanel()
                    model.openSettings(at: .decks)
                }
                .controlSize(.small)
            }
            if !device.firmwareMismatch && pages.count > 1 {
                Menu {
                    ForEach(pages, id: \.pageID) { page in
                        Button(title(of: page)) {
                            model.actions.showPage(page.pageID, on: device.id)
                        }
                    }
                } label: {
                    Text(strings["menu.show_page"])
                }
                .fixedSize()
            }
        }
        .padding(10)
        .background(.quaternary.opacity(0.5), in: RoundedRectangle(cornerRadius: 10))
    }

    private func title(of page: DPPage) -> String {
        page.name.isEmpty ? page.pageID : page.name
    }

    private func brightnessRow(_ deviceId: String) -> some View {
        let current = model.displaySettings.settings(for: deviceId)
        return HStack(spacing: 8) {
            Image(systemName: "sun.min").foregroundStyle(.secondary)
            // Sent when let go: the deck writes its settings to flash on every change.
            Slider(value: Binding(get: { brightness ?? Double(current.brightness) }, set: { brightness = $0 }), in: 5...100) { editing in
                guard !editing, let value = brightness else { return }
                var settings = model.displaySettings.settings(for: deviceId)
                settings.brightness = Int((value / 5).rounded() * 5)
                model.displaySettings.set(settings, for: deviceId)
                brightness = nil
            }
            .accessibilityLabel(strings["settings.decks.brightness"])
            Image(systemName: "sun.max").foregroundStyle(.secondary)
        }
    }

    private func followApps(_ deviceId: String) -> Binding<Bool> {
        Binding(
            get: { model.actions.config(for: deviceId).autoSwitchEnabled },
            set: { value in
                var config = model.actions.config(for: deviceId)
                config.autoSwitchEnabled = value
                _ = try? model.actions.saveConfig(config, for: deviceId)
            })
    }

    // MARK: Footer

    private var footer: some View {
        HStack(spacing: 6) {
            Button(strings[device == nil ? "shell.editor.open" : "shell.editor.edit_deck"]) {
                closePanel()
                model.openEditor(selecting: device?.id)
            }
            Button(strings["weather.menu"]) {
                closePanel()
                model.openSettings(at: .weather)
            }
            Spacer()
            Button {
                closePanel()
                model.openSettings()
            } label: {
                Image(systemName: "gearshape")
            }
            .help(strings["settings.menu"])
            .accessibilityLabel(strings["settings.menu"])
            .keyboardShortcut(",")
            Button {
                NSApplication.shared.terminate(nil)
            } label: {
                Image(systemName: "power")
            }
            .help(strings["menu.quit"])
            .accessibilityLabel(strings["menu.quit"])
            .keyboardShortcut("q")
        }
        .buttonStyle(.borderless)
    }

    /// The panel stays open while another window comes to the front; close it as a menu would.
    /// Not the key window: that can be the editor, for example after a system dialog.
    private func closePanel() {
        panel.window?.close()
    }
}

/// What a plugin waits on the user for (a Claude Code tool call), with the answers the deck's keys would give.
private struct RequestCard: View {
    let request: PluginRequest
    let plugin: String
    let strings: Strings
    let answer: (Bool) -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 7) {
            HStack(spacing: 6) {
                Text(([plugin] + (request.source.isEmpty ? [] : [request.source])).joined(separator: " · ").uppercased())
                    .font(.caption.weight(.semibold))
                    .foregroundStyle(.orange)
                    .lineLimit(1)
                Spacer()
                if request.count > 1 {
                    Text(strings["menu.request.position", ["position": String(request.position), "count": String(request.count)]])
                        .font(.caption).foregroundStyle(.secondary)
                }
                TimelineView(.periodic(from: .now, by: 1)) { context in
                    let left = max(0, Int(request.expiresAt.timeIntervalSince(context.date).rounded(.up)))
                    Text(String(format: "%d:%02d", left / 60, left % 60))
                        .font(.caption.monospacedDigit()).foregroundStyle(.secondary)
                }
            }
            Text(request.title).font(.headline)
            if !request.detail.isEmpty {
                Text(request.detail)
                    .font(.system(.callout, design: .monospaced))
                    .lineLimit(4)
                    .fixedSize(horizontal: false, vertical: true)
                    .textSelection(.enabled)
                    .padding(.horizontal, 8)
                    .padding(.vertical, 6)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .background(.background.opacity(0.7), in: RoundedRectangle(cornerRadius: 6))
            }
            HStack {
                Spacer()
                Button(strings["menu.request.deny"]) { answer(false) }
                Button(strings["menu.request.approve"]) { answer(true) }
                    .buttonStyle(.borderedProminent)
                    .tint(.orange)
            }
            .controlSize(.regular)
        }
        .padding(10)
        .background(Color.orange.opacity(0.1), in: RoundedRectangle(cornerRadius: 10))
        .overlay(RoundedRectangle(cornerRadius: 10).strokeBorder(Color.orange.opacity(0.45)))
        .accessibilityElement(children: .contain)
    }
}

/// The window a view is in.
@MainActor
private final class FoundWindow {
    weak var window: NSWindow?
}

private struct WindowReader: NSViewRepresentable {
    let found: FoundWindow

    final class Reader: NSView {
        var found: FoundWindow?
        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            if let window { found?.window = window }
        }
    }

    func makeNSView(context: Context) -> Reader {
        let view = Reader()
        view.found = found
        return view
    }

    func updateNSView(_ view: Reader, context: Context) {}
}
