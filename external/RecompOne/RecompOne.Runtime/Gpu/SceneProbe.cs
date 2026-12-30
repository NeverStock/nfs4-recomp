using System.Collections.Concurrent;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Host;
using RecompOne.Runtime.Memory;

namespace RecompOne.Runtime;

// Small visibility samples only. The backend owns the read, the game thread owns
// the destination, VRAM shadow and the original odd-pixel word padding.
public sealed class SceneProbe
{
    private static readonly ConcurrentQueue<SceneProbe> Requests = new();
    private readonly ManualResetEventSlim _done = new(false);
    private readonly ushort[] _pixels = new ushort[26];
    private int _x, _y;
    private uint _destination;
    private Exception? _error;
    private Interp.InterpBackend? _renderer;
    private Gpu? _gpu;
    private IMemory? _memory;
    // Render thread only. Poll without blocking during interpolated draws.
    private static SceneProbe? _pending;
    internal static bool InFlight => _pending != null;
    private IVisibilityTransfer? _transfer;

    internal static void Collect(bool wait = false)
    {
        if (_pending is not { } probe) return;
        try
        {
            if (!probe._transfer!.CollectVisibility(probe._pixels, wait)) return;
        }
        catch (Exception ex) { probe._error = ex; }
        _pending = null;
        probe._transfer = null;
        probe._done.Set();
    }

    internal static bool PendingFor(Interp.InterpBackend renderer) =>
        Requests.TryPeek(out var request) && ReferenceEquals(request._renderer, renderer);

    public bool Queue(IMemory memory, uint rect, uint destination)
    {
        if (!GpuJobs.Claimed || GpuJobs.IsOwner || !Gpu.AcceptsNativeDraws ||
            Runtime.Gpu is not { } gpu || GpuHle.Backend is not Interp.InterpBackend renderer ||
            memory.ReadU16(rect + 4) != 5 || memory.ReadU16(rect + 6) != 5) return false;
        Complete();
        _x = memory.ReadU16(rect) & (Gpu.VramWidth - 1);
        _y = memory.ReadU16(rect + 2) & (Gpu.VramHeight - 1);
        if ((_x + 5 > Gpu.VramWidth || _y + 5 > Gpu.VramHeight) && !renderer.CanWrapProbe) return false;
        _gpu = gpu;
        _renderer = renderer;
        _memory = memory;
        _destination = destination;
        _error = null;
        _done.Reset();
        Requests.Enqueue(this);
        GpuJobs.Wake();
        return true;
    }

    internal static void Drain()
    {
        // Only between presentations. Never interrupt an intermediate pose.
        while (Requests.TryDequeue(out var request))
        {
            Collect(true);
            try
            {
                request._transfer = request._renderer!.ReadSceneRegion(request._x, request._y, 5, 5, request._pixels.AsSpan(0, 25));
                if (request._transfer != null)
                {
                    _pending = request;
                    continue;
                }
            }
            catch (Exception ex) { request._error = ex; }
            request._done.Set();
        }
    }

    public void Complete()
    {
        if (_memory is not { } memory) return;
        _done.Wait();
        var gpu = _gpu;
        _memory = null;
        _renderer = null;
        _gpu = null;
        if (_error != null) throw new InvalidOperationException("Scene visibility read failed", _error);
        if (!ReferenceEquals(Runtime.Gpu, gpu) || !ReferenceEquals(Runtime.Mem, memory)) return;
        gpu!.CommitReadback(_x, _y, 5, 5, _pixels);
        for (int i = 0; i < 26; i += 2)
            memory.WriteU32(_destination + (uint)i * 2, (uint)(_pixels[i] | (_pixels[i + 1] << 16)));
    }
}
