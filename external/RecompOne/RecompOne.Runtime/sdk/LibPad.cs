using RecompOne.Runtime.Context;
using RecompOne.Runtime.Hardware;
using RecompOne.Runtime.Host;
using RecompOne.Runtime.Memory;

namespace RecompOne.Runtime.Sdk;

public static class LibPad
{
    private const byte Connected = 0x00;
    private const byte Disconnected = 0xFF;
    private const byte DigitalId = 0x41;
    private const uint PadStateDiscon = 0;
    private const uint PadStateStable = 6;

    private static uint _buf1;
    private static uint _buf2;
    private static readonly PadMotors[] Motors = [new(), new()];
    private static readonly bool[] Analog = new bool[2];
    private static readonly bool Trace = Environment.GetEnvironmentVariable("NFS4_RUMBLE_TRACE") == "1";

    internal static void ResetMotors()
    {
        for (int i = 0; i < Motors.Length; i++)
        {
            Motors[i].Reset();
            InputManager.SetRumble(i, 0, false);
        }
    }

    internal static void Reset()
    {
        _buf1 = _buf2 = 0;
        Array.Clear(Analog);
        ResetMotors();
    }

    internal static void Detach() => Reset();

    public static void PadInitDirect(CpuContext c, IMemory m)
    {
        Reset();
        _buf1 = c.A0;
        _buf2 = c.A1;
        Log.Sdk($"PadInitDirect buf1=0x{_buf1:X8} buf2=0x{_buf2:X8}");
        c.V0 = 0;
    }

    public static void PadStartCom(CpuContext c, IMemory m)
    {
        Refresh(m);
        c.V0 = 0;
    }

    public static void PadStopCom(CpuContext c, IMemory m)
    {
        ResetMotors();
        c.V0 = 0;
    }

    public static void PadEnableCom(CpuContext c, IMemory m)
    {
        c.V0 = 0;
    }

    public static void PadChkVsync(CpuContext c, IMemory m)
    {
        c.V0 = 1;
    }

    public static void PadChkMtap(CpuContext c, IMemory m)
    {
        c.V0 = 0;
    }

    public static void PadGetState(CpuContext c, IMemory m)
    {
        c.V0 = Port(c.A0) >= 0 ? PadStateStable : PadStateDiscon;
    }

    public static void PadInfoMode(CpuContext c, IMemory m)
    {
        // SetPads first enumerates candidate modes, then selects the ID
        // stored in the player's controller settings.
        int port = Port(c.A0);
        c.V0 = 0;
        if (port < 0 || c.A1 != 4) return;
        c.V0 = c.A2 switch { uint.MaxValue => 2, 0 => 4, 1 => 7, _ => 0 };
    }

    public static void PadInfoComb(CpuContext c, IMemory m)
    {
        c.V0 = 0;
    }

    public static void PadInfoAct(CpuContext c, IMemory m)
    {
        c.V0 = (int)c.A2 < 0 ? 2u : 1u;
    }

    public static void PadSetMainMode(CpuContext c, IMemory m)
    {
        int port = Port(c.A0);
        c.V0 = port >= 0 && c.A1 < 2 ? 1u : 0u;
        if (c.V0 != 0) Analog[port] = c.A1 == 1;
    }

    public static void PadSetActAlign(CpuContext c, IMemory m)
    {
        int port = Port(c.A0);
        c.V0 = port >= 0 && Motors[port].Align(m, c.A1) ? 1u : 0u;
        if (port >= 0) InputManager.SetRumble(port, 0, false);
        if (Trace && c.V0 != 0)
            Console.WriteLine($"[Rumble] P{port+1} mapping={m.ReadU32(c.A1):X8} {m.ReadU16(c.A1+4):X4}");
    }

    public static void PadSetAct(CpuContext c, IMemory m)
    {
        int port = Port(c.A0);
        c.V0 = port >= 0 && Motors[port].Bind(c.A1, c.A2) ? 1u : 0u;
        if (port >= 0) InputManager.SetRumble(port, 0, false);
        if (Trace) Console.WriteLine($"[Rumble] P{port+1} buffer={c.A1:X8} length={c.A2} ok={c.V0}");
    }

    private static int Port(uint port) => port switch
    {
        0 => 0,
        0x10 when Controller.Connected2 => 1,
        _ => -1
    };

    private static void RefreshMotors(IMemory m, int port)
    {
        var (large, small) = Motors[port].Read(m);
        InputManager.SetRumble(port, large, small);
    }

    public static void Refresh(IMemory m)
    {
        RefreshMotors(m, 0);
        if (Controller.Connected2) RefreshMotors(m, 1);
        else InputManager.SetRumble(1, 0, false);
        if (_buf1 != 0)
            WritePad(m, _buf1, Controller.State, true, Analog[0],
                Controller.RightX, Controller.RightY, Controller.LeftX, Controller.LeftY);
        if (_buf2 != 0)
            WritePad(m, _buf2, Controller.State2, Controller.Connected2, Analog[1],
                Controller.RightX2, Controller.RightY2, Controller.LeftX2, Controller.LeftY2);
    }

    private static void WritePad(IMemory m, uint buf, ushort buttons, bool present, bool analog, byte rx, byte ry, byte lx, byte ly)
    {
        m.WriteU8(buf + 0, present ? Connected : Disconnected);
        m.WriteU8(buf + 1, present ? (analog ? (byte)0x73 : DigitalId) : Disconnected);
        m.WriteU8(buf + 2, (byte)(buttons & 0xFF));
        m.WriteU8(buf + 3, (byte)(buttons >> 8));
        m.WriteU8(buf + 4, present ? rx : (byte)0x80);
        m.WriteU8(buf + 5, present ? ry : (byte)0x80);
        m.WriteU8(buf + 6, present ? lx : (byte)0x80);
        m.WriteU8(buf + 7, present ? ly : (byte)0x80);
    }
}
