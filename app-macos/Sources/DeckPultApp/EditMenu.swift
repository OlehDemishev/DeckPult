import AppKit
import DeckPultCore
import os

/// Copy, paste, undo and their friends in the editor window. A menu-bar (accessory) app shows no menu bar, but AppKit
/// still finds key equivalents in the main menu; WKWebView hands Cmd-C, Cmd-Z, ... to the page first and, if the page
/// does not take them, to these items. Without them the shortcuts would do nothing.
@MainActor
enum EditMenu {
    private static let log = Logger(subsystem: "org.deckpult.app", category: "editor")

    /// Adds an Edit menu to the main menu unless one with Copy is there already. Safe to call more than once.
    static func install(strings: Strings) {
        let application = NSApplication.shared
        let main: NSMenu
        if let existing = application.mainMenu {
            main = existing
        } else {
            main = NSMenu()
            main.addItem(NSMenuItem())  // the application menu's place
            application.mainMenu = main
        }
        let hasCopy = main.items.contains { item in
            item.submenu?.items.contains { $0.action == #selector(NSText.copy(_:)) } == true
        }
        guard !hasCopy else { return }

        let edit = NSMenu(title: strings["shell.menu.edit"])
        func add(_ key: String, _ action: Selector, _ equivalent: String, _ modifiers: NSEvent.ModifierFlags = .command) {
            let item = NSMenuItem(title: strings[key], action: action, keyEquivalent: equivalent)
            item.keyEquivalentModifierMask = modifiers
            edit.addItem(item)
        }
        add("shell.menu.undo", Selector(("undo:")), "z")
        add("shell.menu.redo", Selector(("redo:")), "z", [.command, .shift])
        edit.addItem(.separator())
        add("shell.menu.cut", #selector(NSText.cut(_:)), "x")
        add("shell.menu.copy", #selector(NSText.copy(_:)), "c")
        add("shell.menu.paste", #selector(NSText.paste(_:)), "v")
        add("shell.menu.select_all", #selector(NSText.selectAll(_:)), "a")
        let item = NSMenuItem(title: edit.title, action: nil, keyEquivalent: "")
        item.submenu = edit
        main.addItem(item)
        log.info("Edit menu installed")
    }
}
