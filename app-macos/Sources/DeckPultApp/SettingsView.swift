import ApplicationServices
import CoreBluetooth
import DeckPultCore
import DeckPultLayouts
import DeckPultLink
import ServiceManagement
import SwiftUI

/// The Settings window: everything that belongs to this Mac and not to a layout. Layouts, icons and key actions stay in
/// the editor. Sections in a sidebar, as in System Settings.
struct SettingsView: View {
    let model: AppModel
    @State private var section: SettingsSection?

    init(model: AppModel, start: SettingsSection = .general) {
        self.model = model
        _section = State(initialValue: start)
    }

    var body: some View {
        NavigationSplitView {
            List(selection: $section) {
                ForEach(SettingsSection.groups, id: \.self) { group in
                    Section(model.strings[group.titleKey]) {
                        ForEach(group.sections) { item in
                            Label(model.strings[item.titleKey], systemImage: item.symbol).tag(item)
                        }
                    }
                }
            }
            .navigationSplitViewColumnWidth(210)
        } detail: {
            Group {
                switch section ?? .general {
                case .general: GeneralSettings(model: model)
                case .decks: DeckSettings(model: model)
                case .pagesByApp: PagesByAppSettings(model: model)
                case .plugins: PluginSettings(model: model)
                case .weather: WeatherSettings(model: model)
                case .commands: ApprovedCommandSettings(model: model)
                case .permissions: PermissionSettings(strings: model.strings)
                }
            }
            .formStyle(.grouped)
            .navigationTitle(model.strings[(section ?? .general).titleKey])
        }
        .frame(minWidth: 720, minHeight: 480)
    }
}

enum SettingsSection: String, Identifiable, Hashable, CaseIterable {
    case general, decks, pagesByApp, plugins, weather, commands, permissions

    var id: String { rawValue }

    var titleKey: String {
        switch self {
        case .general: "settings.general"
        case .decks: "settings.decks"
        case .pagesByApp: "settings.pages_by_app"
        case .plugins: "settings.plugins"
        case .weather: "settings.weather"
        case .commands: "settings.commands"
        case .permissions: "settings.permissions"
        }
    }

    var symbol: String {
        switch self {
        case .general: "gearshape"
        case .decks: "square.grid.2x2"
        case .pagesByApp: "macwindow.on.rectangle"
        case .plugins: "puzzlepiece.extension"
        case .weather: "cloud.sun"
        case .commands: "checkmark.shield"
        case .permissions: "lock"
        }
    }

    struct Group: Hashable {
        var titleKey: String
        var sections: [SettingsSection]
    }

    static let groups = [
        Group(titleKey: "app.name", sections: [.general, .decks, .pagesByApp]),
        Group(titleKey: "settings.group.extensions", sections: [.plugins, .weather]),
        Group(titleKey: "settings.group.safety", sections: [.commands, .permissions]),
    ]
}

// MARK: - General

private struct GeneralSettings: View {
    let model: AppModel
    private var strings: Strings { model.strings }
    private var preferences: Preferences { model.preferences }
    @State private var checking = false
    @State private var update: UpdateCheck.Result?
    @State private var openAtLogin = SMAppService.mainApp.status == .enabled
    @State private var problem: String?

    /// Only an app bundle can be a login item; `swift run` starts a bare executable.
    private var isBundle: Bool { Bundle.main.bundleURL.pathExtension == "app" }

