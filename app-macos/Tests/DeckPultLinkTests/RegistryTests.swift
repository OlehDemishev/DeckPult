import DeckPultProtocol
import Foundation
import Testing

@testable import DeckPultLink

@MainActor
@Suite struct RegistryTests {
    let clock = ManualLinkClock()
    let registry: DeviceRegistry

    init() {
        registry = DeviceRegistry(identity: testIdentity, clock: clock, autoTick: false)
    }

    /// Adopts a fake channel and lets the deck say Hello on it.
    @discardableResult
    private func connect(_ kind: LinkKind, device: String = "dp-a1b2c3d4e5f6", version: UInt32 = DeckPultProtocol.version)
        -> (FakeChannel, LinkID)
    {
        let channel = FakeChannel(kind, name: "\(kind)")
        let id = registry.adopt(channel, events: channel.events, opening: kind == .usb ? .hostPings : .deckSendsHello)!
        registry.handle(.envelope(encoded(envelope(seq: 1, .hello(hello(device, version: version))))), from: id)
        return (channel, id)
    }

    @Test func mergesLinksOfOneDeviceAndPrefersUSB() throws {
        let (wifi, _) = connect(.wifi)
        let (usb, _) = connect(.usb)
        #expect(registry.devices.count == 1)
        #expect(registry.devices[0].links == [.usb, .wifi])
        #expect(registry.devices[0].activeLink == .usb)

        wifi.clearSent()
        usb.clearSent()
        #expect(try registry.send(.activePage(.with { $0.pageID = "main" }), to: "dp-a1b2c3d4e5f6") == .usb)
        #expect(usb.sent.map(\.activePage.pageID) == ["main"])
        #expect(wifi.sent.isEmpty)
    }

    @Test func failsOverToNextLinkAndSendsOnlyOnce() throws {
        let (wifi, wifiID) = connect(.wifi)
        let (usb, usbID) = connect(.usb)
        registry.handle(.closed(.transportClosed), from: usbID)
        #expect(registry.devices.first?.links == [.wifi])

        wifi.clearSent()
        #expect(try registry.send(.activePage(.with { $0.pageID = "p2" }), to: "dp-a1b2c3d4e5f6") == .wifi)
        #expect(wifi.sent.count == 1)
        #expect(!usb.sent.contains { $0.activePage.pageID == "p2" })

        registry.handle(.closed(.transportClosed), from: wifiID)
        #expect(registry.devices.isEmpty)
        #expect(throws: LinkError.notConnected) { try registry.send(.ping(DPPing()), to: "dp-a1b2c3d4e5f6") }
    }

    @Test func idleBestLinkFailsOver() {
        let (_, wifiID) = connect(.wifi)
        let (usb, _) = connect(.usb)
        // Wi-Fi keeps answering; USB stays silent.
        clock.advance(by: .seconds(10))
        registry.handle(.envelope(encoded(envelope(seq: 2, .pong(DPPong())))), from: wifiID)
        clock.advance(by: .seconds(5))
        registry.tick()
        #expect(usb.closedReason == .idle)
        #expect(registry.devices.first?.links == [.wifi])
    }

    @Test func newWifiLinkReplacesOlderOne() {
        let (first, _) = connect(.wifi)
        let (second, _) = connect(.wifi)
        #expect(first.closedReason == .replaced)
        #expect(second.closedReason == nil)
        #expect(registry.devices.first?.links == [.wifi])
    }

    @Test func linkWithoutHelloIsNotADevice() {
        let channel = FakeChannel(.wifi)
        registry.adopt(channel, events: channel.events, opening: .deckSendsHello)
        #expect(registry.devices.isEmpty)
        #expect(throws: LinkError.notConnected) { try registry.send(.ping(DPPing()), to: "dp-a1b2c3d4e5f6") }
        clock.advance(by: .seconds(5))
        registry.tick()
        #expect(channel.closedReason == .noHello)
        #expect(registry.linkCount == 0)
    }

    @Test func restrictsSetupMessagesToCableLinks() {
        connect(.wifi)
        #expect(throws: LinkError.notConnected) {
            try registry.send(.wifiConfig(DPWifiConfig()), to: "dp-a1b2c3d4e5f6", over: [.usb, .bluetooth])
        }
    }

    @Test func showsFirmwareMismatch() {
        connect(.usb, version: 99)
        #expect(registry.devices.first?.firmwareMismatch == true)
        #expect(throws: LinkError.firmwareMismatch) {
            try registry.send(.activePage(.with { $0.pageID = "x" }), to: "dp-a1b2c3d4e5f6")
        }
    }

    @Test func keepsDevicesApartAndTracksWifiStatus() async {
        connect(.usb, device: "dp-000000000001")
        let (_, second) = connect(.usb, device: "dp-000000000002")
        #expect(registry.devices.map(\.id) == ["dp-000000000001", "dp-000000000002"])

        let messages = registry.messages()
        let status = DPWifiStatus.with { $0.state = .connected; $0.ssid = "Home" }
        registry.handle(.envelope(encoded(envelope(seq: 2, .wifiStatus(status)))), from: second)
        #expect(registry.devices[1].wifiStatus == status)
        #expect(registry.devices[0].wifiStatus == nil)

        var iterator = messages.makeAsyncIterator()
        let received = await iterator.next()
        #expect(received?.deviceId == "dp-000000000002")
        #expect(received?.envelope.wifiStatus == status)
    }

    @Test func disconnectsOnlyRequestedKinds() {
        let (wifi, _) = connect(.wifi)
        let (usb, _) = connect(.usb)
        registry.disconnect(deviceId: "dp-a1b2c3d4e5f6", kinds: [.wifi])
        #expect(wifi.closedReason == .local)
        #expect(usb.closedReason == nil)
        #expect(registry.devices.first?.links == [.usb])
    }

    @Test func refusesLinksWithoutIdentity() {
        let bare = DeviceRegistry(clock: clock, autoTick: false)
        let channel = FakeChannel(.usb)
        #expect(bare.adopt(channel, events: channel.events, opening: .hostPings) == nil)
        #expect(channel.closedReason == .local)
    }

    @Test func eventsFromStreamAreHandled() async {
        let channel = FakeChannel(.usb)
        let (stream, continuation) = AsyncStream.makeStream(of: ChannelEvent.self)
        registry.adopt(channel, events: stream, opening: .hostPings)
        continuation.yield(.log("boot"))
        continuation.yield(.envelope(encoded(envelope(seq: 1, .hello(hello())))))
        #expect(await eventually { registry.devices.count == 1 })
        continuation.yield(.closed(.transportClosed))
        #expect(await eventually { registry.devices.isEmpty })
    }
}

