using DeckPult.Protocol;
using Google.Protobuf;

namespace DeckPult.Tests;

/// <summary>Golden messages from tests/protocol-fixtures/ (see its README).</summary>
public class ProtocolFixtureTests
{
    private static readonly string Root = FindFixtureRoot();

    private static string FindFixtureRoot()
    {
        for (var dir = new DirectoryInfo(AppContext.BaseDirectory); dir is not null; dir = dir.Parent)
        {
            var candidate = Path.Combine(dir.FullName, "tests", "protocol-fixtures");
            if (Directory.Exists(Path.Combine(candidate, "pb"))) return candidate;
        }
        throw new DirectoryNotFoundException($"tests/protocol-fixtures not found above {AppContext.BaseDirectory}");
    }

    public static TheoryData<string> Names()
    {
        var data = new TheoryData<string>();
        foreach (var file in Directory.GetFiles(Path.Combine(Root, "pb"), "*.pb").Order(StringComparer.Ordinal))
            data.Add(Path.GetFileNameWithoutExtension(file));
        return data;
    }

    [Fact]
    public void FixturesExist() => Assert.NotEmpty(Names());

    [Theory]
    [MemberData(nameof(Names))]
    public void BinaryRoundTrip(string name)
    {
        var bytes = File.ReadAllBytes(Path.Combine(Root, "pb", name + ".pb"));
        var message = Envelope.Parser.ParseFrom(bytes);
        Assert.Equal(bytes, message.ToByteArray());
    }

    [Theory]
    [MemberData(nameof(Names))]
    public void JsonMatchesBinary(string name)
    {
        var fromBinary = Envelope.Parser.ParseFrom(File.ReadAllBytes(Path.Combine(Root, "pb", name + ".pb")));
        var fromJson = Envelope.Parser.ParseJson(File.ReadAllText(Path.Combine(Root, "json", name + ".json")));
        Assert.Equal(fromBinary, fromJson);
    }
}
