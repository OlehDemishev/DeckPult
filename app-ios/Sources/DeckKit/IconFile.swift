import CoreGraphics
import CryptoKit
import Foundation

/// The deck's icon file "DPI1" (docs/EDITOR.md, "Icons"): a palette of up to 256 BGRA colours, one index per pixel.
public enum IconFile {
    static let maxChunk = 4096
    static let maxSize = 12 + 4 * 256 + 128 * 128

    static func isUploaded(_ id: String) -> Bool { id.wholeMatch(of: /i-[0-9a-f]{20}/) != nil }

    /// The id is the start of the content's hash.
    static func fits(_ id: String, _ file: Data) -> Bool {
        id == "i-" + SHA256.hash(data: file).prefix(10).map { String(format: "%02x", $0) }.joined()
    }

    public static func image(_ file: Data) -> CGImage? {
        let bytes = [UInt8](file)
        guard bytes.count > 12, bytes[0..<4].elementsEqual("DPI1".utf8) else { return nil }
        let word = { Int(bytes[$0]) | Int(bytes[$0 + 1]) << 8 }
        let (width, height, colors) = (word(4), word(6), word(8))
        let start = 12 + 4 * colors
        guard (1...128).contains(width), (1...128).contains(height), (1...256).contains(colors), word(10) == 0,
              bytes.count == start + width * height
        else { return nil }
        var rgba = [UInt8]()
        rgba.reserveCapacity(4 * width * height)
        for index in bytes[start...] {
            guard Int(index) < colors else { return nil }
            let at = 12 + 4 * Int(index)
            rgba += [bytes[at + 2], bytes[at + 1], bytes[at], bytes[at + 3]]
        }
        guard let provider = CGDataProvider(data: Data(rgba) as CFData), let space = CGColorSpace(name: CGColorSpace.sRGB) else { return nil }
        return CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: 4 * width, space: space,
                       bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.last.rawValue), provider: provider, decode: nil,
                       shouldInterpolate: true, intent: .defaultIntent)
    }
}