    var body: some View {
        Form {
            Section {
                Toggle(strings["settings.general.open_at_login"], isOn: $openAtLogin)
                    .disabled(!isBundle)
                    .onChange(of: openAtLogin) { _, wanted in setLoginItem(wanted) }
                if !isBundle {
                    Text(strings["settings.general.open_at_login.bundle_only"]).font(.footnote).foregroundStyle(.secondary)
                }
                if let problem { Text(problem).font(.footnote).foregroundStyle(.red) }
            }
            Section {
                Picker(strings["settings.general.language"], selection: Binding(
                    get: { preferences.value.language ?? "" },
                    set: { value in preferences.change { $0.language = value.isEmpty ? nil : value } })) {
                    Text(strings["settings.general.language.system"]).tag("")
                    Divider()
                    // Each language in its own name, so it can be found whatever the texts are in now.
                    ForEach(Strings.bundledLanguages(), id: \.self) { code in
                        Text(Self.ownName(code)).tag(code)
                    }
                }
                if preferences.languageAfterRestart != preferences.launchLanguage {
                    HStack {
                        Text(strings["settings.general.language.restart_needed"]).font(.footnote).foregroundStyle(.secondary)
                        Spacer()
                        Button(strings["settings.general.restart"]) { Preferences.relaunch() }
                    }
                }
            }
            Section {
                Picker(strings["settings.general.menu_icon"], selection: Binding(
                    get: { preferences.value.menuBarIcon },
                    set: { value in preferences.change { $0.menuBarIcon = value } })) {
                    ForEach(AppPreferences.MenuBarIcon.allCases, id: \.self) { mode in
                        Text(strings["settings.general.menu_icon.\(mode.rawValue)"]).tag(mode)
                    }
                }
                SectionNote(text: strings["settings.general.menu_icon.\(preferences.value.menuBarIcon.rawValue).explain"])
            }
            Section {
                Toggle(strings["settings.general.claude_questions"], isOn: Binding(
                    get: { preferences.value.claudeQuestions },
                    set: { value in preferences.change { $0.claudeQuestions = value } }))
                SectionNote(text: strings["settings.general.claude_questions.explain"])
                if preferences.value.claudeQuestions, !AXIsProcessTrusted() {
                    HStack {
                        Text(strings["settings.general.claude_questions.permission"]).font(.footnote).foregroundStyle(.orange)
                        Spacer()
                        Button(strings["settings.permissions.open"]) {
                            open("x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility")
                        }
                    }
                }
                if preferences.value.claudeQuestions != preferences.launchClaudeQuestions {
                    HStack {
                        Text(strings["settings.general.claude_questions.restart_needed"]).font(.footnote).foregroundStyle(.secondary)
                        Spacer()
                        Button(strings["settings.general.restart"]) { Preferences.relaunch() }
                    }
                }
            }
            Section {
                LabeledContent(strings["guide.title"]) { Button(strings["guide.open"]) { model.openGuide() } }
            }
            Section {
                LabeledContent(strings["settings.general.version"], value: AppModel.appVersion)
                ForEach(model.layouts.decks.filter { !$0.isWebDeck }) { deck in
                    LabeledContent(strings["settings.general.firmware", ["name": deck.name]],
                                   value: deck.hello?.firmwareVersion.isEmpty == false ? deck.hello!.firmwareVersion : "—")
                }
                HStack {
                    Button(strings["settings.general.check"]) { check() }.disabled(checking)
                    if checking { ProgressView().controlSize(.small) }
                    Spacer()
                    if case .available(_, let page) = update {
                        Button(strings["settings.general.open_release"]) { NSWorkspace.shared.open(page) }
                    }
                }
                if let update { Text(updateText(update)).font(.footnote) }
            } header: {
                Text(strings["settings.general.updates"])
            } footer: {
                SectionNote(text: strings["settings.general.updates.explain"])
            }
            Section {
                Button(strings["settings.general.show_data"]) { NSWorkspace.shared.open(AppModel.dataFolder) }
            }
        }
    }

    private func check() {
        checking = true
        update = nil
        Task {
            update = await UpdateCheck.check(current: AppModel.appVersion)
            checking = false
        }
    }

    private func updateText(_ result: UpdateCheck.Result) -> String {
        switch result {
        case .upToDate(let latest): strings["settings.general.up_to_date", ["version": latest]]
        case .available(let version, _): strings["settings.general.available", ["version": version]]
        case .noRelease: strings["settings.general.no_release"]
        case .failed: strings["settings.general.check_failed"]
        }
    }

