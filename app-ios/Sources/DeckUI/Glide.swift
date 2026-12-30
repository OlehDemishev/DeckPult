import DeckKit
import QuartzCore
import SwiftUI

/// Moves one value with the screen's frames. It starts from where the value is, with the speed given, and can be stopped
/// or sent elsewhere at any moment: SwiftUI's own animations cannot be caught by a finger where they are.
@MainActor
final class Glide {
    private(set) var velocity = 0.0
    private let get: () -> Double
    private let set: (Double) -> Void
    private let response: Double
    private let rest: Double
    private var target = 0.0
    private var done: (() -> Void)?
    private var frames: Frames?
    private var last = 0.0

    init(response: Double, rest: Double, get: @escaping () -> Double, set: @escaping (Double) -> Void) {
        (self.response, self.rest, self.get, self.set) = (response, rest, get, set)
    }

    var isRunning: Bool { frames != nil }
    private(set) var goal: Double?

    func stop() {
        frames?.stop()
        frames = nil
        goal = nil
        done = nil
    }

    func go(to target: Double, velocity: Double, done: (() -> Void)? = nil) {
        stop()
        (self.target, self.velocity, self.done, goal) = (target, velocity, done, target)
        last = CACurrentMediaTime()
        frames = Frames { [weak self] now in self?.step(now) }
    }

    private func step(_ now: Double) {
        let next = Motion.spring(get() - target, velocity, after: min(0.05, max(0, now - last)), response: response)
        last = now
        velocity = next.v
        if abs(next.x) < rest, abs(next.v) < rest * 20 {
            let done = done
            stop()
            velocity = 0
            set(target)
            done?()
        } else {
            set(target + next.x)
        }
    }
}

/// Calls back before every frame.
@MainActor
private final class Frames: NSObject {
    private let call: (Double) -> Void
    #if os(iOS)
    private var link: CADisplayLink?
    #else
    private var timer: Timer?
    #endif

    init(_ call: @escaping (Double) -> Void) {
        self.call = call
        super.init()
        #if os(iOS)
        let link = CADisplayLink(target: self, selector: #selector(frame))
        link.preferredFrameRateRange = CAFrameRateRange(minimum: 80, maximum: 120, preferred: 120)
        link.add(to: .main, forMode: .common)
        self.link = link
        #else
        let timer = Timer(timeInterval: 1 / 120, target: self, selector: #selector(frame), userInfo: nil, repeats: true)
        RunLoop.main.add(timer, forMode: .common)
        self.timer = timer
        #endif
    }

    @objc private func frame() { call(CACurrentMediaTime()) }

    func stop() {
        #if os(iOS)
        link?.invalidate()
        #else
        timer?.invalidate()
        #endif
    }
}
