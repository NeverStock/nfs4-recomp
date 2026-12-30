using RecompOne.Runtime.Memory;
using RecompOne.Runtime.Context;
using Graphics = RecompOne.Runtime.Host.HostWindow.GraphicsOptions;

namespace Nfs4Port;

internal static class CarMaterials
{
    // H archives include an extra interior texture page. The race atlas only
    // budgets that space for the player. Share its interior material bindings
    // while keeping each rival's own wheels, paint, insignia and lights.
    public static void LoadRaceTexture(CpuContext c, IMemory m)
    {
        uint car = c.A1, donor = 0;
        if (Graphics.MaxRivals && (m.ReadU32(car + 0x260) & 4) == 0 &&
            m.ReadU16(car + 0x8bc) < 28 && m.ReadU16(car + 0x8c0) == 1)
        {
            // In split screen the first car may have no interior. Only
            // reference an H model already loaded in this race.
            for (uint i = 0; i < 16; ++i)
            {
                uint other = m.ReadU32(0x80110ca0 + i * 4);
                if (other == 0 || other == car) break;
                if (m.ReadU16(other + 0x8c0) != 1) continue;
                donor = other;
                break;
            }
        }
        if (donor != 0 && c.A2 == 0x19)
        {
            uint table = m.ReadU32(c.GP + 0x11c8);
            uint src = table + 16 * m.ReadU32(donor + 0x844);
            uint dst = table + 16 * m.ReadU32(car + 0x844);
            // botm and ins1..ins8 each have a 16-byte PixMap.
            ReadOnlySpan<uint> slots = [21, 43, 44, 45, 46, 47, 48, 49, 50];
            foreach (uint slot in slots)
                for (uint offset = slot * 16; offset < (slot + 1) * 16; offset += 4)
                    m.WriteU32(dst + offset, m.ReadU32(src + offset));
            m.WriteU32(car + 0x8c8, m.ReadU32(donor + 0x8c8));
            return;
        }
        bool compact = donor != 0 && (c.A2 & 1) == 0;
        if (compact) m.WriteU16(car + 0x8c0, 0);
        try { Recompiled.nfs4_nfs4.CarIO_ReadInCarTextureData__FPcP8Car_tObjii(c, m); }
        finally { if (compact) m.WriteU16(car + 0x8c0, 1); }
    }

    // This model uses a rectangular lens face with two cutout reflectors and
    // no back wall. Close the housing in its own palette before the VRAM upload.
    public static void BackHeadlamps(IMemory memory, uint shapeFile, uint car)
    {
        const int McLarenF1 = 15;
        if (memory.ReadU16(car + 0x8bc) != McLarenF1 || memory.ReadU32(shapeFile) != 0x50504853) return;
        uint size = memory.ReadU32(shapeFile + 4), count = memory.ReadU32(shapeFile + 8);
        if (size < 32 || count > (size - 16) / 8) return;
        for (uint i = 0; i < count; ++i)
        {
            uint entry = shapeFile + 16 + i * 8;
            uint name = memory.ReadU32(entry);
            if (name != 0x664f746c && name != 0x6e4f746c) continue; // ltOf, ltOn
            uint offset = memory.ReadU32(entry + 4);
            if (offset > size - 32) continue;
            uint shape = shapeFile + offset, block = memory.ReadU32(shape);
            uint next = block >> 8;
            if ((block & 255) != 0x40 || next < 16 || next > size - offset - 32) continue;
            uint palette = shape + next;
            if (memory.ReadU8(palette) == 0x23 && memory.ReadU16(palette + 4) == 16 &&
                memory.ReadU16(palette + 16) == 0)
                memory.WriteU16(palette + 16, 0x0842); // opaque charcoal in BGR555
        }
    }
}