    /// "Deutsch", "Українська": a language's name for itself.
    private static func ownName(_ code: String) -> String {
        let locale = Locale(identifier: code)
        return locale.localizedString(forLanguageCode: code).map { $0.prefix(1).uppercased() + $0.dropFirst() } ?? code
    }

    private func setLoginItem(_ wanted: Bool) {
        do {
            if wanted { try SMAppService.mainApp.register() } else { try SMAppService.mainApp.unregister() }
            problem = nil
        } catch {
            problem = strings["settings.general.open_at_login.failed"]
            openAtLogin = SMAppService.mainApp.status == .enabled
        }
    }
}

// MARK: - Decks

private struct DeckSettings: View {
    let model: AppModel
    @State private var chosen: String?
    @State private var name = ""
    /// While the slider is being dragged.
    @State private var brightness: Double?

    private var decks: [KnownDeck] { model.layouts.decks }
    private var deck: KnownDeck? { decks.first { $0.deviceId == chosen } ?? decks.first }
    private var strings: Strings { model.strings }

    var body: some View {
        Form {
            if let deck {
                Section {
                    Picker(strings["settings.decks.deck"], selection: Binding(get: { deck.deviceId }, set: { chosen = $0 })) {
                        ForEach(decks) { Text($0.name).tag($0.deviceId) }
                    }
                    LabeledContent(strings["settings.decks.status"], value: status(of: deck))
                    TextField(strings["settings.decks.name"], text: $name, prompt: Text(deck.name))
                        .onSubmit { rename(deck) }
                }
                Section(strings["settings.decks.screen"]) {
                    let current = model.displaySettings.settings(for: deck.deviceId)
                    // A page in a browser has no say in that.
                    if !deck.isWebDeck { LabeledContent(strings["settings.decks.brightness"]) {
                        HStack {
                            // Sent when the slider is let go: the deck writes its settings to flash on every change.
                            Slider(value: Binding(get: { brightness ?? Double(current.brightness) }, set: { brightness = $0 }),
                                   in: 5...100) { editing in
                                guard !editing, let value = brightness else { return }
                                change(deck) { $0.brightness = Int((value / 5).rounded() * 5) }
                                brightness = nil
                            }
                            Text("\(Int(((brightness ?? Double(current.brightness)) / 5).rounded() * 5)) %")
                                .monospacedDigit().frame(width: 44, alignment: .trailing)
                        }
                    } }
                    if !deck.isWebDeck { night(deck, current) }
                    appearance(deck, current)
                    Picker(strings["settings.decks.sleep"], selection: Binding(
                        get: { current.sleepAfterSeconds },
                        set: { seconds in change(deck) { $0.sleepAfterSeconds = seconds } })) {
                        ForEach(sleepChoices(including: current.sleepAfterSeconds), id: \.self) { Text(sleepTitle($0)).tag($0) }
                    }
                    if !deck.isWebDeck && current.sleepAfterSeconds > 0 {
                        Toggle(strings["settings.decks.sleep.clock"], isOn: Binding(
                            get: { current.clockWhenIdle },
                            set: { on in change(deck) { $0.clockWhenIdle = on } }))
                    }
                    if deck.connected {
                        HStack {
                            Button(strings["settings.decks.screen_off"]) {
                                model.displaySettings.setScreen(on: false, for: deck.deviceId)
                            }
                            Button(strings["menu.screen.wake"]) {
                                model.displaySettings.setScreen(on: true, for: deck.deviceId)
                            }
                        }
                    } else {
                        Text(strings["settings.decks.sent_later"]).font(.footnote).foregroundStyle(.secondary)
                    }
                }
                if !deck.isWebDeck { Section(strings["firmware.title"]) { firmware(deck) } }
                Section {
                    HStack {
                        Button(strings["shell.editor.edit_deck"]) { model.openEditor(selecting: deck.deviceId) }
                        if deck.isWebDeck {
                            Button(strings["webdeck.show_code"]) { model.openWebDeck(existing: deck.deviceId) }
                                .disabled(deck.connected)
                        } else {
                            Button(strings["wifi.menu"]) { model.openWifiSetup(for: deck.deviceId) }
                                .disabled(!(model.links.registry.devices.first { $0.id == deck.deviceId }?.links
                                    .contains { WifiService.setupLinks.contains($0) } ?? false))
                        }
                    }
                }
            } else {
                Text(strings["settings.decks.none"]).foregroundStyle(.secondary)
            }
            if !model.flasher.boards.isEmpty {
                Section { Button(strings["board.menu"]) { model.openBoardSetup() } }
            }
            if model.links.wifi.hasWebDeck {
                Section {
                    Button(strings["webdeck.menu"]) { model.openWebDeck() }
                    SectionNote(text: strings["webdeck.explain"])
                }
            }
        }
        .onChange(of: deck?.deviceId, initial: true) { _, _ in name = deck?.customName ?? "" }
    }

