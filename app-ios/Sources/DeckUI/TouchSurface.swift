import SwiftUI

#if os(iOS)
/// All fingers of the deck, unfiltered: SwiftUI's gestures follow one at a time and only after a delay.
struct TouchSurface: UIViewRepresentable {
    let hands: Hands

    func makeUIView(context: Context) -> Surface { Surface(hands: hands) }
    func updateUIView(_ view: Surface, context: Context) { view.hands = hands }

    final class Surface: UIView {
        var hands: Hands

        init(hands: Hands) {
            self.hands = hands
            super.init(frame: .zero)
            isMultipleTouchEnabled = true
            isAccessibilityElement = false
        }

        @available(*, unavailable) required init?(coder: NSCoder) { fatalError("not used") }

        override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent?) {
            for touch in touches { hands.began(ObjectIdentifier(touch), at: touch.location(in: self), time: touch.timestamp) }
        }
        override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent?) {
            for touch in touches { hands.moved(ObjectIdentifier(touch), to: touch.location(in: self), time: touch.timestamp) }
        }
        override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent?) { end(touches, cancelled: false) }
        override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent?) { end(touches, cancelled: true) }

        private func end(_ touches: Set<UITouch>, cancelled: Bool) {
            for touch in touches {
                hands.ended(ObjectIdentifier(touch), at: touch.location(in: self), time: touch.timestamp, cancelled: cancelled)
            }
        }
    }
}
#else
/// The mouse, for trying the app's screens in a window on the Mac.
struct TouchSurface: View {
    let hands: Hands
    @State private var down = false

    var body: some View {
        Color.clear.contentShape(Rectangle()).gesture(DragGesture(minimumDistance: 0).onChanged { drag in
            let time = drag.time.timeIntervalSinceReferenceDate
            if !down { hands.began(0, at: drag.startLocation, time: time) }
            down = true
            hands.moved(0, to: drag.location, time: time)
        }.onEnded { drag in
            down = false
            hands.ended(0, at: drag.location, time: drag.time.timeIntervalSinceReferenceDate, cancelled: false)
        })
    }
}
#endif
