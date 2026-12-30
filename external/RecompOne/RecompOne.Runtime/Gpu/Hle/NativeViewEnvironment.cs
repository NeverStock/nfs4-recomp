using RecompOne.Runtime.Memory;

namespace RecompOne.Runtime.Hle;

public readonly record struct NativeViewEnvironment(
    int X, int Y, int Width, int Height, int OffsetX, int OffsetY, ushort TexturePage,
    int TextureWindowX, int TextureWindowY, int TextureWindowWidth, int TextureWindowHeight,
    bool Clear, byte Red, byte Green, byte Blue)
{
    public static NativeViewEnvironment Read(IMemory memory, uint address) =>
        new((short)memory.ReadU16(address), (short)memory.ReadU16(address + 2),
            (short)memory.ReadU16(address + 4), (short)memory.ReadU16(address + 6),
            (short)memory.ReadU16(address + 8), (short)memory.ReadU16(address + 10),
            (ushort)((memory.ReadU16(address + 20) & 0x9ff) | (memory.ReadU8(address + 22) == 0 ? 0 : 0x200)),
            (short)memory.ReadU16(address + 12), (short)memory.ReadU16(address + 14),
            (short)memory.ReadU16(address + 16), (short)memory.ReadU16(address + 18),
            memory.ReadU8(address + 24) != 0,
            memory.ReadU8(address + 25), memory.ReadU8(address + 26), memory.ReadU8(address + 27));
}