    @ViewBuilder private func firmware(_ deck: KnownDeck) -> some View {
        let version = deck.hello?.firmwareVersion ?? ""
        let state = model.firmware.states[deck.deviceId]
        LabeledContent(strings["firmware.installed"], value: version.isEmpty ? "—" : version)
        if let state { FirmwareStateView(state: state, strings: strings) }
        if state?.isRunning != true, let offer = model.firmware.offer(for: deck.deviceId) {
            Button(strings["firmware.update", ["version": offer.version]]) { model.firmware.update(deck.deviceId) }
                .disabled(offer.needsUSB)
            SectionNote(text: strings[offer.needsUSB ? "firmware.needs_usb" : "firmware.explain"])
        }
    }

    private func status(of deck: KnownDeck) -> String {
        if deck.firmwareMismatch { return strings["device.update_needed", ["name": deck.name]] }
        guard deck.connected, let link = deck.link else { return strings["settings.decks.away"] }
        return strings["settings.decks.connected", ["link": strings[link.stringKey]]]
    }

    private func rename(_ deck: KnownDeck) {
        let trimmed = name.trimmingCharacters(in: .whitespaces)
        try? model.layouts.rename(deck.deviceId, to: trimmed.isEmpty ? nil : trimmed)
    }

    private func change(_ deck: KnownDeck, _ edit: (inout DeckDisplaySettings) -> Void) {
        var settings = model.displaySettings.settings(for: deck.deviceId)
        edit(&settings)
        model.displaySettings.set(settings, for: deck.deviceId)
    }

    /// Like the Mac, by hand, or by the clock; below it what the choice needs.
    @ViewBuilder
    private func appearance(_ deck: KnownDeck, _ current: DeckDisplaySettings) -> some View {
        let manual = !current.appearance.isAutomatic
        // By hand starts with the colours the deck shows now.
        let byHand: DeckAppearance = model.displaySettings.isLight(deck.deviceId) ? .light : .dark
        Picker(strings["settings.decks.appearance"], selection: appearanceBinding(deck, current)) {
            Text(strings["settings.decks.appearance.system"]).tag(DeckAppearance.system)
            Text(strings["settings.decks.appearance.manual"]).tag(byHand)
            Text(strings["settings.decks.appearance.schedule"]).tag(DeckAppearance.schedule)
        }
        if manual {
            Picker(strings["settings.decks.appearance.colors"], selection: appearanceBinding(deck, current)) {
                Text(strings["settings.decks.appearance.light"]).tag(DeckAppearance.light)
                Text(strings["settings.decks.appearance.dark"]).tag(DeckAppearance.dark)
            }
            .pickerStyle(.segmented)
        }
        if current.appearance == .schedule {
            time("settings.decks.appearance.light_from", deck, \.lightFrom)
            time("settings.decks.appearance.dark_from", deck, \.darkFrom)
        }
        if current.appearance.isAutomatic, current.switchedFrom != nil {
            Text(strings["settings.decks.appearance.switched"]).font(.footnote).foregroundStyle(.secondary)
        }
    }

