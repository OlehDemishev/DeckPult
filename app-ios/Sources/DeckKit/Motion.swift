import Foundation

/// Movement that starts from where things are, with the finger's speed, and can be caught at any moment.
public enum Motion {
    /// Where a movement at `velocity` (points per second) would come to rest by itself, as scrolling does.
    public static func project(_ velocity: Double, deceleration: Double = 0.998) -> Double {
        velocity / 1000 * deceleration / (1 - deceleration)
    }

    /// Beyond an end the content follows less and less.
    public static func rubberband(_ over: Double, size: Double, constant: Double = 0.55) -> Double {
        over * size * constant / (size + constant * abs(over))
    }

    /// Critically damped spring: position (as distance from its target) and speed after `time` seconds.
    public static func spring(_ x: Double, _ v: Double, after time: Double, response: Double) -> (x: Double, v: Double) {
        let w = 2 * Double.pi / response
        let c = v + w * x
        let e = exp(-w * time)
        return ((x + c * time) * e, (v - w * c * time) * e)
    }
}

/// Speed of the last tenth of a second.
public struct VelocityTracker {
    private var samples: [(time: Double, x: Double)] = []

    public init() {}

    public mutating func add(_ x: Double, at time: Double) {
        samples.append((time, x))
        while samples.count > 2, time - samples[0].time > 0.1 { samples.removeFirst() }
    }

    /// Points per second; 0 after the finger rested.
    public func velocity(at time: Double) -> Double {
        guard let first = samples.first, let last = samples.last, last.time > first.time, time - last.time <= 0.08 else { return 0 }
        return (last.x - first.x) / (last.time - first.time)
    }
}
