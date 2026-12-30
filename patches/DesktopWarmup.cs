using System.Diagnostics;
using System.Reflection;
using System.Runtime.CompilerServices;
using RecompOne.Runtime.Hle;

namespace Nfs4Port;

internal static class DesktopWarmup
{
    // Compile code, without calling game functions or touching the live
    // dispatch table. Loading and the front end can run at the same time.
    public static void Start()
    {
        if (!RuntimeFeature.IsDynamicCodeCompiled) return;
        new Thread(Prepare) { Name = "game code", IsBackground = true,
            Priority = ThreadPriority.BelowNormal }.Start();
    }

    private static void Prepare()
    {
        var timer = Stopwatch.StartNew();
        int prepared = 0;
        // The first interactive frames execute the front overlay, including
        // the rotating model. Prepare its handlers during the opening movie.
        foreach (var type in new[] { typeof(Recompiled.nfs4_front), typeof(MainMenuWall),
                    typeof(Recompiled.nfs4_nfs4), typeof(Recompiled.SimulationState),
                    typeof(ResultsAudio), typeof(DesktopVehicles),
                    typeof(DesktopRace), typeof(NativePreview), typeof(NativeDrawBuilders),
                    typeof(RaceHud), typeof(RecompOne.Runtime.Interp.InterpBackend), typeof(IndexedScene) })
        {
            foreach (var method in type.GetMethods(BindingFlags.Static | BindingFlags.Instance |
                         BindingFlags.DeclaredOnly | BindingFlags.NonPublic | BindingFlags.Public))
            {
                if (method.ContainsGenericParameters || method.IsAbstract ||
                    (method.Attributes & MethodAttributes.PinvokeImpl) != 0) continue;
                try { RuntimeHelpers.PrepareMethod(method.MethodHandle); ++prepared; }
                catch (NotSupportedException) { return; }
            }
        }
        if (GpuHle.TraceResolvedMaterials)
            Console.WriteLine($"[Race warmup] {prepared} methods in {timer.ElapsedMilliseconds} ms");
    }
}