    /// A switch, and with it on the hours and the brightness for them.
    @ViewBuilder
    private func night(_ deck: KnownDeck, _ current: DeckDisplaySettings) -> some View {
        Toggle(strings["settings.decks.night"], isOn: Binding(
            get: { current.nightDim != nil },
            set: { on in change(deck) { $0.nightDim = on ? .standard : nil } }))
        if let dim = current.nightDim {
            clockPicker("settings.decks.night.from", minute: dim.from) { minute in change(deck) { $0.nightDim?.from = minute } }
            clockPicker("settings.decks.night.to", minute: dim.to) { minute in change(deck) { $0.nightDim?.to = minute } }
            Picker(strings["settings.decks.night.brightness"], selection: Binding(
                get: { dim.brightness },
                set: { value in change(deck) { $0.nightDim?.brightness = value } })) {
                ForEach(Array(Set([5, 10, 20, 30, 40, 50, dim.brightness])).sorted(), id: \.self) { Text("\($0) %").tag($0) }
            }
        }
    }

    private func appearanceBinding(_ deck: KnownDeck, _ current: DeckDisplaySettings) -> Binding<DeckAppearance> {
        Binding(get: { current.appearance }, set: { value in
            change(deck) {
                $0.appearance = value
                $0.switchedFrom = nil
            }
        })
    }

    private func time(_ title: String, _ deck: KnownDeck, _ part: WritableKeyPath<LightHours, Int>) -> some View {
        clockPicker(title, minute: model.displaySettings.settings(for: deck.deviceId).lightHours[keyPath: part]) { minute in
            change(deck) {
                $0.lightHours[keyPath: part] = minute
                $0.switchedFrom = nil
            }
        }
    }

    /// A time of day, kept as minutes after midnight.
    private func clockPicker(_ title: String, minute: Int, set: @escaping (Int) -> Void) -> some View {
        let calendar = Calendar.current
        return DatePicker(strings[title], selection: Binding(
            get: { calendar.date(bySettingHour: minute / 60, minute: minute % 60, second: 0, of: Date()) ?? Date() },
            set: { date in
                let time = calendar.dateComponents([.hour, .minute], from: date)
                set((time.hour ?? 0) * 60 + (time.minute ?? 0))
            }), displayedComponents: .hourAndMinute)
    }

    private func sleepChoices(including value: Int) -> [Int] {
        DeckDisplaySettings.sleepChoices.contains(value) ? DeckDisplaySettings.sleepChoices : DeckDisplaySettings.sleepChoices + [value]
    }

    private func sleepTitle(_ seconds: Int) -> String {
        if seconds == 0 { return strings["settings.decks.sleep.never"] }
        if seconds % 3600 == 0 { return strings["settings.decks.sleep.hours", ["n": String(seconds / 3600)]] }
        return strings["settings.decks.sleep.minutes", ["n": String(max(1, seconds / 60))]]
    }
}

/// How a deck's firmware update is going; in Settings and in the menu bar panel.
struct FirmwareStateView: View {
    let state: FirmwareUpdater.State
    let strings: Strings

    var body: some View {
        switch state {
        case .sending(let part):
            ProgressView(value: part) {
                Text(strings["firmware.sending", ["percent": String(Int(part * 100))]])
            }
        case .restarting:
            HStack {
                ProgressView().controlSize(.small)
                Text(strings["firmware.restarting"])
            }
        case .done(let version):
            Label(strings["firmware.done", ["version": version]], systemImage: "checkmark.circle").foregroundStyle(.green)
        case .failed(let problem):
            Label(strings["firmware.failed.\(problem.rawValue)"], systemImage: "exclamationmark.triangle").foregroundStyle(.orange)
                .fixedSize(horizontal: false, vertical: true)
        }
    }
}

// MARK: - Pages by app

private struct PagesByAppSettings: View {
    let model: AppModel
    @State private var chosen: String?
    @State private var config = HostActionsConfig()
    @State private var problem = false

