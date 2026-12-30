import DeckKit
import DeckPultProtocol
import SwiftUI

/// The whole deck: pages, strips, and what lies over them.
struct DeckView: View {
    let deck: Deck
    let hands: Hands
    let strings: Texts
    let showPages: () -> Void

    var body: some View {
        let palette = Palette(light: deck.light)
        let layers = layers
        ZStack(alignment: .topLeading) {
            palette.ground.color
            ForEach(layers, id: \.self) { id in
                if let page = deck.page(id) {
                    PageLayer(hands: hands, id: id, palette: palette, tint: tint(of: hands.zoom, palette)) {
                        PageView(deck: deck, hands: hands, page: page, metrics: hands.metrics, palette: palette, strings: strings, isCurrent: id == deck.pageId)
                    }
                    .zIndex(hands.zoom?.top == id ? 1 : 0)
                }
            }
            Strips(deck: deck, hands: hands, palette: palette, strings: strings).zIndex(2)
        }
        .frame(width: hands.metrics.size.width, height: hands.metrics.size.height)
        .accessibilityAction(named: strings["ios.pages.title"], showPages)
    }

    private var layers: [String] {
        if let zoom = hands.zoom { return [zoom.below, zoom.top] }
        return [deck.pageId] + (hands.neighbour.map { [$0.page] } ?? []).filter { $0 != deck.pageId }
    }

    /// The ground of the tile a page opens out of.
    private func tint(of zoom: Hands.Zoom?, _ palette: Palette) -> Color {
        guard let zoom, zoom.tile != nil, let page = deck.page(zoom.below),
              let index = page.tiles.firstIndex(where: { $0.kind == .folder && $0.targetPageID == zoom.top })
        else { return palette.ground.color }
        let live = deck.live(zoom.below, page.tiles[index].keyID)
        let isMonth = MonthDay(value: live?.value ?? "") != nil
        return palette.tile(color: live?.color ?? page.tiles[index].bgColor, index: index, on: false, neutral: isMonth).ground.color
    }
}

/// Moves a page without drawing it anew: only this view follows the frames.
private struct PageLayer<Content: View>: View {
    let hands: Hands
    let id: String
    let palette: Palette
    let tint: Color
    @ViewBuilder let content: Content

    var body: some View {
        let size = hands.metrics.size
        if let zoom = hands.zoom, zoom.top == id {
            let open = min(1, max(0, hands.open))
            if let tile = zoom.tile, !hands.calm {
                let frame = CGRect(x: tile.minX * (1 - open), y: tile.minY * (1 - open),
                                   width: tile.width + (size.width - tile.width) * open, height: tile.height + (size.height - tile.height) * open)
                ZStack {
                    palette.ground.color
                    tint.opacity(1 - open)
                    content.opacity(min(1, max(0, open * 1.7 - 0.5))).scaleEffect(0.86 + 0.14 * open)
                }
                .frame(width: size.width, height: size.height)
                .clipShape(Window(frame: frame, radius: min(tile.width, tile.height) * 0.25 * (1 - open)))
                .opacity(min(1, open * 12))
            } else {
                content.background(palette.ground.color).opacity(open)
            }
        } else {
            content.offset(hands.place(of: id))
        }
    }

    private struct Window: Shape {
        var frame: CGRect
        var radius: CGFloat
        func path(in _: CGRect) -> Path { Path(roundedRect: frame, cornerRadius: radius, style: .continuous) }
    }
}

private struct PageView: View {
    let deck: Deck
    let hands: Hands
    let page: DPPage
    let metrics: Metrics
    let palette: Palette
    let strings: Texts
    let isCurrent: Bool

    var body: some View {
        let arrangement = hands.arrangement(page)
        let cell = metrics.cell(cols: arrangement.cols, rows: arrangement.rows)
        // A page of one large tile keeps the type of a normal one.
        let unit = min(cell.width, cell.height, metrics.grid.width / 3) / 100
        ZStack(alignment: .topLeading) {
            header
            ForEach(arrangement.cells, id: \.tile) { cell in
                let frame = hands.frame(cell, in: arrangement)
                TileView(deck: deck, hands: hands, page: page, cell: cell, size: frame.size, unit: unit, palette: palette, strings: strings, isCurrent: isCurrent)
                    .offset(x: frame.minX, y: frame.minY)
            }
        }
        .frame(width: metrics.size.width, height: metrics.size.height, alignment: .topLeading)
        .accessibilityHidden(!isCurrent)
    }

