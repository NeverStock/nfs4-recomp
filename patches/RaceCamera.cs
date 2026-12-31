using RecompOne.Runtime.Memory;

namespace Nfs4Port;

internal static class RaceCamera
{
    // Camera_NextMode cycles the player's presets, or a shared list in
    // split screen. Keep its cursor on the selected view so the first
    // camera button press advances instead of selecting the same view.
    internal static uint ChaseMode(IMemory memory, uint camera, uint presets)
    {
        const uint splitPresets = 0x801107c4;
        if ((memory.ReadU8(camera + 0x74) & 0x80) != 0) presets = splitPresets;
        for (ushort slot = 0; slot < 3; slot++)
        {
            uint mode = memory.ReadU16(presets + 4u * slot);
            // Modes 2-4 use the tail camera. Higher views are aerial or
            // scripted, including the extra pursuit camera.
            if (mode is < 2 or > 4) continue;
            memory.WriteU16(camera + 0x72, slot);
            return mode;
        }

        // Keep custom preset lists intact even when no tail view is bound.
        return 2;
    }
}
