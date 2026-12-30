#if NFS4_DESKTOP_RENDERER
using RecompOne.Runtime.Memory;

namespace Recompiled;

internal static partial class SimulationState
{
    // A reference near a bank boundary may cover the field but not the
    // complete layout. Narrow it before resorting to the device/debug path.
    private static byte Load8(PSMemory mem, uint address)
    {
        var field = mem.BindSimulation<byte>(address);
        if (field.Mapped) return field.Data;
        return mem.ReadU8(address);
    }

    private static void Store8(PSMemory mem, uint address, byte value)
    {
        var field = mem.BindSimulation<byte>(address);
        if (field.Mapped) field.Store(in field.Data, value);
        else mem.WriteU8(address, value);
    }

    private static ushort Load16(PSMemory mem, uint address)
    {
        var field = mem.BindSimulation<ushort>(address);
        if (field.Mapped) return field.Data;
        return mem.ReadU16(address);
    }

    private static void Store16(PSMemory mem, uint address, ushort value)
    {
        var field = mem.BindSimulation<ushort>(address);
        if (field.Mapped) field.Store(in field.Data, value);
        else mem.WriteU16(address, value);
    }

    private static uint Load32(PSMemory mem, uint address)
    {
        var field = mem.BindSimulation<uint>(address);
        if (field.Mapped) return field.Data;
        return mem.ReadU32(address);
    }

    private static void Store32(PSMemory mem, uint address, uint value)
    {
        var field = mem.BindSimulation<uint>(address);
        if (field.Mapped) field.Store(in field.Data, value);
        else mem.WriteU32(address, value);
    }

    // Merge packed vectors in little-endian order. The two halves can
    // straddle a bank boundary and each store must notify the dispatcher.
    internal static uint ReadWordLeft(PSMemory mem, uint current, uint address)
    {
        int shift = (int)(address & 3) * 8;
        return (current & (0x00ffffffu >> shift)) | (ReadWord_Bits(mem, address & ~3u) << (24 - shift));
    }

    internal static uint ReadWordRight(PSMemory mem, uint current, uint address)
    {
        int shift = (int)(address & 3) * 8;
        return (current & (0xffffff00u << (24 - shift))) | (ReadWord_Bits(mem, address & ~3u) >> shift);
    }

    internal static void WriteWordLeft(PSMemory mem, uint address, uint value)
    {
        int shift = (int)(address & 3) * 8;
        uint aligned = address & ~3u;
        WriteWord_Bits(mem, aligned, (ReadWord_Bits(mem, aligned) & (0xffffff00u << shift)) | (value >> (24 - shift)));
    }

    internal static void WriteWordRight(PSMemory mem, uint address, uint value)
    {
        int shift = (int)(address & 3) * 8;
        uint aligned = address & ~3u;
        WriteWord_Bits(mem, aligned, (ReadWord_Bits(mem, aligned) & (0x00ffffffu >> (24 - shift))) | (value << shift));
    }
}
#endif