    private var header: some View {
        let hasClock = page.tiles.contains { tile in
            tile.kind == .widget && deck.live(page.pageID, tile.keyID)?.value.wholeMatch(of: /\d{1,2}:\d\d.*/) != nil
        }
        return ZStack {
            HStack(spacing: metrics.title * 0.3) {
                Text(page.name).font(.system(size: metrics.title, weight: .bold)).tracking(-0.4).lineLimit(1).minimumScaleFactor(0.6)
                Image(systemName: "chevron.down").font(.system(size: metrics.title * 0.5, weight: .bold)).foregroundStyle(palette.muted.color)
            }
            .opacity(isCurrent && hands.pressed.contains(.title) ? 0.5 : 1)
            .frame(maxWidth: metrics.header.width / 2 - (metrics.phone && metrics.upright ? 50 : 72), alignment: .leading)
            .frame(maxWidth: .infinity, alignment: .leading)
            .accessibilityElement(children: .ignore).accessibilityLabel(page.name).accessibilityAddTraits([.isButton, .isHeader])
            .accessibilityAction { hands.activate(.title) }
            Dots(count: deck.layout?.pages.count ?? 0, current: deck.layout?.pages.firstIndex { $0.pageID == page.pageID } ?? 0, color: palette.text.color, width: metrics.phone && metrics.upright ? 76 : 120)
            if !hasClock {
                TimelineView(.everyMinute) { time in
                    Text(time.date, format: .dateTime.hour().minute()).font(.system(size: metrics.title * 0.9, weight: .semibold)).monospacedDigit()
                }
                .frame(maxWidth: .infinity, alignment: .trailing)
            }
        }
        .foregroundStyle(palette.text.color).padding(.horizontal, 6)
        .frame(width: metrics.header.width, height: metrics.header.height).offset(x: metrics.header.minX, y: metrics.header.minY)
    }
}

private struct Dots: View {
    let count: Int
    let current: Int
    let color: Color
    let width: CGFloat

    var body: some View {
        if count > 1 {
            // Many pages: smaller dots, not a longer row.
            let side = min(7, width / CGFloat(count) * 0.55)
            HStack(spacing: side * 0.8) {
                ForEach(0..<count, id: \.self) { Capsule().fill(color.opacity($0 == current ? 1 : 0.3)).frame(width: $0 == current ? side * 2.6 : side, height: side) }
            }
            .accessibilityHidden(true)
        }
    }
}

private struct Strips: View {
    let deck: Deck
    let hands: Hands
    let palette: Palette
    let strings: Texts

    var body: some View {
        let metrics = hands.metrics
        let ground = (palette.light ? RGB(value: 0xFFFFFF) : 0x1C1C1F).color
        ZStack(alignment: .topLeading) {
            volume(metrics.volume, ground: ground, upright: metrics.upright)
            key(.home, metrics.home, "house.fill", "deck.page.home", ground)
            key(.colors, metrics.colors, "circle.lefthalf.filled", "ios.strip.colors", ground)
            if let sleep = metrics.sleep { key(.sleep, sleep, "moon.fill", "ios.strip.sleep", ground) }
        }
        .frame(width: metrics.size.width, height: metrics.size.height, alignment: .topLeading)
    }

    private func key(_ key: Hands.Key, _ frame: CGRect, _ symbol: String, _ label: String, _ ground: Color) -> some View {
        let down = hands.pressed.contains(key)
        return Image(systemName: symbol).font(.system(size: frame.width * 0.33, weight: .semibold)).foregroundStyle(palette.muted.color)
            .frame(width: frame.width, height: frame.height).background(ground, in: Circle())
            .scaleEffect(down ? 0.9 : 1).animation(down ? .easeOut(duration: 0.08) : .spring(response: 0.3, dampingFraction: 0.55), value: down)
            .accessibilityElement(children: .ignore).accessibilityLabel(strings[label]).accessibilityAddTraits(.isButton)
            .accessibilityAction { hands.activate(key) }
            .offset(x: frame.minX, y: frame.minY)
    }

    private func volume(_ frame: CGRect, ground: Color, upright: Bool) -> some View {
        let level = hands.volume ?? deck.side?.volume
        let muted = deck.side?.muted == true && hands.volume == nil
        let shown = muted ? 0 : level ?? 0
        let thick = min(frame.width, frame.height)
        let fill = (palette.light ? RGB(value: 0xB9B9C2) : 0xFFFFFF).color
        let covered = shown * max(frame.width, frame.height) > thick * 0.6
        return ZStack(alignment: upright ? .leading : .bottom) {
            ground
            fill.frame(width: upright ? frame.width * shown : nil, height: upright ? nil : frame.height * shown)
                .animation(hands.volume == nil ? .spring(response: 0.3, dampingFraction: 1) : nil, value: shown)
            Image(systemName: muted ? "speaker.slash.fill" : "speaker.wave.2.fill").font(.system(size: thick * 0.32, weight: .semibold))
                .foregroundStyle(covered ? RGB(value: 0x55555B).color : palette.muted.color).frame(width: thick, height: thick)
        }
        .frame(width: frame.width, height: frame.height).clipShape(Capsule())
        .opacity(level == nil ? 0.45 : 1)
        .accessibilityElement(children: .ignore).accessibilityLabel(strings["deck.tile.volume"])
        .accessibilityValue(level.map { "\(Int(($0 * 100).rounded()))%" } ?? "")
        .accessibilityAdjustableAction { deck.changeVolume(by: $0 == .increment ? 5 : -5) }
        .offset(x: frame.minX, y: frame.minY)
    }
}
