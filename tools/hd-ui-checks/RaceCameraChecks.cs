using Nfs4Port;
using RecompOne.Runtime.Memory;

internal static class RaceCameraChecks
{
    internal static void Run()
    {
        var memory = new PSMemory();
        const uint camera = 0x80110570, presets = 0x8011491c, split = 0x801107c4;
        memory.WriteU32(presets + 4, 3);
        memory.WriteU32(presets + 8, 6);
        memory.WriteU32(split + 4, 2);
        memory.WriteU32(split + 8, 5);
        if (RaceCamera.ChaseMode(memory, camera, presets) != 3 || memory.ReadU16(camera + 0x72) != 1)
            throw new InvalidOperationException("Race start selected the wrong chase slot");
        memory.WriteU32(presets + 4, 6);
        memory.WriteU32(presets + 8, 4);
        if (RaceCamera.ChaseMode(memory, camera, presets) != 4 || memory.ReadU16(camera + 0x72) != 2)
            throw new InvalidOperationException("Aerial preset selected over a tail camera");
        const uint second = camera + 0x110;
        memory.WriteU8(second + 0x74, 0x80);
        if (RaceCamera.ChaseMode(memory, second, presets) != 2 || memory.ReadU16(second + 0x72) != 1 ||
            memory.ReadU16(camera + 0x72) != 2 || memory.ReadU32(presets + 8) != 4)
            throw new InvalidOperationException("Split-screen camera changed another player's presets or cursor");
        Console.WriteLine("Verified chase camera presets and split-screen view cycling.");
    }
}
