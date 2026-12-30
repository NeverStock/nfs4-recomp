using RecompOne.Runtime;
using RecompOne.Runtime.Context;
using RecompOne.Runtime.Memory;
using RecompOne.Runtime.Sdk;

namespace Nfs4Port.Patches;

public static class MoviePatch
{
    private static uint _lastFrame;
    private static int _due;

    // The NTSC disc interleaves 8 chunks with XA and padding. Individual
    // frame LBAs are unevenly spaced. Keep the decoder on a 4-field clock
    // and leave audio delivery to the sector clock on the reader thread.
    private static void PaceMovie(CpuContext c, IMemory m, uint header)
    {
        if (Interrupts.Turbo || LibGpu.Pal || m.ReadU16(header + 6) != 8 ||
            m.ReadU16(header + 16) != 256 || m.ReadU16(header + 18) != 240)
        {
            _lastFrame = 0;
            return;
        }

        uint frame = m.ReadU32(header + 8);
        Interrupts.PollNow(c, m);
        int now = Interrupts.VBlankCount;
        int remaining = unchecked(_due - now);
        if (_lastFrame == 0 || frame != _lastFrame + 1 || remaining < -3 || remaining > 4)
            _due = now;
        _lastFrame = frame;

        while (unchecked(_due - Interrupts.VBlankCount) > 0 && !Interrupts.Turbo)
        {
            double left = Interrupts.MsToNextVBlank;
            if (left >= 2) Thread.Sleep((int)left - 1);
            else Thread.SpinWait(64);
            Interrupts.PollNow(c, m);
        }
        _due = unchecked(_due + 4);
    }

    // the movie player (func_8004D8BC) polls StGetNext up to 50000 times and treats running
    // out as the end of the movie. On a PS1 that spin lasts long enough for the next frame to
    // come off the disc. The recompiled version runs this loop too quickly, causing the intro 
    // movie to be skipped. Add a delay to each empty poll.
    public static void StGetNext(CpuContext c, IMemory m)
    {
        var a0 = c.A0;
        var a1 = c.A1;
        LibCdStream.StGetNext(c, m);
        if (c.V0 == 0)
        {
            PaceMovie(c, m, m.ReadU32(a1));
            return;
        }

        Thread.Sleep(1);
        c.A0 = a0;
        c.A1 = a1;
    }
}
