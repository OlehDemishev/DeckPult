/// The generated messages live in `Generated/` (see `scripts/gen-proto.sh`).
public enum DeckPultProtocol {
    /// Exchanged in `Hello` / `HelloAck`; a mismatch means the firmware must be updated.
    public static let version: UInt32 = 1
}
