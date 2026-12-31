using RecompOne.Runtime.Hardware;
using RecompOne.Runtime.Host;
using RecompOne.Runtime.Memory;

namespace Nfs4Port;

// Input_Update reads two player maps followed by a shared map for shortcuts.
// Replace only the actual driving actions. The guest still owns edge detection,
// the police modifier, the replay queue and all the pause/menu shortcuts.
internal readonly record struct RaceControls(DrivingPad First, DrivingPad Second)
{
    internal const uint Map = 0x80114ecc, Stride = 0x130, Look = Map + 2 * Stride + 22 * 4;

    internal static RaceControls Capture() => HostWindow.GraphicsOptions.ModernDriving
        ? new(DrivingPad.Get(0), DrivingPad.Get(1)) : default;

    private static bool Key(DrivingPad pad, uint binding) =>
        (byte)binding == 2 && (pad.Keys & (binding >> 8)) != 0;

    internal uint Button(IMemory memory, uint address, uint original)
    {
        if (!First.Connected && !Second.Connected) return original;
        uint offset = address - Map;
        bool look = address == Look || address == Look + 4;
        if (!look && offset >= Stride * 2) return original;
        uint player = look ? (address - Look) / 4 : offset / Stride;
        var pad = player == 0 ? First : Second;
        if (!pad.Connected) return original;
        // Use the action slot, not the PS button assigned to it. The A/B/C
        // configurations can move look-back and both shifts between controls.
        int slot = look ? -1 : (int)(offset % Stride / 4);
        bool held;
        switch (slot)
        {
            case -1: held = pad.Down(DriveAction.LookBehind); break;
            case 0: held = pad.Down(DriveAction.PoliceMenu); break;
            case 6: case 46: held = pad.Down(DriveAction.Handbrake); break;
            case 24: case 40: case 47: held = pad.Down(DriveAction.Camera); break;
            case 25: case 56: held = pad.Down(DriveAction.ShiftUp); break;
            case 26:
                held = pad.Down(DriveAction.ShiftDown) &&
                       !(Radio(memory, player) && memory.ReadU32(Map + player * Stride + 45 * 4) != 0);
                break;
            case 45: held = pad.Down(DriveAction.ShiftDown); break;
            default: return original;
        }
        return held || Key(pad, memory.ReadU32(address)) ? 255u : 0u;
    }

    private static bool Radio(IMemory memory, uint player) => memory.ReadU32(0x8013e510 + player * 4) == 1;

    internal static bool RadioOpen(IMemory memory) =>
        Radio(memory, 0) && memory.ReadU32(Map + 45 * 4) != 0;

    // The radio overlay skips pedal reads whose old face button doubles as
    // a command. Sample both independent triggers at the common exit so a
    // press or release during a radio call is still recorded on that tick.
    internal void Pedals(IMemory memory, uint player, uint flags)
    {
        var pad = player == 0 ? First : Second;
        if (!pad.Connected || player > 1) return;
        uint map = Map + player * Stride;
        uint backup = Radio(memory, player) ? memory.ReadU32(map + 45 * 4) : 0;
        uint gas = memory.ReadU32(map + 4 * 4), brake = memory.ReadU32(map + 5 * 4);
        memory.WriteU8(flags - 2, gas != backup && Key(pad, gas) ? (byte)255 : pad.Gas);
        memory.WriteU8(flags - 1, brake != backup && Key(pad, brake) ? (byte)255 : pad.Brake);
    }
}
