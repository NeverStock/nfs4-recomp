using RecompOne.Runtime.Context;
using RecompOne.Runtime.Events;
using RecompOne.Runtime.Memory;

namespace RecompOne.Runtime.Sdk;

public static class LibEtc
{
    internal static double LastWaitMs = double.NegativeInfinity;
    
    private static int _vcount;
    private static readonly VSyncEvent _vsyncEvent = new();

    private static double HblankHz => LibGpu.Pal ? 15625.0 : 15734.0; //correct?

    private static int _lastVSyncCount;
    internal static int PresentMode;
    private static double _lastVSyncMs;

    public static void VSync(CpuContext c, IMemory m)
    {
        var mode = (int)c.A0;
        if (Log.VSyncOn) Log.Sdk($"VSync({mode})");
        if (mode < 0)
        {
            c.V0 = (uint)Interrupts.VBlankCount;
            return;
        }

        if (mode == 1)
        {
            c.V0 = Elapsed();
            return;
        }

        PresentMode = mode;
        LastWaitMs = Interrupts.ClockMs;
        Interp.VideoRate.Push(mode == 0 ? 1 : mode);
        Runtime.PresentFrame();
        WaitVBlanks(c, m, mode == 0 ? 1 : mode);
        var elapsed = Elapsed();
        _lastVSyncCount = Interrupts.VBlankCount;
        _lastVSyncMs = Interrupts.ClockMs;
        _vcount++;

        if (Event.HasAnyListeners<VSyncEvent>())
        {
            var e = _vsyncEvent;
            e.Context = c;
            e.Memory = m;
            e.Frame = _vcount;
            Event.Dispatch(e);
        }

        c.V0 = elapsed;
    }

    private static uint Elapsed()
    {
        return (uint)((Interrupts.ClockMs - _lastVSyncMs) * HblankHz / 1000.0) & 0xFFFF;
    }

    private const double SleepMarginMs = 2.0;

    private static void WaitVBlanks(CpuContext c, IMemory m, int count)
    {
        var target = _lastVSyncCount + count;

        var began = Interrupts.ClockMs;

        while (Interrupts.VBlankCount < target)
        {
            if (Interrupts.Turbo)
            {
                Interrupts.ForceVBlank(c, m);
                continue;
            }

            var remaining = Interrupts.MsToNextVBlank;
            if (remaining > SleepMarginMs)
            {
                var ms = (int)(remaining - SleepMarginMs);
                // On Windows a hidden or occluded window can lose the
                // short Sleep quantum. One 15.6 ms oversleep here produces
                // a double field and an immediate duplicate on the next swap.
                if (ms > 0)
                {
                    if (PresentMode == 0 && !Hle.Display.RaceActive)
                        Host.TickWait.Delay(ms);
                    else Thread.Sleep(ms);
                }
            }
            else
            {
                Thread.SpinWait(64);
            }

            Interrupts.PollNow(c, m);
        }

        var waited = Interrupts.ClockMs - began;

        var extra = Interrupts.VBlankCount - target;
    }
}