import AppKit
import DeckPultEditorHost
import DeckPultLayouts
import DeckPultLink
import Foundation
import Testing
import WebKit

@testable import DeckPultEditorHost

let testIdentity = HostIdentity(hostId: "3f2b8c1e-5d47-4a90-9c6e-1b7a2d8e4f05", hostName: "Test Mac", appVersion: "0.0.0-test")

func scratchFolder() -> URL {
    let url = FileManager.default.temporaryDirectory.appending(path: "deckpult-editor-\(UUID().uuidString)", directoryHint: .isDirectory)
    try! FileManager.default.createDirectory(at: url, withIntermediateDirectories: true)
    return url
}

@Suite struct EditorFilesTests {
    let folder = scratchFolder()
    var root: URL { folder.appending(path: "editor") }

    init() throws {
        let fm = FileManager.default
        try fm.createDirectory(at: root.appending(path: "assets"), withIntermediateDirectories: true)
        try Data("<!doctype html>".utf8).write(to: root.appending(path: "index.html"))
        try Data("export {}".utf8).write(to: root.appending(path: "assets/app.js"))
        try Data("body{}".utf8).write(to: root.appending(path: "assets/app.css"))
        try Data("secret".utf8).write(to: folder.appending(path: "secret.txt"))
        try Data("hidden".utf8).write(to: root.appending(path: ".env"))
        try fm.createSymbolicLink(at: root.appending(path: "link.txt"), withDestinationURL: folder.appending(path: "secret.txt"))
    }

    func files(_ root: URL?) -> EditorFiles { EditorFiles(root: root, missingTitle: "T <1>", missingMessage: "M & m") }

    @Test func servesFilesWithTheirTypes() {
        let files = files(root)
        #expect(files.response(for: URL(string: "deckpult://editor/")!).body == Data("<!doctype html>".utf8))
        let js = files.response(for: URL(string: "deckpult://editor/assets/app.js")!)
        #expect(js.status == 200 && js.mimeType == "text/javascript")
        #expect(files.response(for: URL(string: "deckpult://editor/assets/app.css")!).mimeType == "text/css")
        #expect(files.response(for: URL(string: "deckpult://editor/index.html")!).mimeType == "text/html")
        #expect(EditorFiles.contentType(for: "text/javascript") == "text/javascript; charset=utf-8")
        #expect(EditorFiles.mimeType(forExtension: "WASM") == "application/wasm")
        #expect(EditorFiles.mimeType(forExtension: "exe") == "application/octet-stream")
    }

    @Test func nothingOutsideTheFolder() {
        let files = files(root)
        for path in ["assets/../../secret.txt", "assets/%2e%2e/%2e%2e/secret.txt", "..%2fsecret.txt", "assets%2f..%2f..%2fsecret.txt",
                     "%2e%2e/secret.txt", ".env", "link.txt", "assets", "a//b", "assets/app.js%00.html", "..%5csecret.txt"] {
            let url = URL(string: "deckpult://editor/\(path)")!
            #expect(files.response(for: url).status == 404, "\(path)")
        }
        #expect(files.response(for: URL(string: "deckpult://other/index.html")!).status == 404)
        #expect(files.response(for: URL(string: "deckpult://editor:8080/index.html")!).status == 404)
        #expect(files.response(for: URL(string: "https://editor/index.html")!).status == 404)
        #expect(files.response(for: URL(string: "deckpult://editor/index.html")!, method: "POST").status == 405)
    }

    @Test func missingEditorSaysSo() {
        let files = files(folder.appending(path: "nothing-here"))
        #expect(files.root == nil)
        let page = files.response(for: EditorFiles.startURL)
        #expect(page.status == 200 && page.mimeType == "text/html")
        let html = String(decoding: page.body, as: UTF8.self)
        #expect(html.contains("T &lt;1&gt;") && html.contains("M &amp; m"))
        #expect(files.response(for: URL(string: "deckpult://editor/assets/app.js")!).status == 404)
    }

    @Test func devServerOnlyOnLoopback() {
        #expect(EditorDevServer.url(from: "http://localhost:5173") == URL(string: "http://localhost:5173/"))
        #expect(EditorDevServer.url(from: "http://127.0.0.1:5173/") == URL(string: "http://127.0.0.1:5173/"))
        for bad in ["https://localhost:5173", "http://example.com:5173", "http://localhost", "http://localhost:5173/x",
                    "http://user@localhost:5173", "http://192.168.1.2:5173", "file:///tmp", "", "http://localhost:5173/?a"] {
            #expect(EditorDevServer.url(from: bad) == nil, "\(bad)")
        }
        #expect(EditorDevServer.url(from: nil) == nil)
    }
}

