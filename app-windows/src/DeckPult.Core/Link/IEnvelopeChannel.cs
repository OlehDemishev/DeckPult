namespace DeckPult.Core.Link;

/// <summary>
/// One live link to one deck, carrying encoded <c>Envelope</c>s. Implemented by the USB serial channel, the Bluetooth
/// (GATT) channel and the Wi-Fi WebSocket channel.
/// One reader and one writer at a time; <see cref="HostSession"/> guarantees that.
/// </summary>
public interface IEnvelopeChannel : IAsyncDisposable
{
    LinkKind Kind { get; }

    /// <summary>For logs only, e.g. "COM5" or "192.168.1.20:51432". Never contains secrets.</summary>
    string Description { get; }

    /// <summary>Next envelope (at most <see cref="LinkLimits.MaxEnvelopeBytes"/>), or null once the link is gone.</summary>
    ValueTask<byte[]?> ReceiveAsync(CancellationToken cancellationToken);

    /// <summary>Longest time one <see cref="SendAsync"/> may take before the link counts as broken.</summary>
    TimeSpan WriteTimeout => TimeSpan.FromSeconds(5);

    /// <summary>Sends one envelope. Throws if the link is gone.</summary>
    ValueTask SendAsync(ReadOnlyMemory<byte> envelope, CancellationToken cancellationToken);
}
