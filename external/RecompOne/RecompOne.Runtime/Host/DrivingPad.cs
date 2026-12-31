using Silk.NET.SDL;

namespace RecompOne.Runtime.Host;

public enum DriveAction { Handbrake, LookBehind, PoliceMenu, Camera, ShiftDown, ShiftUp, Accelerate, Brake }

// The ordinary PS pad still feeds every menu. Publish a separate sample for
// the race input reader, including keyboard buttons before the pad was mixed in.
public readonly record struct DrivingPad(ushort Keys, byte Buttons, byte Gas, byte Brake, bool Connected)
{
    private static readonly long[] Samples = new long[2];

    public bool Down(DriveAction action) => (Buttons & (1 << (int)action)) != 0;

    internal static int Binding(DriveAction action, bool swap) => action switch
    {
        DriveAction.Handbrake => (int)(swap ? GameControllerButton.B : GameControllerButton.A),
        DriveAction.LookBehind => (int)(swap ? GameControllerButton.A : GameControllerButton.B),
        DriveAction.PoliceMenu => (int)(swap ? GameControllerButton.Y : GameControllerButton.X),
        DriveAction.Camera => (int)(swap ? GameControllerButton.X : GameControllerButton.Y),
        DriveAction.ShiftDown => (int)GameControllerButton.Leftshoulder,
        DriveAction.ShiftUp => (int)GameControllerButton.Rightshoulder,
        DriveAction.Accelerate => InputManager.RightTrigger,
        DriveAction.Brake => InputManager.LeftTrigger,
        _ => -1
    };

    internal static byte Pressure(short axis)
    {
        // SDL reports 0..32767. Allow for a noisy rest position, and keep
        // full travel for both proportional and two-position triggers.
        const int rest = 1024;
        return (byte)((Math.Max(0, axis - rest) * 255 + (32767 - rest) / 2) / (32767 - rest));
    }

    internal static void Publish(int port, ushort keys, byte buttons, byte gas, byte brake) =>
        Volatile.Write(ref Samples[port], (1L << 40) | ((long)brake << 32) | ((long)gas << 24) |
            ((long)buttons << 16) | keys);

    internal static void Clear(int port) => Volatile.Write(ref Samples[port], 0);

    public static DrivingPad Get(int port)
    {
        long sample = Volatile.Read(ref Samples[port]);
        return new((ushort)sample, (byte)(sample >> 16), (byte)(sample >> 24),
            (byte)(sample >> 32), sample != 0);
    }
}
