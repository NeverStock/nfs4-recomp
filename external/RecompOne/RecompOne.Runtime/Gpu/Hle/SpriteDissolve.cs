namespace RecompOne.Runtime.Hle;

// A submitted packet owns its snapshot, including when a frame is queued for interpolation.
public sealed record SpriteSnapshot(int Width, int Height, byte[] Rgba);

public readonly record struct SpriteDissolve(SpriteSnapshot Image, float PreviousWeight)
{
    public const ushort PacketMarker = 0xD155;
    private static readonly Dictionary<uint, SpriteDissolve> Pending = new();

    public void Attach(uint commandAddress) => Pending[commandAddress & 0x1ffffc] = this;
    public static void Clear() => Pending.Clear();
    internal static SpriteDissolve Take(uint address) =>
        Pending.Remove(address & 0x1ffffc, out var fade) ? fade : default;
}
