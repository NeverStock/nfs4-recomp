using Microsoft.Win32.SafeHandles;
using System.Runtime.InteropServices;

namespace RecompOne.Runtime.Host;

// One timer per waiting thread. Avoid changing the system-wide timer resolution.
internal static class TickWait
{
    [DllImport("kernel32.dll", ExactSpelling = true)]
    private static extern SafeWaitHandle CreateWaitableTimerExW(nint attributes, nint name, uint flags, uint access);
    [DllImport("kernel32.dll", ExactSpelling = true)]
    private static extern bool SetWaitableTimer(SafeWaitHandle timer, ref long due, int period,
        nint callback, nint arg, bool resume);

    private sealed class Timer : WaitHandle
    {
        public Timer() => SafeWaitHandle = CreateWaitableTimerExW(0, 0, 2, 0x100002);
    }

    [ThreadStatic] private static Timer? _timer;

    internal static void Delay(double ms)
    {
        if (OperatingSystem.IsWindows())
        {
            var timer = _timer ??= new Timer();
            long due = -Math.Max(1L, (long)(ms * 10000));
            if (!timer.SafeWaitHandle.IsInvalid && SetWaitableTimer(timer.SafeWaitHandle, ref due, 0, 0, 0, false))
            {
                timer.WaitOne();
                return;
            }
        }
        if (ms >= 1) Thread.Sleep(1);
        else Thread.Yield();
    }
}
