import CryptoKit
import DeckPultProtocol
import Foundation
import Observation
import os

/// Runs the Wi-Fi server while at least one deck has a link key, and sets decks up for Wi-Fi over USB.
@MainActor
@Observable
public final class WifiService {
    /// The port decks connect to, while listening.
    public private(set) var port: UInt16?
    public var isListening: Bool { port != nil }

    /// The web deck can be offered: its page is part of this build.
    public var hasWebDeck: Bool { configuration.webDeck != nil }
    /// Keys of web decks that were invited and have not connected yet. They reach the key store only then.
    @ObservationIgnored private let invited = OSAllocatedUnfairLock(initialState: [String: Data]())

    @ObservationIgnored private let vault: LinkKeyVault
    @ObservationIgnored private let registry: DeviceRegistry
    @ObservationIgnored private let configuration: WifiServer.Configuration
    @ObservationIgnored private let hostAddress: @Sendable () -> String?
    @ObservationIgnored private let portChanged: @MainActor (UInt16) -> Void
    @ObservationIgnored private var server: WifiServer?
    @ObservationIgnored private var refreshing: Task<Void, Never>?
    @ObservationIgnored private let retryDelay: Duration
    @ObservationIgnored private var retry: Task<Void, Never>?

    /// - Parameters:
    ///   - retryDelay: how long to wait before listening again after it failed (no network yet, network restarted).
    ///   - hostAddress: the address put into `WifiConfig.host_address` (see `HostAddress.current`).
    ///   - portChanged: called with the port each time the server starts (the app remembers it as the next fallback).
    public init(vault: LinkKeyVault, registry: DeviceRegistry, configuration: WifiServer.Configuration = .init(),
                retryDelay: Duration = .seconds(15),
                hostAddress: @escaping @Sendable () -> String? = HostAddress.current,
                portChanged: @escaping @MainActor (UInt16) -> Void = { _ in }) {
        self.vault = vault
        self.registry = registry
        self.configuration = configuration
        self.retryDelay = retryDelay
        self.hostAddress = hostAddress
        self.portChanged = portChanged
    }

    public enum SetupError: Error, Sendable, Equatable {
        /// The deck has no USB (or Bluetooth) link; `WifiConfig` is accepted only there.
        case notConnectedByCable
        /// The server could not listen on any port.
        case noListener
        /// The key could not be stored or deleted.
        case keyStore
        /// The message could not be sent.
        case send(LinkError)
    }

    /// Links over which `WifiConfig` may travel (docs/LINK.md: USB or Bluetooth only).
    public static let setupLinks: Set<LinkKind> = [.usb, .bluetooth]

    /// Starts or stops the server to match the keys in the vault. Serialised: concurrent calls wait for each other.
    public func refresh() async {
        let previous = refreshing
        let task = Task { [weak self] in
            await previous?.value
            await self?.reconcile()
        }
        refreshing = task
        await task.value
    }

    private func reconcile() async {
        let stored = await vault.deviceIds()
        let hasKeys = !stored.isEmpty || invited.withLock { !$0.isEmpty }
        if hasKeys, server == nil {
            guard let registryIdentity = registry.identity else { return }
            let vault = self.vault
            let registry = self.registry
            let invited = self.invited
            let server = WifiServer(
                configuration: configuration, hostId: registryIdentity.hostId,
                keyLookup: { deviceId in
                    if let key = invited.withLock({ $0[deviceId] }) { return key }
                    return await vault.key(for: deviceId)
                },
                onFailure: { [weak self] in Task { @MainActor in self?.serverFailed() } },
                onLink: { [weak self] connection, events in
                    let deviceId = connection.deviceId
                    Task { @MainActor in
                        if let deviceId { await self?.accepted(deviceId) }
                        registry.adopt(connection, events: events, opening: .deckSendsHello)
                    }
                })
            do {
                let port = try await server.start()
                self.server = server
                self.port = port
                portChanged(port)
            } catch {
                Log.wifi.error("cannot listen: \(String(describing: error), privacy: .public)")
                scheduleRetry()
            }
        } else if !hasKeys, let server {
            server.stop()
            self.server = nil
            port = nil
            Log.wifi.info("no link keys left, listener off")
        } else if !hasKeys {
            Log.wifi.info("no link keys, listener stays off")
        }
    }

    func serverFailed() {
        server = nil
        port = nil
        scheduleRetry()
    }

    private func scheduleRetry() {
        retry?.cancel()
        retry = Task { [weak self, retryDelay] in
            try? await Task.sleep(for: retryDelay)
            guard !Task.isCancelled else { return }
            await self?.refresh()
        }
    }

