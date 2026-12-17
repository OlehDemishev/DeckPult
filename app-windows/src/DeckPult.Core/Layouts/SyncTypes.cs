using DeckPult.Core.Link;
using DeckPult.Protocol;

namespace DeckPult.Core.Layouts;

/// <summary><c>Sync.state</c> of docs/EDITOR.md.</summary>
public enum SyncState { None, Draft, Pending, Sending, Pulling, Synced, Conflict, Failed }

/// <summary><c>Sync.error</c> of docs/EDITOR.md.</summary>
public enum SyncError { Link, Rejected, StorageFull, Timeout }

public sealed record SyncInfo(SyncState State, double? Progress = null, SyncError? Error = null)
{
    public static readonly SyncInfo None = new(SyncState.None);
}

/// <summary>A deck the app knows, connected or not (<c>Device</c> of docs/EDITOR.md).</summary>
public sealed record DeviceInfo(
    string DeviceId,
    string Name,
    Hello? Hello,
    bool Connected,
    LinkKind? Link,
    bool FirmwareMismatch,
    SyncInfo Sync);

/// <summary>The bridge's error codes (docs/EDITOR.md, "Bridge").</summary>
public static class BridgeError
{
    public const string BadRequest = "bad_request";
    public const string UnknownMethod = "unknown_method";
    public const string NotFound = "not_found";
    public const string NotConnected = "not_connected";
    public const string InvalidLayout = "invalid_layout";
    public const string InvalidIcon = "invalid_icon";
    public const string Storage = "storage";
    public const string Busy = "busy";
}

/// <summary>A request the app refuses, with a bridge error code and an English detail for logs.</summary>
public sealed class BridgeException(string code, string? detail = null) : Exception(detail ?? code)
{
    public string Code { get; } = code;
    public string? Detail { get; } = detail;
}
