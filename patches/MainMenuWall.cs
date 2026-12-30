using Recompiled;
using RecompOne.Runtime.Context;
using RecompOne.Runtime.Memory;

namespace Nfs4Port;

internal static class MainMenuWall
{
    private const int MovieSize = 80;
    private static uint movieHandle;
    private static int decodedY = -1;

    private static uint lastTurn;
    public static uint NextAngle(uint angle)
    {
        uint now = (uint)RecompOne.Runtime.Interrupts.VBlankCount;
        uint fields = unchecked(now - lastTurn);
        lastTurn = now;
        // Alternate one and two units at 60 Hz. Do not catch up a loading
        // screen or a suspend, and never advance twice in the same field.
        uint steps = fields <= 4 ? fields : 1;
        return angle + 3 * (steps / 2) + (steps % 2 == 0 ? 0u : angle % 3 == 0 ? 1u : 2u);
    }

    public static void BeginMovie(uint handle)
    {
        movieHandle = handle;
        decodedY = -1;
    }

    public static void FrameDecoded(uint handle, uint y)
    {
        if (handle == movieHandle && handle != 0) decodedY = (int)y;
    }

    public static void SetMovieRegion(IMemory m, uint uv, int column, int row, int columns, int rows)
    {
        // The UI sampler uses exclusive far edges. Partition the full frame even across three tiles.
        int left = MovieSize * column / columns, top = MovieSize * row / rows;
        m.WriteU8(uv, (byte)left);
        m.WriteU8(uv + 1, (byte)top);
        m.WriteU8(uv + 2, (byte)(MovieSize * (column + 1) / columns - left));
        m.WriteU8(uv + 3, (byte)(MovieSize * (row + 1) / rows - top));
    }

    public static void DrawTile(CpuContext c, IMemory m)
    {
        uint tile = c.A0;
        ushort flags = m.ReadU16(tile + 8);
        if ((flags & 0x20) == 0)
        {
            nfs4_front.DrawTV__FR9tTVConfig(c, m);
            return;
        }
        byte v = m.ReadU8(tile + 29);
        // Let DrawTV advance the fade, but hide the picture until the new
        // decoder has actually written its first frame to one of the banks.
        if (decodedY < 0) m.WriteU16(tile + 8, (ushort)(flags | 0x10));
        else m.WriteU8(tile + 29, (byte)(v + decodedY));
        try { nfs4_front.DrawTV__FR9tTVConfig(c, m); }
        finally
        {
            m.WriteU16(tile + 8, flags);
            m.WriteU8(tile + 29, v);
        }
    }
}