/// The fixture "editor": an ES module (so a wrong MIME type would stop it), an iframe of the same origin that tries
/// to talk to the app, and functions the test calls.
let fixtureFiles: [String: String] = [
    "index.html": """
        <!doctype html><html><head><meta charset="utf-8"><script type="module" src="fixture.js"></script>
        <link rel="stylesheet" href="style.css"></head><body><iframe src="frame.html"></iframe></body></html>
        """,
    "style.css": "body { margin: 0 }",
    "frame.html": """
        <!doctype html><html><head><script src="frame.js"></script></head><body></body></html>
        """,
    "frame.js": """
        window.webkit.messageHandlers.deckpult.postMessage(JSON.stringify({ id: 99, method: "app.info" }));
        """,
    "fixture.js": """
        const pending = new Map();
        let next = 1;
        window.events = [];
        window.answers = [];
        window.deckpultReceive = (text) => {
          const message = JSON.parse(text);
          if (message.event) { window.events.push(message); return; }
          window.answers.push(message);
          const resolve = pending.get(message.id);
          pending.delete(message.id);
          if (resolve) resolve(message);
        };
        const call = (method, params) => new Promise((resolve) => {
          const id = next++;
          pending.set(id, resolve);
          const request = params === undefined ? { id, method } : { id, method, params };
          window.webkit.messageHandlers.deckpult.postMessage(JSON.stringify(request));
        });
        window.run = async () => {
          const out = {};
          out.info = await call("app.info");
          out.list = await call("devices.list");
          out.save = await call("layout.save", { deviceId: "dp-a1b2c3d4e5f6",
            layout: { format: 1, pages: [{ pageId: "home", cols: 3, rows: 2, tiles: [] }] } });
          out.get = await call("layout.get", { deviceId: "dp-a1b2c3d4e5f6" });
          out.bad = await call("layout.get", {});
          out.traversal = (await fetch("assets/%2e%2e/%2e%2e/secret.txt")).status;
          out.missing = (await fetch("nope.js")).status;
          out.cssType = (await fetch("style.css")).headers.get("content-type");
          try { await fetch("https://example.invalid/"); out.network = "reached"; } catch { out.network = "blocked"; }
          return JSON.stringify(out);
        };
        window.ready = true;
        """,
]

@MainActor
@Suite(.serialized, .timeLimit(.minutes(1))) struct EditorWebViewTests {
    let folder = scratchFolder()
    let registry = DeviceRegistry(identity: testIdentity)
    let sync: LayoutSync
    let controller: EditorWindowController

    init() throws {
        _ = NSApplication.shared
        let root = folder.appending(path: "editor")
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        for (name, text) in fixtureFiles { try Data(text.utf8).write(to: root.appending(path: name)) }
        try Data("secret".utf8).write(to: folder.appending(path: "secret.txt"))
        let store = DocumentStore(root: folder.appending(path: "data"))
        try store.save(DeckRecord(deviceId: "dp-a1b2c3d4e5f6", name: "Desk"))
        let sync = LayoutSync(store: store, registry: registry)
        sync.start()
        self.sync = sync
        controller = EditorWindowController(
            files: EditorFiles(root: root, missingTitle: "x", missingMessage: "y"), title: "Editor",
            makeBridge: { post in
                EditorBridge(sync: sync, info: .init(appVersion: "9.9", language: "en"), forgetKey: { _ in }, post: post)
            })
    }

    func js(_ script: String) async throws -> Any? {
        try await controller.webView.callAsyncJavaScript(script, arguments: [:], in: nil, contentWorld: .page)
    }

    func loaded() async -> Bool {
        let deadline = ContinuousClock.now + .seconds(20)
        while ContinuousClock.now < deadline {
            if (try? await js("return window.ready === true")) as? Bool == true { return true }
            try? await Task.sleep(for: .milliseconds(20))
        }
        return false
    }

    @Test func fixturePageDrivesTheBridge() async throws {
        #expect(await loaded(), "the fixture page did not load (wrong MIME type or scheme handler?)")
        let text = try #require(try await js("return await window.run()") as? String)
        let out = try JSONValue.parse(text)
        #expect(out["info"]?["result"] == ["platform": "macos", "appVersion": "9.9", "language": "en"])
        #expect(out["list"]?["result"]?["selected"] == .null)
        #expect(out["save"]?["result"]?["layout"]?["revision"] == 0)
        #expect(out["get"]?["result"]?["sync"]?["state"] == "draft")
        #expect(out["bad"]?["error"]?["code"] == "bad_request")
        #expect(out["traversal"] == 404)
        #expect(out["missing"] == 404)
        #expect(out["cssType"] == "text/css; charset=utf-8")
        #expect(out["network"] == "blocked")

        // Events reach the page after app.info.
        controller.bridge.select("dp-a1b2c3d4e5f6")
        try sync.rename("dp-a1b2c3d4e5f6", to: "Renamed")
        let deadline = ContinuousClock.now + .seconds(5)
        var events: [String] = []
        while ContinuousClock.now < deadline {
            events = (try? await js("return window.events.map(e => e.event)")) as? [String] ?? []
            if events.contains("devices.changed") { break }
            try await Task.sleep(for: .milliseconds(20))
        }
        #expect(events.contains("device.select"))
        #expect(events.contains("devices.changed"))

        // The iframe's message was refused and never answered.
        #expect(controller.refusedMessages >= 1)
        let answered99 = try await js("return window.answers.some(a => a.id === 99)") as? Bool
        #expect(answered99 == false)
    }

    @Test func navigationAndNewWindowsAreRefused() async throws {
        #expect(await loaded())
        _ = try await js("window.open('deckpult://editor/index.html'); location.href = 'https://example.invalid/'; return 1")
        let deadline = ContinuousClock.now + .seconds(5)
        while ContinuousClock.now < deadline, controller.refusedNavigations.count < 2 {
            try await Task.sleep(for: .milliseconds(20))
        }
        #expect(controller.refusedNavigations.contains(URL(string: "https://example.invalid/")!))
        #expect(controller.refusedNavigations.contains(URL(string: "deckpult://editor/index.html")!))
        #expect(controller.webView.url?.scheme == "deckpult")
        #expect((try? await js("return window.ready === true")) as? Bool == true, "still the same page")
    }

    @Test func developerToolsOnlyInDebugBuilds() {
        #if DEBUG
            #expect(controller.webView.isInspectable)
        #else
            #expect(!controller.webView.isInspectable)
        #endif
        #expect(!controller.webView.configuration.websiteDataStore.isPersistent)
    }
}
