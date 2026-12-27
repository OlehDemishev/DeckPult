import DeckKit
import DeckPultProtocol
import SwiftUI

/// All pages of the deck, and the way to the settings.
struct PagesSheet: View {
    let deck: Deck
    let strings: Texts
    let connectOther: () -> Void
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            List {
                ForEach(deck.layout?.pages ?? [], id: \.pageID) { page in
                    Button {
                        deck.show(page.pageID)
                        dismiss()
                    } label: {
                        HStack(spacing: 14) {
                            miniature(page)
                            Text(page.name).foregroundStyle(.primary)
                            Spacer()
                            if page.pageID == deck.pageId { Image(systemName: "checkmark").fontWeight(.semibold).foregroundStyle(.tint) }
                        }
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .accessibilityAddTraits(page.pageID == deck.pageId ? .isSelected : [])
                }
            }
            .navigationTitle(strings["ios.pages.title"])
            .toolbar {
                ToolbarItem(placement: .primaryAction) {
                    NavigationLink { SettingsView(deck: deck, strings: strings, connectOther: connectOther) } label: { Image(systemName: "gearshape") }
                        .accessibilityLabel(strings["ios.settings.title"])
                }
                ToolbarItem(placement: .cancellationAction) { Button(strings["ios.settings.done"]) { dismiss() } }
            }
            #if os(iOS)
            .navigationBarTitleDisplayMode(.inline)
            #endif
        }
        .presentationDetents([.medium, .large])
    }

    /// The colours of the page's first tiles: enough to know it again.
    private func miniature(_ page: DPPage) -> some View {
        let palette = Palette(light: deck.light)
        return VStack(spacing: 2) {
            ForEach(0..<2, id: \.self) { row in
                HStack(spacing: 2) {
                    ForEach(0..<3, id: \.self) { col in
                        let index = row * 3 + col
                        RoundedRectangle(cornerRadius: 2.5)
                            .fill(page.tiles.indices.contains(index) ? palette.tile(color: page.tiles[index].bgColor, index: index, on: false, neutral: false).full.color : palette.neutral.color)
                    }
                }
            }
        }
        .padding(4).frame(width: 44, height: 32).background(palette.ground.color, in: RoundedRectangle(cornerRadius: 7, style: .continuous)).accessibilityHidden(true)
    }
}

struct SettingsView: View {
    let deck: Deck
    let strings: Texts
    let connectOther: () -> Void
    @AppStorage("keepAwake") private var keepAwake = true
    @AppStorage("vibration") private var vibration = true
    @AppStorage("systemColors") private var systemColors = false

    var body: some View {
        Form {
            Section(strings["ios.settings.computer"]) {
                HStack {
                    Image(systemName: "desktopcomputer").foregroundStyle(.secondary)
                    Text(deck.hostName.isEmpty ? strings["ios.settings.computer"] : deck.hostName)
                    Spacer()
                    Text(strings[deck.status == .connected ? "ios.settings.connected" : "ios.settings.searching"]).foregroundStyle(.secondary)
                }
                Button(strings["ios.settings.other_computer"], action: connectOther)
            }
            Section {
                Toggle(strings["ios.settings.keep_awake"], isOn: $keepAwake)
                #if os(iOS)
                // An iPad has nothing to vibrate with.
                if UIDevice.current.userInterfaceIdiom == .phone { Toggle(strings["ios.settings.vibration"], isOn: $vibration) }
                #endif
                Toggle(strings["ios.settings.system_colors"], isOn: $systemColors)
            }
        }
        .formStyle(.grouped)
        .navigationTitle(strings["ios.settings.title"])
    }
}
