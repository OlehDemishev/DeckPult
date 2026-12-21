import Foundation

/// A JSON value with exact types (a boolean is never a number), for the bridge and the stored files.
public enum JSONValue: Sendable, Equatable {
    case null
    case bool(Bool)
    case number(Double)
    case string(String)
    case array([JSONValue])
    case object([String: JSONValue])

    public enum ParseError: Error, Sendable, Equatable {
        case invalid
        case tooLarge
    }

    /// Parses JSON text. Nesting is limited by Foundation's parser; size by `maxBytes`.
    public static func parse(_ data: Data, maxBytes: Int = 32 << 20) throws(ParseError) -> JSONValue {
        guard data.count <= maxBytes else { throw .tooLarge }
        guard let any = try? JSONSerialization.jsonObject(with: data, options: [.fragmentsAllowed]),
              let value = JSONValue(any: any)
        else { throw .invalid }
        return value
    }

    public static func parse(_ text: String, maxBytes: Int = 32 << 20) throws(ParseError) -> JSONValue {
        try parse(Data(text.utf8), maxBytes: maxBytes)
    }

    init?(any: Any) {
        switch any {
        case is NSNull:
            self = .null
        case let number as NSNumber:
            if CFGetTypeID(number) == CFBooleanGetTypeID() {
                self = .bool(number.boolValue)
            } else {
                let double = number.doubleValue
                guard double.isFinite else { return nil }
                self = .number(double)
            }
        case let string as String:
            self = .string(string)
        case let array as [Any]:
            var values: [JSONValue] = []
            values.reserveCapacity(array.count)
            for element in array {
                guard let value = JSONValue(any: element) else { return nil }
                values.append(value)
            }
            self = .array(values)
        case let object as [String: Any]:
            var values: [String: JSONValue] = [:]
            for (key, element) in object {
                guard let value = JSONValue(any: element) else { return nil }
                values[key] = value
            }
            self = .object(values)
        default:
            return nil
        }
    }

    var any: Any {
        switch self {
        case .null: NSNull()
        case .bool(let value): value
        case .number(let value):
            // Whole numbers are written without a fraction ("4", not "4.0").
            if value == value.rounded(), abs(value) < 9_007_199_254_740_992 { Int64(value) as Any } else { value as Any }
        case .string(let value): value
        case .array(let values): values.map(\.any)
        case .object(let values): values.mapValues(\.any)
        }
    }

    /// Compact JSON text with sorted keys (stable output for files and tests).
    public func encoded() -> Data {
        // Only finite numbers and valid strings exist in a JSONValue, so this cannot fail.
        (try? JSONSerialization.data(withJSONObject: any, options: [.fragmentsAllowed, .sortedKeys, .withoutEscapingSlashes]))
            ?? Data("null".utf8)
    }

    public func text() -> String { String(decoding: encoded(), as: UTF8.self) }

    // MARK: - Access

    public subscript(key: String) -> JSONValue? {
        if case .object(let values) = self { values[key] } else { nil }
    }

    public var objectValue: [String: JSONValue]? {
        if case .object(let values) = self { values } else { nil }
    }

    public var stringValue: String? {
        if case .string(let value) = self { value } else { nil }
    }

    public var boolValue: Bool? {
        if case .bool(let value) = self { value } else { nil }
    }

    /// A whole number that fits `T` exactly, or nil.
    public func integer<T: FixedWidthInteger>(_: T.Type = T.self) -> T? {
        guard case .number(let value) = self else { return nil }
        return T(exactly: value)
    }
}

extension JSONValue: ExpressibleByStringLiteral, ExpressibleByBooleanLiteral, ExpressibleByNilLiteral,
    ExpressibleByIntegerLiteral, ExpressibleByDictionaryLiteral, ExpressibleByArrayLiteral
{
    public init(stringLiteral value: String) { self = .string(value) }
    public init(booleanLiteral value: Bool) { self = .bool(value) }
    public init(nilLiteral: ()) { self = .null }
    public init(integerLiteral value: Int) { self = .number(Double(value)) }
    public init(dictionaryLiteral elements: (String, JSONValue)...) {
        self = .object(Dictionary(elements, uniquingKeysWith: { $1 }))
    }
    public init(arrayLiteral elements: JSONValue...) { self = .array(elements) }
}
