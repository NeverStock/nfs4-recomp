#if NFS4_DESKTOP_RENDERER
using RecompOne.Runtime.Context;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Memory;
using RecompOne.Runtime.Pgxp;

namespace Nfs4Port;

// Only the game thread touches this queue. The results screen starts another
// simulation, but unlike a new race it can display its first frame while the
// asynchronous requests and the new music stream are still being serviced.
internal static class ResultsAudio
{
    private const uint ShowStats = 0x80118300;
    private const uint Ticks = 0x8013ef8c;
    private const uint Timeout = 0x280; // Same deadline as AudioTrk_PreLoad.
    private static uint _start;
    private static int _passes;
    private static bool _engines, _track;
    internal static bool Resuming { get; private set; }
    internal static bool Active { get; private set; }

    internal static bool Begin(PSMemory mem)
    {
        if (Resuming) return true;
        _engines = _track = false;
        _passes = 0;
        Active = mem.ReadU32(ShowStats) == 1;
        if (Active) _start = mem.ReadU32(Ticks);
        return false;
    }

    internal static bool Engines => !Resuming || _engines;
    internal static bool Track => !Resuming || _track;

    internal static bool DeferEngines(uint complete)
    {
        if (!Active) return false;
        _engines = complete == 0;
        return true;
    }

    internal static bool DeferTrack(uint complete)
    {
        if (!Active) return false;
        _track = complete == 0;
        return true;
    }

    internal static void End()
    {
        if (!Active) return;
        Active = false;
        ++_passes;
        if (GpuHle.TraceResolvedMaterials && (_passes == 1 || !(_track || _engines)))
            Console.WriteLine($"[Results audio] pass {_passes} engines pending {_engines} track pending {_track}");
    }

    internal static void Pump(CpuContext cpu, PSMemory mem)
    {
        if ((!_engines && !_track) || Active || Resuming) return;
        if (mem.ReadU32(ShowStats) != 1 ||
            unchecked(mem.ReadU32(Ticks) - _start) >= Timeout)
        {
            if (GpuHle.TraceResolvedMaterials) Console.WriteLine($"[Results audio] stopped after {_passes} passes");
            _track = _engines = false;
            return;
        }
        // The original calls write their own stack frames below SP. Preserve
        // all registers including the high-precision tags of the HUD caller.
        var snapshot = cpu.Snapshot();
        Span<PgxpValue> tags = stackalloc PgxpValue[PgxpCpu.RegisterCount];
        bool tracking = Pgxp.CpuTracking;
        if (tracking) PgxpCpu.SaveRegisters(tags);
        Resuming = Active = true;
        try
        {
            Recompiled.nfs4_nfs4.func_800775EC_Orig(cpu, mem);
        }
        finally
        {
            Resuming = Active = false;
            cpu.Restore(snapshot);
            if (tracking) PgxpCpu.RestoreRegisters(tags);
        }
    }
}
#endif
