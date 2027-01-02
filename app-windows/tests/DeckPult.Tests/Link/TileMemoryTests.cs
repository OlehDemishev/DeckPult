using DeckPult.Core.Link;
using DeckPult.Protocol;

namespace DeckPult.Tests.Link;

public sealed class TileMemoryTests
{
    private const string Id = "dp-a1b2c3d4e5f6";

    private static Envelope Update(TileUpdate update) => new() { TileUpdate = update };

    [Fact]
    public void LaterFieldsGoOverEarlierOnesAndANewLayoutForgetsThem()
    {
        var memory = new TileMemory();
        var changes = 0;
        memory.Changed += _ => changes++;
        memory.Remember(Id, Update(new TileUpdate { PageId = "home", KeyId = "k1", Label = "CPU", Progress = 0.5f }));
        memory.Remember(Id, Update(new TileUpdate { PageId = "home", KeyId = "k1", ValueText = "60%" }));
        memory.Remember(Id, Update(new TileUpdate { PageId = "home", KeyId = "k1", ValueText = "60%" })); // nothing new
        memory.Remember(Id, Update(new TileUpdate { PageId = "@side", KeyId = "volume", Progress = 1 }));
        var tile = Assert.Single(memory.For(Id));
        Assert.Equal(("CPU", "60%", 0.5f), (tile.Label, tile.ValueText, tile.Progress));
        Assert.Equal(2, changes);

        memory.Remember(Id, new Envelope { LayoutCommit = new LayoutCommit() });
        Assert.Empty(memory.For(Id));
        memory.Forget(Id);
        Assert.Equal(3, changes);
    }
}
