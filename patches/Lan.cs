using System.Runtime.InteropServices;
using RecompOne.Runtime.Host;
using RecompOne.Runtime.Context;
using RecompOne.Runtime.Memory;
using RecompOne.Runtime.Host.Window;

namespace Nfs4Port;

internal static class Lan
{
    // Matched by vita/lan.hpp in the shared transport.
    internal enum Hook : uint { Menu, Setup, Car, Tick, Controls, Cleanup, Input, AfterCar, Music, MusicInput, PursuitEnd, Blockade, TrafficHalf }
    private const string Library = "nfs4-renderer";
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    private static extern void nfs4_lan_start(uint mode, [MarshalAs(UnmanagedType.LPUTF8Str)] string address);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    private static extern unsafe void nfs4_lan_step(Hook hook, byte* ram, uint value);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    private static extern uint nfs4_lan_status();
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    private static extern unsafe uint nfs4_lan_menu(byte* ram, uint screen, uint key, uint stack, uint row);

    // Offline play can also be started with the managed renderer alone.
    private static bool menuAvailable = true;
    internal static unsafe uint Menu(IMemory memory, uint screen, uint key, uint stack, uint row)
    {
        if (!menuAvailable || memory is not PSMemory m) return 0;
        uint extra = 0;
        if (row < 0x100 && HighStakesSettings.GameOptions(m, screen, key, stack, row, out extra))
            return extra;
        try
        {
            fixed (byte* ram = m.Ram)
            {
                if (row == 0x100 && key == 0 && stack == 0 && HostWindow.GraphicsOptions.ConsumeWindowChange())
                    row = 0x108;
                uint result = nfs4_lan_menu(ram, screen, key, stack, row);
                if (key != 0 && result != 0) enabled = nfs4_lan_status() != 0;
                return extra != 0 ? extra : result;
            }
        }
        catch (Exception error) when (error is DllNotFoundException or EntryPointNotFoundException or BadImageFormatException)
        {
            menuAvailable = false;
            Console.Error.WriteLine("[LAN] Menu unavailable: " + error.Message);
            return 0;
        }
    }

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    private static extern unsafe uint nfs4_lan_pair(byte* ram, uint first, uint second, uint contact);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    private static extern uint nfs4_lan_admit_input();

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    private static extern unsafe uint nfs4_lan_input(byte* ram, uint address);

    internal static unsafe bool Input(IMemory memory, uint address)
    {
        if (!enabled || memory is not PSMemory m) return false;
        fixed (byte* p = m.Ram) return nfs4_lan_input(p, address) != 0;
    }

    internal static bool AdmitInput() => !enabled || nfs4_lan_admit_input() != 0;

    internal static unsafe bool Pair(IMemory memory, uint first, uint second, bool contact)
    {
        if (!enabled || memory is not PSMemory m) return false;
        fixed (byte* p = m.Ram) return nfs4_lan_pair(p, first, second, contact ? 1u : 0u) != 0;
    }

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    private static extern uint nfs4_lan_remote_traffic(uint car);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    private static extern unsafe uint nfs4_lan_present_traffic(byte* ram, uint* changes);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    private static extern uint nfs4_lan_remote_pursuit();

    internal static bool RemotePursuit() => enabled && nfs4_lan_remote_pursuit() != 0;
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    private static extern uint nfs4_lan_pursuit_ended();

    internal static bool FinishPursuit(CpuContext c, IMemory m)
    {
        if (!enabled || nfs4_lan_pursuit_ended() == 0 || m.ReadU32(0x8011f380u) != 0) return false;
        m.WriteU32(0x8011f380u, 1);
        uint a0 = c.A0, ra = c.RA;
        c.A0 = 2;
        Recompiled.nfs4_nfs4.func_800B92D8(c, m);
        c.A0 = a0; c.RA = ra;
        return true;
    }

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    private static extern unsafe uint nfs4_lan_prepare_blockade(byte* ram, uint* args);

    private static unsafe void PresentBlockade(CpuContext c, PSMemory m)
    {
        if (c.GP != 0x8013d83cu || c.SP < 0x80011000u ||
            c.SP > 0x80200000u || (c.SP & 3u) != 0) return;
        uint* args = stackalloc uint[3];
        fixed (byte* p = m.Ram)
            if (nfs4_lan_prepare_blockade(p, args) == 0) return;
        uint a0 = c.A0, a1 = c.A1, a2 = c.A2, a3 = c.A3, ra = c.RA, sp = c.SP;
        try
        {
            if (args[0] == 0)
                Recompiled.nfs4_nfs4.Object_ClearCustomObjects__Fv(c, m);
            else
            {
                // The scheduler restored the normal stack before func_80076B90.
                // The routine only reads the local blockade_t passed in A1.
                c.SP = sp - 0x30u;
                c.A0 = 0;
                c.A1 = c.SP + 0x10u;
                m.WriteU32(c.A1 + 8u, args[0]);
                m.WriteU32(c.A1 + 0x14u, args[1]);
                m.WriteU32(c.A1 + 0x18u, args[2]);
                Recompiled.nfs4_nfs4.SetupBlockadeElements__15AIHigh_BasicCopP10blockade_t(c, m);
            }
        }
        finally
        {
            c.A0 = a0; c.A1 = a1; c.A2 = a2; c.A3 = a3; c.RA = ra; c.SP = sp;
        }
    }

    internal static bool RemoteTraffic(uint car) => enabled && nfs4_lan_remote_traffic(car) != 0;

    // After both physics steps, before audio and scene capture. Palette
    // changes must go through the local game's texture upload path.
    internal static unsafe void PresentTraffic(CpuContext c, IMemory memory)
    {
        if (!enabled || memory is not PSMemory m) return;
        uint* changes = stackalloc uint[18];
        uint count;
        fixed (byte* p = m.Ram) count = nfs4_lan_present_traffic(p, changes);
        PresentBlockade(c, m);
        if (count == 0) return;
        uint a0 = c.A0, a1 = c.A1, ra = c.RA;
        for (uint i=0; i<count; ++i)
        {
            c.A0 = changes[2*i];
            c.A1 = changes[2*i+1];
            Recompiled.nfs4_nfs4.R3DCar_ChangeTrafficColor__FP8Car_tObji(c, m);
        }
        c.A0 = a0; c.A1 = a1; c.RA = ra;
    }

    private static bool enabled;
    internal static void Configure(string option)
    {
        if (option == null) return;
        string address = "";
        uint role;
        if (option.StartsWith("host@", StringComparison.Ordinal))
        {
            address = option[5..];
            role = 1;
        }
        else if (option == "host") role = 1;
        else
        {
            role = 2;
            if (option != "join") address = option;
        }
        nfs4_lan_start((uint)role, address.Trim());
        enabled = true;
    }
    internal static unsafe void Step(Hook hook, IMemory memory, uint value)
    {
        if (!enabled || memory is not PSMemory m) return;
        fixed (byte* p = m.Ram) nfs4_lan_step(hook, p, value);
        if (hook == Hook.Cleanup) enabled = nfs4_lan_status() != 0;
    }
}
