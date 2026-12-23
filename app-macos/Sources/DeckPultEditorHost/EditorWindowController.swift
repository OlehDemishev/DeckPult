import AppKit
import DeckPultLayouts
import Foundation
import WebKit
import os

/// `DECKPULT_EDITOR_URL`: loads the editor from Vite's dev server instead of the bundled files. The app honours it in
/// debug builds only, and only for `http://localhost:<port>` or `http://127.0.0.1:<port>` (docs/EDITOR.md, "App side").
public enum EditorDevServer {
    public static let variable = "DECKPULT_EDITOR_URL"

    public static func url(from value: String?) -> URL? {
        guard let value, let components = URLComponents(string: value), components.scheme == "http",
              let host = components.host, host == "localhost" || host == "127.0.0.1",
              let port = components.port, (1...65535).contains(port),
              components.user == nil, components.password == nil, components.query == nil, components.fragment == nil,
              components.path.isEmpty || components.path == "/"
        else { return nil }
        return URL(string: "http://\(host):\(port)/")
    }
}

extension EditorFiles {
    /// The origin messages must come from.
    public struct Origin: Sendable, Equatable {
        public var scheme: String
        public var host: String
        public var port: Int

        public static let bundled = Origin(scheme: EditorFiles.scheme, host: EditorFiles.host, port: 0)

        public init(scheme: String, host: String, port: Int) {
            self.scheme = scheme
            self.host = host
            self.port = port
        }

        init?(url: URL) {
            guard let scheme = url.scheme?.lowercased(), let host = url.host?.lowercased() else { return nil }
            self.init(scheme: scheme, host: host, port: url.port ?? 0)
        }

        @MainActor init(_ origin: WKSecurityOrigin) {
            self.init(scheme: origin.protocol.lowercased(), host: origin.host.lowercased(), port: origin.port)
        }
    }
}

/// Serves `deckpult://editor/...` from `EditorFiles`, with the MIME type and a content security policy.
final class EditorSchemeHandler: NSObject, WKURLSchemeHandler {
    let files: EditorFiles

    init(files: EditorFiles) { self.files = files }

    func webView(_ webView: WKWebView, start task: any WKURLSchemeTask) {
        guard let url = task.request.url else {
            task.didFailWithError(URLError(.badURL))
            return
        }
        let answer = files.response(for: url, method: task.request.httpMethod ?? "GET")
        let headers = [
            "Content-Type": EditorFiles.contentType(for: answer.mimeType),
            "Content-Length": String(answer.body.count),
            "Content-Security-Policy": EditorFiles.contentSecurityPolicy,
            "X-Content-Type-Options": "nosniff",
            "Cache-Control": "no-store",
        ]
        guard let response = HTTPURLResponse(url: url, statusCode: answer.status, httpVersion: "HTTP/1.1",
                                             headerFields: headers)
        else {
            task.didFailWithError(URLError(.cannotParseResponse))
            return
        }
        task.didReceive(response)
        if task.request.httpMethod != "HEAD" { task.didReceive(answer.body) }
        task.didFinish()
    }

    func webView(_ webView: WKWebView, stop task: any WKURLSchemeTask) {}
}

/// Keeps WebKit's strong reference to a message handler from keeping the window controller alive.
private final class WeakMessageHandler: NSObject, WKScriptMessageHandler {
    weak var target: (any WKScriptMessageHandler)?
    init(_ target: any WKScriptMessageHandler) { self.target = target }
    func userContentController(_ controller: WKUserContentController, didReceive message: WKScriptMessage) {
        target?.userContentController(controller, didReceive: message)
    }
}

