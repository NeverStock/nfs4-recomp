namespace RecompOne.Runtime.Interp;

internal sealed class InterpClock
{
    public const int MaxDisplayFrames = 8;
    
    private readonly float[] _weights = new float[MaxDisplayFrames];
    
    private long _logicalTicks;
    private long _displayTicks;
    private int _tickSource;
    private int _tickTarget;
    private int _deferred;
    private double _firstLead;

    // A camera can be unavailable on the first scene after loading. That
    // scene was still displayed. An unarmed timer must not give its successor
    // a second full interval, or infinite slack for skipping a source.
    internal static double FirstBudget(double interval, double elapsedSinceSwap, double requested)
        => interval > 0 && elapsedSinceSwap >= 0
            ? Math.Min(requested, Math.Max(0, interval - elapsedSinceSwap))
            : requested;

    // Simulation ticks are 15.625 ms apart. There must also be time to
    // render and submit the following sample, including a visibility read.
    internal const double ComposeReserveMs = 5.5;

    // A cut may leave the first pose scheduled just as its source is
    // published. Align the nominal deadline to simulation time gradually,
    // once per tick. Reject individual publication spikes and leave
    // recovery from a slow draw to NextDeadline.
    internal static double AlignFirstPose(double deadline, double period, double debt,
                                          double ageAtDeadline, double weight)
    {
        double desiredAge = weight * (1000.0 / 64) + .5;
        double error = desiredAge - (ageAtDeadline - debt);
        return deadline + Math.Clamp(error, -period, period) / 32;
    }

    // At four or five samples per tick, one slow draw still leaves enough
    // producer headroom to show the next sample. Dropping it would double
    // the following camera step. Keep bounded recovery for a real stall.
    internal static int DuePose(int index, int count, double elapsed, double period)
    {
        double grace = count >= 4 ? 1.75 : .75;
        if (index <= 0 || count < 3 || period <= 0 || elapsed <= (index + grace) * period)
            return index;
        return Math.Min(count - 1, (int)(elapsed / period + .25));
    }

    // Bound catch-up after an overrun. Keep the absolute time line, but
    // repay at most 1/16 of an interval per subsequent swap. A genuine
    // discontinuity gets a new origin rather than a long burst of frames.
    internal static double NextDeadline(double deadline, double actual, double period, ref double debt)
    {
        double late = Math.Max(0, actual - deadline);
        if (late > 1.75 * period)
        {
            debt = 0;
            return actual + period;
        }
        double correction = Math.Min(period / 16, debt + late);
        debt = Math.Min(1.75 * period, debt + late - correction);
        return deadline + period + late - correction;
    }
    
    public ReadOnlySpan<float> Weights(int count)
    {
        return _weights.AsSpan(0, count);
    }
    
    public void Reset()
    {
        _logicalTicks = 0;
        _displayTicks = 0;
        _tickSource = 0;
        _tickTarget = 0;
        _deferred = 0;
    }
    
    public int Advance(int sourceRate, int targetRate)
    {
        if (sourceRate <= 0 || targetRate <= 0)
        {
            Reset();
            _weights[0] = 1f;
            return 1;
        }
        
        if (_tickSource != sourceRate || _tickTarget != targetRate)
        {
            _logicalTicks = 0;
            _displayTicks = 0;
            _tickSource = sourceRate;
            _tickTarget = targetRate;
            _deferred = 0;
        }
        
        _logicalTicks += targetRate;
        
        var frames = (int)((_logicalTicks - _displayTicks) / sourceRate);
        frames = Math.Min(frames, MaxDisplayFrames);
        
        for (var i = 0; i < frames; i++)
        {
            _displayTicks += sourceRate;
            _weights[i] = Math.Clamp((targetRate + _displayTicks - _logicalTicks) / (float)targetRate, 0f, 1f);
        }
        
        return frames;
    }

    // A zero-output tick normally has a full source period until the next
    // deadline. If the producer slipped, use the already available endpoint
    // and defer the skip until the source has regained its lead.
    internal bool RecoverLateSkip(double untilDeadlineAtPublication)
    {
        if (_tickTarget <= 0 || _tickTarget >= _tickSource) return false;
        // Allow one tick of correction only while the producer is actually
        // catching up. A synchronous probe can hold it to the output rate.
        // In that case give up after half a tick, as with a stalled producer.
        double period = 1000.0 / _tickSource;
        double gain = 1000.0 / _tickTarget - period;
        if (_deferred == 0) _firstLead = untilDeadlineAtPublication;
        double expected = _deferred * gain;
        if (untilDeadlineAtPublication >= period + ComposeReserveMs || expected >= period ||
            (expected >= period * .5 && untilDeadlineAtPublication - _firstLead < expected * .5))
        {
            _deferred = 0;
            return false;
        }
        ++_deferred;
        _logicalTicks = _displayTicks = 0;
        _weights[0] = 1f;
        return true;
    }
}
