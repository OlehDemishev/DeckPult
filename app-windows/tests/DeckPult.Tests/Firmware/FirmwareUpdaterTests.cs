using System.Buffers.Binary;
using System.Security.Cryptography;
using System.Text;
using DeckPult.Core.Firmware;
using DeckPult.Core.Link;
using DeckPult.Protocol;
using DeckPult.Tests.Actions;
using DeckPult.Tests.Layouts;
using DeckPult.Tests.Link;

namespace DeckPult.Tests.Firmware;

public sealed class FirmwareUpdaterTests : IDisposable
{
    private const string Id = "dp-a1b2c3d4e5f6";
    private readonly string _folder = Directory.CreateTempSubdirectory("deckpult-fw").FullName;
    private readonly FakeActionLinks _links = new();

    public void Dispose() => Directory.Delete(_folder, recursive: true);

    private sealed class NullLog : ILinkLog
    {
        public void Write(LogLevel level, string message) { }
    }

    private static byte[] Update(string board, string version, byte[] image)
    {
        var data = new byte[FirmwareFile.HeaderSize + image.Length];
        "DPFW"u8.CopyTo(data);
        BinaryPrimitives.WriteUInt32LittleEndian(data.AsSpan(4), 1);
        BinaryPrimitives.WriteUInt32LittleEndian(data.AsSpan(8), (uint)image.Length);
        Encoding.ASCII.GetBytes(board).CopyTo(data, 12);
        Encoding.ASCII.GetBytes(version).CopyTo(data, 60);
        SHA256.HashData(image).CopyTo(data, 84);
        image.CopyTo(data, FirmwareFile.HeaderSize);
        return data;
    }

    private static DeckSnapshot Deck(string version, params LinkKind[] links) => new(Id,
        new Hello { BoardId = "board", FirmwareVersion = version, Capabilities = new Capabilities { FirmwareUpdate = true } },
        links[0], links, false);

    private (FirmwareUpdater Updater, FakeTimeProvider Time) Make(byte[]? file = null)
    {
        File.WriteAllBytes(Path.Combine(_folder, "board.dpfw"), file ?? Update("board", "0.2.0", new byte[5000]));
        var time = new FakeTimeProvider();
        return (new FirmwareUpdater(_links, new FirmwareLibrary(_folder), time, new NullLog()), time);
    }

    private void Status(FirmwareState state, uint written = 0, FirmwareProblem problem = default) =>
        _links.Emit(Id, new Envelope { FirmwareStatus = new FirmwareStatus { State = state, Written = written, Problem = problem } });

    private async Task<Envelope> SentAsync(int count)
    {
        await TestWaits.UntilAsync(() => { lock (_links.Sent) return _links.Sent.Count >= count; });
        lock (_links.Sent) return _links.Sent[count - 1].Body;
    }

    [Fact]
    public async Task ANewerFileIsSentInPiecesAndDoneOnceTheDeckKeepsIt()
    {
        var (updater, time) = Make();
        _links.DeckList.Add(Deck("0.1.0", LinkKind.Usb));
        Assert.Equal(new FirmwareOffer("0.2.0", false), updater.OfferFor(Id));
        updater.Update(Id);
        Assert.Equal(192, (await SentAsync(1)).FirmwareBegin.Header.Length);
        Status(FirmwareState.Receiving);
        Assert.Equal(4096, (await SentAsync(2)).FirmwareChunk.Data.Length);
        Status(FirmwareState.Receiving, 4096);
        Assert.Equal(904, (await SentAsync(3)).FirmwareChunk.Data.Length);
        Status(FirmwareState.Receiving, 5000);
        Assert.NotNull((await SentAsync(4)).FirmwareFinish);
        Status(FirmwareState.Restarting);
        Assert.Equal(FirmwareStage.Restarting, updater.StateOf(Id)!.Stage);
        _links.DeckList.Clear();
        _links.RaiseChanged();
        _links.DeckList.Add(Deck("0.2.0", LinkKind.Usb));
        _links.RaiseChanged();
        Assert.True(updater.StateOf(Id)!.IsRunning);
        time.Advance(TimeSpan.FromSeconds(25));
        Assert.Equal("firmware.done", updater.StateOf(Id)!.TextKey);
        Assert.Null(updater.OfferFor(Id));
        updater.Dispose();
    }

    [Fact]
    public async Task RefusalLostCableSilenceAndTheOldFirmwareAreSaid()
    {
        var (updater, time) = Make();
        _links.DeckList.Add(Deck("0.1.0", LinkKind.Usb));
        updater.Update(Id);
        await SentAsync(1);
        Status(FirmwareState.Refused, problem: FirmwareProblem.Flash);
        Assert.Equal("firmware.failed.not_written", updater.StateOf(Id)!.TextKey);

        updater.Update(Id);
        await SentAsync(2);
        _links.DeckList.Clear();
        _links.RaiseChanged();
        Assert.Equal("firmware.failed.interrupted", updater.StateOf(Id)!.TextKey);

        _links.DeckList.Add(Deck("0.1.0", LinkKind.Usb));
        updater.Update(Id);
        await SentAsync(3);
        Status(FirmwareState.Restarting);
        time.Advance(TimeSpan.FromSeconds(60));
        Assert.Equal("firmware.failed.silent", updater.StateOf(Id)!.TextKey);

        updater.Update(Id);
        await SentAsync(4);
        Status(FirmwareState.Restarting);
        _links.RaiseChanged();
        Assert.Equal("firmware.failed.went_back", updater.StateOf(Id)!.TextKey);
        updater.Dispose();
    }

    [Fact]
    public void OnlyWholeNewerFilesOverTheCableAreOffered()
    {
        var damaged = Update("board", "0.2.0", new byte[10]);
        damaged[^1] ^= 1;
        var (updater, _) = Make(damaged);
        _links.DeckList.Add(Deck("0.1.0", LinkKind.Bluetooth));
        Assert.True(updater.OfferFor(Id)!.NeedsUsb);
        _links.DeckList[0] = Deck("0.1.0", LinkKind.Usb);
        updater.Update(Id);
        Assert.Equal("firmware.failed.refused", updater.StateOf(Id)!.TextKey);
        _links.DeckList[0] = Deck("0.2.0-dev", LinkKind.Usb);
        Assert.Null(updater.OfferFor(Id));
        Assert.Null(FirmwareVersion.Parse("1.2"));
        updater.Dispose();
    }
}