    // MARK: - Web decks (D-091)

    /// Starts listening and makes a new web deck's id and key. `withdraw` ends the invitation if nobody used it.
    public func invite() async throws(SetupError) -> WebDeckInvitation {
        let deviceId = WebDeckInvitation.newDeviceId()
        let key = SymmetricKey(size: .bits256).withUnsafeBytes { Data($0) }
        invited.withLock { $0[deviceId] = key }
        await refresh()
        guard let port else {
            await withdraw(deviceId)
            throw .noListener
        }
        return WebDeckInvitation(deviceId: deviceId, port: port, key: key)
    }

    /// The invitation of a web deck that connected before, to open it again on its device.
    public func invitation(for deviceId: String) async throws(SetupError) -> WebDeckInvitation {
        guard let key = await vault.key(for: deviceId) else { throw .keyStore }
        await refresh()
        guard let port else { throw .noListener }
        return WebDeckInvitation(deviceId: deviceId, port: port, key: key)
    }

    public func withdraw(_ deviceId: String) async {
        guard invited.withLock({ $0.removeValue(forKey: deviceId) }) != nil else { return }
        await refresh()
    }

    /// An invited web deck proved that it has the key: from now on it may always come back.
    private func accepted(_ deviceId: String) async {
        guard let key = invited.withLock({ $0[deviceId] }) else { return }
        do {
            try await vault.keep(key, for: deviceId)
            invited.withLock { $0[deviceId] = nil }
        } catch {
            // It stays invited until the window closes or the app quits.
            Log.keys.error("storing the link key of \(deviceId, privacy: .public) failed: \(String(describing: error), privacy: .public)")
        }
    }

    /// Sends the deck the network, a new link key and how to find this computer, over its USB (or Bluetooth) link.
    /// The password is used for this one message and kept nowhere.
    public func setUp(deviceId: String, ssid: String, password: String) async throws(SetupError) {
        guard registry.devices.first(where: { $0.id == deviceId })?.links.contains(where: Self.setupLinks.contains) == true
        else { throw .notConnectedByCable }
        guard let identity = registry.identity else { throw .noListener }
        let previousKey = await vault.key(for: deviceId)
        let key: Data
        do {
            key = try await vault.makeKey(for: deviceId)
        } catch {
            throw .keyStore
        }
        await refresh()
        guard let port else {
            await vault.restore(previousKey, for: deviceId)
            await refresh()
            throw .noListener
        }
        let config = DPWifiConfig.with {
            $0.ssid = ssid
            $0.password = password
            $0.hostID = identity.hostId
            $0.linkKey = key
            $0.hostAddress = hostAddress() ?? ""
            $0.port = UInt32(port)
        }
        do {
            try registry.send(.wifiConfig(config), to: deviceId, over: Self.setupLinks)
        } catch {
            // The deck did not get the new key; if it was set up before, it still uses the old one.
            await vault.restore(previousKey, for: deviceId)
            await refresh()
            throw .send(error)
        }
        // An older Wi-Fi link of this deck used the previous key; the deck reconnects with the new one.
        registry.disconnect(deviceId: deviceId, kinds: [.wifi])
        Log.wifi.info("sent Wi-Fi set-up to \(deviceId, privacy: .public)")
    }

    /// Tells the deck to forget the network and its key (if it can be reached by cable), then deletes the key here,
    /// so the deck can no longer connect over Wi-Fi either way.
    public func turnOff(deviceId: String) async throws(SetupError) {
        var sendError: LinkError?
        do {
            try registry.send(.wifiConfig(DPWifiConfig()), to: deviceId, over: Self.setupLinks)
        } catch {
            sendError = error
        }
        registry.disconnect(deviceId: deviceId, kinds: [.wifi])
        do {
            try await vault.removeKey(for: deviceId)
        } catch {
            throw .keyStore
        }
        await refresh()
        if let sendError { throw .send(sendError) }
    }

    /// The deck is forgotten in the app: deletes its key, so it can no longer connect over Wi-Fi.
    public func forget(deviceId: String) async throws(SetupError) {
        registry.disconnect(deviceId: deviceId, kinds: [.wifi])
        do {
            try await vault.removeKey(for: deviceId)
        } catch {
            throw .keyStore
        }
        await refresh()
    }

    /// Stops the server (app quits).
    public func stop() {
        retry?.cancel()
        server?.stop()
        server = nil
        port = nil
    }
}
