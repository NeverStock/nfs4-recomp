using RecompOne.Runtime.Hle;

namespace RecompOne.Runtime.Interp;

// The runtime owns storage and presentation deadlines. Arithmetic is built
// from shared/graphics/frame_timing.hpp for both .NET and native targets.
internal sealed class InterpClock
{
    public const int MaxDisplayFrames = FrameTiming.MaxDisplayFrames;
    internal const double ComposeReserveMs = FrameTiming.ComposeReserveMs;

    private readonly float[] _weights = new float[MaxDisplayFrames];
    private FrameSchedule _schedule;

    public ReadOnlySpan<float> Weights(int count) => _weights.AsSpan(0, count);
    public void Reset() => _schedule.Reset();
    public int Advance(int sourceRate, int targetRate) =>
        _schedule.Advance(sourceRate, targetRate, _weights);
    internal bool RecoverLateSkip(double lead) => _schedule.RecoverLateSkip(lead, _weights);

    internal static double FirstBudget(double interval, double elapsedSinceSwap, double requested) =>
        FrameTiming.FirstBudget(interval, elapsedSinceSwap, requested);
    internal static double AlignFirstPose(double deadline, double period, double debt,
                                          double ageAtDeadline, double weight) =>
        FrameTiming.AlignFirstPose(deadline, period, debt, ageAtDeadline, weight);
    internal static int DuePose(int index, int count, double elapsed, double period) =>
        FrameTiming.DuePose(index, count, elapsed, period);
    internal static double NextDeadline(double deadline, double actual, double period, ref double debt) =>
        FrameTiming.NextDeadline(deadline, actual, period, ref debt);
}
