using RecompOne.Runtime;
using RecompOne.Runtime.Context;
using RecompOne.Runtime.Hardware;
using RecompOne.Runtime.Memory;

namespace Nfs4Port;

internal static class DesktopPause
{
    private static PauseInput input;
    private static uint lastHorizontal;
    private static bool sampledHorizontal;

    public static void Reset()
    {
        input = default;
        sampledHorizontal = false;
    }

    // The display callback also runs while the highlight is being drawn.
    // Sampling never consumes a command. Only the menu logic can do so.
    public static void Sample()
    {
        uint now = (uint)Interrupts.VBlankCount;
        uint dpad = (uint)~Controller.State & 0xf0u;
        if ((dpad & 0xa0u) != 0)
        {
            sampledHorizontal = true;
            lastHorizontal = now;
        }
        input.sample(dpad, now);
    }

    public static void Dispatch(CpuContext cpu, IMemory memory)
    {
        Sample();
        uint now = (uint)Interrupts.VBlankCount;
        uint key = memory.ReadU32(cpu.SP + 0x18);
        uint direction = input.direction(key, cpu.S0 == 0, now);
        // Retain mapped commands from the game (e.g. a second controller)
        // when there is no physical d-pad event or delayed copy to suppress.
        if (cpu.S0 == 0 && direction == 0 && key is 0x800 or 0x1000 &&
            (!sampledHorizontal || unchecked(now - lastHorizontal) > 4)) direction = key;
        if (direction != key) memory.WriteU32(cpu.SP + 0x18, direction);
        if (direction == 0 || memory.ReadU16(cpu.GP + 0x1884) == 0) return;
        memory.WriteU16(cpu.GP + 0x1884, 0);
        memory.WriteU32(memory.ReadU32(cpu.GP + 0x188c) + 4, 1);
    }

    public static uint Delta(uint value, uint maximum, bool increase)
    {
        uint target = input.target(value, maximum, increase);
        return increase ? target - value : value - target;
    }
}
