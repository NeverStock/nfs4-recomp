namespace RecompOne.Runtime.Hle;

public static class Display
{
    public static bool AdaptiveCamera { get; set; }
    public static bool SeparateFrontEnd { get; set; }
    // Logical display size for games with distinct race and front-end pages.
    // Leave unset for games that use the same size in both modes.
    public static (int Width, int Height) RacePageSize { get; set; }
    public static bool DrawingHud { get; set; }
    public static int HudAnchor { get; set; }
    public static Func<uint, int>? HudPacketAnchor { get; set; }
    public static (uint Command, System.Numerics.Vector4 Bounds) HudInset { get; set; }
    public static bool MenuModelFrame { get; set; }
    internal static volatile float ViewportAspect = GpuHle.BaseAspect;
    private static volatile float _raceAspect = GpuHle.BaseAspect;
    public static float RaceAspect => _raceAspect;
    public static volatile bool RaceActive;
    public static void BeginRaceFrame()
    {
        RaceActive = true;
        _raceAspect = AdaptiveCamera ? ViewportAspect : GpuHle.BaseAspect;
    }
    public static void EndRace()
    {
        Sdk.LibPad.ResetMotors();
        RaceActive = false;
        _raceAspect = GpuHle.BaseAspect;
    }

    public static float WideAspect
    {
        get => GpuHle.WideAspect;
        set => GpuHle.WideAspect = value;
    }

    public static float OutputAspect
    {
        get => GpuHle.OutputAspect;
        set => GpuHle.OutputAspect = value > 0f ? value : 4f / 3f;
    }

    public static float TargetAspect
    {
        get => GpuHle.TargetAspect;
        set => GpuHle.TargetAspect = value > 0f ? value : 16f / 9f;
    }

    public static int WideMargin(int width)
    {
        return GpuHle.WideMargin(width);
    }

    public static float SourceAspect
    {
        get => GpuHle.SourceAspect;
        set => GpuHle.SourceAspect = value;
    }
}
