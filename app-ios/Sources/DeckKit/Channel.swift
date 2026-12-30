import DeckPultWire
import Foundation
import Network

/// One connection to the computer: a WebSocket with the handshake and encryption of docs/LINK.md ("Handshake and
/// encryption"), seen from the deck. It carries encoded Envelopes.
@MainActor
final class Channel {
    enum Event {
        case open
        case envelope(Data)
        /// Once, as the last event.
        case closed
    }

    private let connection: NWConnection
    private let pairing: Pairing
    private let nonce = WifiHandshake.randomNonce()
    private var secure: SecureChannel?
    private var ended = false
    private let handler: (Event) -> Void

    init(pairing: Pairing, host: String, port: UInt16, handler: @escaping (Event) -> Void) {
        self.pairing = pairing
        self.handler = handler
        let socket = NWProtocolWebSocket.Options()
        socket.autoReplyPing = true
        socket.maximumMessageSize = LinkLimits.maxWifiPacket
        let tcp = NWProtocolTCP.Options()
        tcp.noDelay = true
        tcp.connectionTimeout = 5
        let parameters = NWParameters(tls: nil, tcp: tcp)
        parameters.defaultProtocolStack.applicationProtocols.insert(socket, at: 0)
        // The path needs a URL endpoint.
        var url = URLComponents()
        url.scheme = "ws"
        url.host = host.contains(":") ? "[\(host)]" : host
        url.port = Int(port)
        url.path = "/deck"
        connection = NWConnection(to: url.url.map(NWEndpoint.url) ?? .hostPort(host: .init(host), port: .init(integerLiteral: port)),
                                  using: parameters)
        connection.stateUpdateHandler = { [weak self] state in
            MainActor.assumeIsolated { self?.changed(state) }
        }
        connection.start(queue: .main)
    }

    func send(_ envelope: Data) {
        guard let packet = try? secure?.outgoing.seal(envelope) else { return }
        write(packet)
    }

    func close() {
        guard !ended else { return }
        ended = true
        connection.stateUpdateHandler = nil
        connection.cancel()
        handler(.closed)
    }

    private func changed(_ state: NWConnection.State) {
        switch state {
        case .ready:
            write(WifiHandshake.deckHello(deviceId: pairing.deviceId, nonce: nonce))
            receive()
        case .failed, .cancelled, .waiting: close()  // waiting: nothing there now; the caller tries again
        default: break
        }
    }

    private func write(_ data: Data) {
        let context = NWConnection.ContentContext(identifier: "deck", metadata: [NWProtocolWebSocket.Metadata(opcode: .binary)])
        connection.send(content: data, contentContext: context, completion: .contentProcessed { [weak self] error in
            guard error != nil else { return }
            MainActor.assumeIsolated { self?.close() }
        })
    }

    private func receive() {
        connection.receiveMessage { [weak self] data, context, _, error in
            let binary = (context?.protocolMetadata(definition: NWProtocolWebSocket.definition) as? NWProtocolWebSocket.Metadata)?
                .opcode == .binary
            MainActor.assumeIsolated {
                guard let self, !self.ended else { return }
                guard error == nil, binary, let data, self.take(data) else { return self.close() }
                self.receive()
            }
        }
    }

    /// False: the other side is not the computer that has our key, or breaks the protocol.
    private func take(_ data: Data) -> Bool {
        if secure == nil {
            guard let hostNonce = WifiHandshake.parseHostHello(data) else { return false }
            secure = .deck(linkKey: pairing.key, deckNonce: nonce, hostNonce: hostNonce, deviceId: pairing.deviceId)
            handler(.open)
            return true
        }
        guard let envelope = try? secure?.incoming.open(data) else { return false }
        handler(.envelope(envelope))
        return true
    }
}

/// Finds the computer by its id when it no longer answers at the known address.
@MainActor
final class HostFinder {
    private var browser: NWBrowser?
    private var probe: NWConnection?

    /// Calls `found` once with an address, if there is one before `stop`.
    func find(hostId: String, found: @escaping @MainActor @Sendable (String, UInt16) -> Void) {
        stop()
        let browser = NWBrowser(for: .bonjourWithTXTRecord(type: "_deckpult._tcp", domain: nil), using: .tcp)
        self.browser = browser
        browser.browseResultsChangedHandler = { [weak self] results, _ in
            let endpoint = results.first {
                if case .bonjour(let record) = $0.metadata { return record["id"] == hostId }
                return false
            }?.endpoint
            MainActor.assumeIsolated {
                guard let self, let endpoint, self.probe == nil else { return }
                self.resolve(endpoint, found: found)
            }
        }
        browser.start(queue: .main)
    }

    func stop() {
        browser?.cancel()
        probe?.cancel()
        browser = nil
        probe = nil
    }

    private func resolve(_ endpoint: NWEndpoint, found: @escaping @MainActor @Sendable (String, UInt16) -> Void) {
        let probe = NWConnection(to: endpoint, using: .tcp)
        self.probe = probe
        probe.stateUpdateHandler = { [weak self, weak probe] state in
            MainActor.assumeIsolated {
                guard let self else { return }
                switch state {
                case .ready:
                    if case .hostPort(let host, let port) = probe?.currentPath?.remoteEndpoint {
                        found("\(host)", port.rawValue)
                    }
                    self.stop()
                case .failed, .waiting:
                    self.stop()
                default: break
                }
            }
        }
        probe.start(queue: .main)
    }
}