    private var decks: [KnownDeck] { model.layouts.decks }
    private var deviceId: String? { chosen ?? decks.first?.deviceId }
    private var strings: Strings { model.strings }

    var body: some View {
        Form {
            if let deviceId {
                Section {
                    Picker(strings["settings.decks.deck"], selection: Binding(get: { deviceId }, set: { chosen = $0 })) {
                        ForEach(decks) { Text($0.name).tag($0.deviceId) }
                    }
                    Toggle(strings["settings.pages.follow"], isOn: Binding(
                        get: { config.autoSwitchEnabled },
                        set: { value in change { $0.autoSwitchEnabled = value } }))
                }
                Section(strings["settings.pages.rules"]) {
                    if config.appRules.isEmpty {
                        Text(strings["settings.pages.no_rules"]).foregroundStyle(.secondary)
                    }
                    ForEach(config.appRules, id: \.id) { rule in
                        HStack {
                            Toggle(isOn: Binding(
                                get: { rule.enabled },
                                set: { value in change { c in c.appRules = c.appRules.map { $0.id == rule.id ? with($0) { $0.enabled = value } : $0 } } })) {
                                Text(strings["settings.pages.rule", ["app": rule.appName.isEmpty ? rule.app : rule.appName, "page": rule.pageId]])
                            }
                            Spacer()
                            Button(strings["settings.pages.remove"], role: .destructive) {
                                change { c in c.appRules.removeAll { $0.id == rule.id } }
                            }
                            .buttonStyle(.borderless)
                        }
                    }
                    if problem { Text(strings["settings.not_saved"]).foregroundStyle(.red) }
                    Button(strings["settings.pages.edit"]) { model.openEditor(selecting: deviceId) }
                }
            } else {
                Text(strings["settings.decks.none"]).foregroundStyle(.secondary)
            }
        }
        .onChange(of: deviceId, initial: true) { _, id in
            if let id { config = model.actions.config(for: id) }
        }
    }

    private func change(_ edit: (inout HostActionsConfig) -> Void) {
        guard let deviceId else { return }
        var next = model.actions.config(for: deviceId)
        edit(&next)
        do {
            config = try model.actions.saveConfig(next, for: deviceId)
            problem = false
        } catch {
            problem = true
        }
    }
}

private func with<T>(_ value: T, _ edit: (inout T) -> Void) -> T {
    var copy = value
    edit(&copy)
    return copy
}

// MARK: - Plugins

private struct PluginSettings: View {
    let model: AppModel

    var body: some View {
        let strings = model.strings
        Form {
            Section {
                let names = model.plugins.manifests.compactMap { $0["name"]?.stringValue }
                if let problem = model.pluginLauncher.problem {
                    Text(strings["settings.plugins.problem.\(problem.rawValue)"]).foregroundStyle(.red)
                } else if names.isEmpty {
                    Text(strings["settings.plugins.starting"]).foregroundStyle(.secondary)
                }
                ForEach(names, id: \.self) { name in
                    // First-party plugins name an i18n key; a third-party one its own text.
                    Label(strings[name], systemImage: "puzzlepiece.extension")
                }
            } footer: {
                SectionNote(text: strings["settings.plugins.explain"])
            }
            Section {
                Button(strings["editor.home.open"]) { model.openSmartHome() }
                Button(strings["settings.plugins.open"]) { model.openEditor() }
            }
        }
    }
}

// MARK: - Weather

private struct WeatherSettings: View {
    let model: AppModel

    var body: some View {
        Form {
            Section {
                WeatherView(service: model.weather, strings: model.strings)
            }
        }
    }
}

// MARK: - Approved commands

private struct ApprovedCommandSettings: View {
    let model: AppModel
    @State private var revision = 0

    private struct Approved: Hashable {
        var hash: String
        var command: String
        var place: String
    }

