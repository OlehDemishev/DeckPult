import DeckKit
import DeckPultProtocol
import SwiftUI

/// One tile: a picture or symbol, a value, a ring, a level or a month, with its label.
struct TileView: View {
    let deck: Deck
    let hands: Hands
    let page: DPPage
    let cell: Arrangement.Cell
    let size: CGSize
    /// A hundredth of a one-cell tile's shorter side: all sizes follow it, whatever the tile spans.
    let unit: CGFloat
    let palette: Palette
    let strings: Texts
    /// The current page: only its tiles answer to fingers.
    let isCurrent: Bool

    private var tile: DPTile { page.tiles[cell.tile] }

    var body: some View {
        let live = deck.live(page.pageID, tile.keyID)
        let on = live?.isOn == true
        let useOn = on && tile.hasToggleOn
        let label = live?.label ?? (useOn ? tile.toggleOn.label : tile.label)
        let icon = live?.iconId ?? (useOn ? tile.toggleOn.iconID : tile.iconID)
        let color = live?.color ?? (useOn ? tile.toggleOn.bgColor : tile.bgColor)
        let isDial = tile.kind == .encoder
        let turning = isCurrent && hands.dial?.key == tile.keyID ? hands.dial?.level : nil
        let progress = turning.map { Double($0) / 100 } ?? live?.progress
        let month = MonthDay(value: live?.value ?? "")
        let value = turning.map { "\($0)%" } ?? (month != nil ? "" : live?.value ?? "")
        let isWidget = tile.kind == .widget && progress == nil
        // A plain colour to choose is shown as it is.
        let isSwatch = [.host, .hid, .toggle].contains(tile.kind) && color != 0 && label.isEmpty && icon.isEmpty && value.isEmpty && progress == nil && month == nil
        let look = palette.tile(color: color, index: cell.tile, on: on || live?.color ?? 0 != 0 && !isDial && progress == nil && month == nil,
                                neutral: month != nil || isWidget)
        let down = isCurrent && hands.pressed.contains(.tile(tile.keyID))
        let text = look.text.color

        ZStack {
            RoundedRectangle(cornerRadius: unit * 25, style: .continuous).fill((isSwatch ? look.full : look.ground).color)
            if let month {
                MonthView(day: month, size: size, unit: unit, palette: palette, names: strings.calendar)
            } else if isDial, let progress {
                DialFace(level: progress, value: value, label: label, unit: unit, size: size, fill: look.accent.color, text: text)
            } else if let progress {
                RingFace(level: progress, value: value, label: label, unit: unit, size: size, accent: look.accent.color, text: text)
            } else {
                VStack(spacing: unit * 7) {
                    if !icon.isEmpty { picture(icon, accent: look.accent.color, hasValue: !value.isEmpty) }
                    if !value.isEmpty {
                        Text(value).font(.system(size: unit * (cell.cols > cell.rows ? 56 : 32), weight: .semibold)).monospacedDigit()
                            .tracking(-unit * 0.8).lineLimit(1).minimumScaleFactor(0.45).foregroundStyle(text)
                    }
                    if !label.isEmpty {
                        Text(label).font(.system(size: unit * 13.5, weight: .semibold)).lineLimit(2)
                            .foregroundStyle(isWidget && !value.isEmpty ? palette.caption.color : text)
                    }
                    if isDial, value.isEmpty, let live { Text(verbatim: "L\(live.layer + 1)").font(.system(size: unit * 24, weight: .semibold)).foregroundStyle(text) }
                }
                .multilineTextAlignment(.center).minimumScaleFactor(0.6)
                .padding(.horizontal, unit * 7).padding(.vertical, unit * 6)
            }
        }
        .frame(width: size.width, height: size.height)
        .clipShape(RoundedRectangle(cornerRadius: unit * 25, style: .continuous))
        .scaleEffect(down ? 0.94 : 1)
        .animation(down ? .easeOut(duration: 0.08) : .spring(response: 0.3, dampingFraction: 0.55), value: down)
        .animation(.easeOut(duration: 0.22), value: on)
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(label.isEmpty ? strings["editor.tile.unnamed"] : label)
        .accessibilityValue(value)
        .accessibilityAddTraits(on ? [.isButton, .isSelected] : .isButton)
        .accessibilityAction { hands.activate(.tile(tile.keyID)) }
    }

    @ViewBuilder
    private func picture(_ id: String, accent: Color, hasValue: Bool) -> some View {
        let side = unit * (hasValue ? 28 : 40)
        if let name = Symbols.name(id) {
            Image(systemName: name).font(.system(size: side * 0.9, weight: .semibold)).foregroundStyle(accent).frame(height: side)
        } else if let image = deck.images[id] {
            Image(decorative: image, scale: 1).resizable().interpolation(.high).scaledToFit().frame(maxWidth: side * 1.35, maxHeight: side * 1.35)
        }
    }
}

