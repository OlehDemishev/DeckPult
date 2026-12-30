import DeckKit
import DeckUI
import SwiftUI

@main
struct DeckApp: App {
    @State private var deck = Deck(store: KeychainPairingStore())

    var body: some Scene {
        WindowGroup { RootView(deck: deck) }
    }
}