/// The one editor window: a WKWebView showing the editor and the bridge to the app.
///
/// Messages are accepted only from the main frame of the editor's origin; every navigation elsewhere and every new
/// window is refused; the web view keeps no data on disk; developer tools exist in debug builds only.
@MainActor
public final class EditorWindowController: NSObject, NSWindowDelegate, WKNavigationDelegate, WKUIDelegate,
    WKScriptMessageHandler
{
    public static let messageHandlerName = "deckpult"

    public let window: NSWindow
    public let webView: WKWebView
    public private(set) var bridge: EditorBridge!
    private let origin: EditorFiles.Origin
    private let startURL: URL
    private let schemeHandler: EditorSchemeHandler
    /// Runs when the window closed.
    public var onClose: (() -> Void)?
    /// Messages refused because of their frame or origin (for tests and diagnostics).
    public private(set) var refusedMessages = 0
    /// Navigations refused (for tests and diagnostics).
    public private(set) var refusedNavigations: [URL] = []

    static let log = Logger(subsystem: "org.deckpult.app", category: "editor")

    /// - Parameters:
    ///   - makeBridge: builds the bridge, given the function that posts a text message to the page.
    public init(files: EditorFiles, devServer: URL? = nil, title: String,
                makeBridge: (@escaping @MainActor (String) -> Void) -> EditorBridge) {
        schemeHandler = EditorSchemeHandler(files: files)
        if let devServer, let devOrigin = EditorFiles.Origin(url: devServer) {
            origin = devOrigin
            startURL = devServer
        } else {
            origin = .bundled
            startURL = EditorFiles.startURL
        }

        let configuration = WKWebViewConfiguration()
        configuration.websiteDataStore = .nonPersistent()
        configuration.setURLSchemeHandler(schemeHandler, forURLScheme: EditorFiles.scheme)
        configuration.preferences.javaScriptCanOpenWindowsAutomatically = false
        configuration.preferences.isElementFullscreenEnabled = false
        configuration.mediaTypesRequiringUserActionForPlayback = .all
        webView = WKWebView(frame: NSRect(x: 0, y: 0, width: 1100, height: 760), configuration: configuration)
        #if DEBUG
            webView.isInspectable = true
        #else
            webView.isInspectable = false
        #endif
        webView.allowsBackForwardNavigationGestures = false
        webView.allowsMagnification = false

        window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 1100, height: 760),
            styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
        window.title = title
        window.contentMinSize = NSSize(width: 900, height: 560) // the page's own smallest size (editor/src/App.svelte)
        window.isReleasedWhenClosed = false
        window.contentView = webView
        window.center()
        super.init()

        configuration.userContentController.add(WeakMessageHandler(self), contentWorld: .page,
                                                name: Self.messageHandlerName)
        webView.navigationDelegate = self
        webView.uiDelegate = self
        window.delegate = self
        bridge = makeBridge { [weak self] text in self?.post(text) }
        webView.load(URLRequest(url: startURL))
    }

    /// Brings the window forward, with `deviceId` chosen if given.
    public func show(selecting deviceId: String?) {
        if let deviceId { bridge.select(deviceId) }
        window.makeKeyAndOrderFront(nil)
        NSApplication.shared.activate()
    }

    public func close() { window.close() }

    // MARK: - Bridge

    private func post(_ text: String) {
        webView.callAsyncJavaScript(
            "if (typeof window.deckpultReceive === 'function') window.deckpultReceive(text);",
            arguments: ["text": text], in: nil, in: .page, completionHandler: nil)
    }

    public func userContentController(_ controller: WKUserContentController, didReceive message: WKScriptMessage) {
        guard message.webView === webView, message.frameInfo.isMainFrame,
              EditorFiles.Origin(message.frameInfo.securityOrigin) == origin,
              let text = message.body as? String
        else {
            refusedMessages += 1
            Self.log.error("refused a message from another frame or origin")
            return
        }
        bridge.receive(text)
    }

    // MARK: - Navigation

    private func isAllowed(_ url: URL?) -> Bool {
        guard let url, let other = EditorFiles.Origin(url: url) else { return false }
        return other == origin
    }

    public func webView(_ webView: WKWebView, decidePolicyFor action: WKNavigationAction,
                        preferences: WKWebpagePreferences,
                        decisionHandler: @escaping @MainActor (WKNavigationActionPolicy, WKWebpagePreferences) -> Void) {
        guard action.targetFrame != nil, !action.shouldPerformDownload, isAllowed(action.request.url) else {
            if let url = action.request.url { refusedNavigations.append(url) }
            Self.log.error("refused a navigation away from the editor")
            decisionHandler(.cancel, preferences)
            return
        }
        decisionHandler(.allow, preferences)
    }

    public func webView(_ webView: WKWebView, didStartProvisionalNavigation navigation: WKNavigation!) {
        // A new page must ask for app.info again before it gets events.
        bridge.pageLoaded()
    }

    public func webView(_ webView: WKWebView, didFinish navigation: WKNavigation!) {
        let url = webView.url?.absoluteString ?? "-"
        // Diagnostics only: how many elements the page built (no content).
        webView.evaluateJavaScript("document.body ? document.body.getElementsByTagName('*').length : 0") { count, _ in
            Self.log.info("editor loaded \(url, privacy: .public): \((count as? Int) ?? -1) elements")
        }
    }

    public func webView(_ webView: WKWebView, didFail navigation: WKNavigation!, withError error: any Error) {
        Self.log.error("editor failed to load: \(String(describing: error), privacy: .public)")
    }

    public func webView(_ webView: WKWebView, didFailProvisionalNavigation navigation: WKNavigation!,
                        withError error: any Error) {
        Self.log.error("editor failed to load: \(String(describing: error), privacy: .public)")
    }

    public func webViewWebContentProcessDidTerminate(_ webView: WKWebView) {
        Self.log.error("editor web content process ended; reloading")
        webView.load(URLRequest(url: startURL))
    }

    public func webView(_ webView: WKWebView, createWebViewWith configuration: WKWebViewConfiguration,
                        for action: WKNavigationAction, windowFeatures: WKWindowFeatures) -> WKWebView? {
        if let url = action.request.url { refusedNavigations.append(url) }
        return nil
    }

    /// `<input type=file>`: the system's open panel, as a sheet on the editor window.
    public func webView(_ webView: WKWebView, runOpenPanelWith parameters: WKOpenPanelParameters,
                        initiatedByFrame frame: WKFrameInfo,
                        completionHandler: @escaping @MainActor ([URL]?) -> Void) {
        let panel = NSOpenPanel()
        panel.allowsMultipleSelection = parameters.allowsMultipleSelection
        panel.canChooseDirectories = parameters.allowsDirectories
        panel.canChooseFiles = true
        panel.resolvesAliases = true
        panel.beginSheetModal(for: window) { response in
            completionHandler(response == .OK ? panel.urls : nil)
        }
    }

    // MARK: - Window

    public func windowWillClose(_ notification: Notification) {
        bridge.close()
        webView.stopLoading()
        onClose?()
    }
}