private struct RingFace: View {
    let level: Double
    let value: String
    let label: String
    let unit: CGFloat
    let size: CGSize
    let accent: Color
    let text: Color

    var body: some View {
        let ring = min(size.width - unit * 24, size.height - unit * (label.isEmpty ? 24 : 40), unit * 130)
        VStack(spacing: unit * 7) {
            ZStack {
                Circle().stroke(accent.opacity(0.26), lineWidth: ring * 0.09)
                Circle().trim(from: 0, to: level).stroke(accent, style: StrokeStyle(lineWidth: ring * 0.09, lineCap: .round))
                    .rotationEffect(.degrees(-90)).animation(.spring(response: 0.6, dampingFraction: 1), value: level)
                Text(value.hasSuffix("%") ? String(value.dropLast()) : value).font(.system(size: ring * 0.34, weight: .semibold)).monospacedDigit()
                    .minimumScaleFactor(0.5).lineLimit(1).frame(maxWidth: ring * 0.72).foregroundStyle(text)
            }
            .frame(width: ring, height: ring).padding(ring * 0.045)
            if !label.isEmpty {
                Text(label).font(.system(size: unit * 13.5, weight: .semibold)).lineLimit(1).minimumScaleFactor(0.7).foregroundStyle(text)
                    .padding(.horizontal, unit * 7)
            }
        }
    }
}

/// A level that fills the tile from below; the finger moves it.
private struct DialFace: View {
    let level: Double
    let value: String
    let label: String
    let unit: CGFloat
    let size: CGSize
    let fill: Color
    let text: Color

    var body: some View {
        ZStack(alignment: .bottom) {
            fill.opacity(0.5).frame(height: size.height * level).animation(.spring(response: 0.2, dampingFraction: 1), value: level)
            VStack(spacing: unit * 4) {
                Text(value).font(.system(size: min(unit * 42, size.height * 0.3, size.width * 0.26), weight: .semibold)).monospacedDigit()
                Text(label).font(.system(size: unit * 14, weight: .semibold))
            }
            .lineLimit(1).minimumScaleFactor(0.6).foregroundStyle(text).padding(.horizontal, unit * 7).frame(maxHeight: .infinity)
        }
        .frame(width: size.width, height: size.height, alignment: .bottom)
    }
}

private struct MonthView: View {
    let day: MonthDay
    let size: CGSize
    let unit: CGFloat
    let palette: Palette
    let names: Texts.Calendar

    var body: some View {
        let pad = min(size.width, size.height) * 0.055
        let weeks = max(5, (day.lead + day.days + 6) / 7)
        let row = (size.height - 2 * pad) / CGFloat(weeks + 2)
        let column = min((size.width - 2 * pad) / 7, row * 1.9)
        let font = min(row * 0.56, column * 0.5)
        if font < 9 {
            // No room for a month: the day over its name.
            VStack(spacing: unit * 4) {
                Text(verbatim: "\(day.day)").font(.system(size: unit * 44, weight: .semibold)).foregroundStyle(palette.text.color)
                Text(names.months[day.month - 1]).font(.system(size: unit * 13.5, weight: .semibold)).foregroundStyle(palette.today.color)
            }
        } else {
            VStack(spacing: 0) {
                Text(verbatim: column * 7 > 420 ? "\(names.months[day.month - 1]) \(day.year)" : names.months[day.month - 1])
                    .font(.system(size: font * 1.1, weight: .bold)).foregroundStyle(palette.today.color)
                    .frame(width: column * 6.5, height: row, alignment: .leading)
                HStack(spacing: 0) {
                    ForEach(0..<7, id: \.self) { Text(names.weekdays[$0]).foregroundStyle(palette.muted.color).frame(width: column, height: row) }
                }
                .font(.system(size: font * 0.8, weight: .medium))
                ForEach(0..<weeks, id: \.self) { week in
                    HStack(spacing: 0) {
                        ForEach(0..<7, id: \.self) { weekday in
                            let number = week * 7 + weekday - day.lead + 1
                            let isToday = number == day.day
                            Text(verbatim: (1...day.days).contains(number) ? "\(number)" : "")
                                .foregroundStyle(isToday ? .white : weekday > 4 ? palette.muted.color : palette.text.color)
                                .frame(width: column, height: row)
                                .background { if isToday { Circle().fill(palette.today.color).frame(width: font * 1.85, height: font * 1.85) } }
                        }
                    }
                }
                .font(.system(size: font, weight: .medium)).monospacedDigit()
            }
        }
    }
}
