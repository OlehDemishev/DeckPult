using System.Security.Cryptography;
using DeckPult.Core.Firmware;

namespace DeckPult.Tests.Firmware;

public sealed class BoardFlasherTests : IDisposable
{
    private readonly string _folder = Directory.CreateTempSubdirectory("deckpult-boards").FullName;
    private readonly List<string> _calls = [];
    private readonly List<bool> _held = [];
    private string _chip = "ESP32-S3";
    private bool _known;
    private string _end = "Hash of data verified.";

    public void Dispose() => Directory.Delete(_folder, recursive: true);

    private BoardFlasher Make()
    {
        var image = new byte[] { 0xE9, 1, 2 };
        File.WriteAllBytes(Path.Combine(_folder, "b.bin"), image);
        File.WriteAllText(Path.Combine(_folder, "boards.json"),
            "[{\"id\":\"b\",\"name\":\"Board\",\"chip\":\"esp32s3\",\"flash_mb\":16,\"file\":\"b.bin\",\"sha256\":\"" +
            Convert.ToHexString(SHA256.HashData(image)).ToLowerInvariant() + "\"}]");
        return new BoardFlasher(new BoardImages(_folder), (arguments, onText, _) =>
            {
                var command = arguments.First(a => a is "flash-id" or "read-mac" or "write-flash");
                _calls.Add(command);
                if (command != "write-flash")
                    return Task.FromResult<(int, string)?>((0,
                        $"Chip type:          {_chip} (QFN56)\nMAC:                a1:b2:c3:d4:e5:f6\nDetected flash size: 16MB\n"));
                onText?.Invoke("Writing at 0x00010000  12.3% \r Writing at 0x00020000  55.0% ");
                return Task.FromResult<(int, string)?>((0, _end));
            },
            held =>
            {
                _held.Add(held);
                return Task.CompletedTask;
            },
            _ => _known);
    }

    [Fact]
    public async Task ABoardIsAskedFirstThenErasedAndWritten()
    {
        var flasher = Make();
        var seen = new List<FlashState>();
        flasher.Changed += () => seen.Add(flasher.State);
        await flasher.InstallAsync(flasher.Boards[0], "COM7");
        Assert.Equal((FlashStage.Done, "dp-a1b2c3d4e5f6"), (flasher.State.Stage, flasher.State.DeviceId));
        Assert.Equal(["flash-id", "write-flash"], _calls);
        Assert.Equal([true, false], _held);
        Assert.Contains(seen, s => s.Stage == FlashStage.Writing && s.Part == 0.55);
    }

    [Fact]
    public async Task NothingIsErasedOnTheWrongBoardAKnownDeckOrADamagedImage()
    {
        var flasher = Make();
        _chip = "ESP32-C3";
        await flasher.InstallAsync(flasher.Boards[0], "COM7");
        Assert.Equal("board.failed.wrong_chip", flasher.State.ProblemKey);
        _chip = "ESP32-S3";
        _known = true;
        await flasher.InstallAsync(flasher.Boards[0], "COM7");
        Assert.Equal(FlashStage.KnownDeck, flasher.State.Stage);
        Assert.DoesNotContain("write-flash", _calls);
        await flasher.InstallAsync(flasher.Boards[0], "COM7", "dp-a1b2c3d4e5f6");
        Assert.Equal(FlashStage.Done, flasher.State.Stage);

        _known = false;
        _end = "A fatal error occurred";
        await flasher.InstallAsync(flasher.Boards[0], "COM7");
        Assert.Equal("board.failed.interrupted", flasher.State.ProblemKey);

        var calls = _calls.Count;
        File.WriteAllBytes(Path.Combine(_folder, "b.bin"), [0]);
        await flasher.InstallAsync(flasher.Boards[0], "COM7");
        Assert.Equal("board.failed.no_image", flasher.State.ProblemKey);
        Assert.Equal(calls, _calls.Count);
    }
}