    /// The approved commands that a key on a known deck runs. The allowlist keeps hashes only, so a command no key
    /// names any more cannot be shown, only counted.
    private var approved: (shown: [Approved], others: Int) {
        let hashes = Set(model.actions.approvedHashes)
        var shown: [String: Approved] = [:]
        for deck in model.layouts.decks {
            for (key, action) in model.actions.config(for: deck.deviceId).bindings {
                guard case .shell(let command, let workingDir, _) = action else { continue }
                let hash = CommandAllowlist.hash(command: command, workingDir: workingDir)
                if hashes.contains(hash), shown[hash] == nil {
                    shown[hash] = Approved(hash: hash, command: command, place: "\(deck.name) · \(key)")
                }
            }
        }
        let others = hashes.subtracting(shown.keys).count
        return (shown.values.sorted { $0.place < $1.place }, others)
    }

    var body: some View {
        let strings = model.strings
        let list = approved
        Form {
            Section {
                if list.shown.isEmpty && list.others == 0 {
                    Text(strings["settings.commands.none"]).foregroundStyle(.secondary)
                }
                ForEach(list.shown, id: \.self) { item in
                    HStack(alignment: .firstTextBaseline) {
                        VStack(alignment: .leading, spacing: 2) {
                            Text(item.command).font(.system(.body, design: .monospaced)).lineLimit(2).textSelection(.enabled)
                            Text(item.place).font(.footnote).foregroundStyle(.secondary)
                        }
                        Spacer()
                        Button(strings["settings.commands.revoke"], role: .destructive) { revoke(item.hash) }
                    }
                }
                if list.others > 0 {
                    Text(strings["settings.commands.others", ["n": String(list.others)]]).foregroundStyle(.secondary)
                }
            } footer: {
                SectionNote(text: strings["settings.commands.explain"])
            }
        }
        .id(revision)
    }

    private func revoke(_ hash: String) {
        try? model.actions.revokeHash(hash)
        revision += 1
    }
}

// MARK: - Permissions

private struct PermissionSettings: View {
    let strings: Strings

    var body: some View {
        Form {
            Section {
                PermissionRows(strings: strings)
            } footer: {
                SectionNote(text: strings["settings.permissions.explain"])
            }
        }
    }
}

/// Every permission with what it is for and the way to it, also in the setup guide.
struct PermissionRows: View {
    let strings: Strings
    @State private var accessibility = AXIsProcessTrusted()

    var body: some View {
        Group {
            row("settings.permissions.accessibility", granted: accessibility, pane: "Privacy_Accessibility")
            row("settings.permissions.bluetooth", granted: CBManager.authorization == .allowedAlways, pane: "Privacy_Bluetooth")
            row("settings.permissions.automation", granted: nil, pane: "Privacy_Automation")
            row("settings.permissions.local_network", granted: nil, pane: "Privacy_LocalNetwork")
        }
        .onReceive(NotificationCenter.default.publisher(for: NSApplication.didBecomeActiveNotification)) { _ in
            accessibility = AXIsProcessTrusted()
        }
    }

    /// `granted` nil: macOS does not tell an app whether it has this permission.
    private func row(_ key: String, granted: Bool?, pane: String) -> some View {
        LabeledContent {
            HStack {
                if let granted {
                    Text(strings[granted ? "settings.permissions.allowed" : "settings.permissions.not_allowed"])
                        .foregroundStyle(granted ? Color.secondary : Color.orange)
                }
                Button(strings["settings.permissions.open"]) {
                    open("x-apple.systempreferences:com.apple.preference.security?\(pane)")
                }
            }
            .fixedSize()
        } label: {
            VStack(alignment: .leading, spacing: 2) {
                Text(strings[key])
                Text(strings["\(key).why"]).font(.footnote).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }
        }
    }
}

@MainActor func open(_ url: String) {
    if let url = URL(string: url) { NSWorkspace.shared.open(url) }
}

/// The small grey note under a group, at its left edge as in System Settings.
private struct SectionNote: View {
    let text: String
    var body: some View {
        Text(text).font(.footnote).foregroundStyle(.secondary).multilineTextAlignment(.leading)
            .frame(maxWidth: .infinity, alignment: .leading)
    }
}
