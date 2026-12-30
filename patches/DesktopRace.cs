using System.Numerics;
using System.Runtime.InteropServices;
using System.Text;
using RecompOne.Runtime;
using RecompOne.Runtime.Context;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Memory;
using RecompOne.Runtime.Sdk;
using Game = Recompiled.nfs4_nfs4;
using Graphics = RecompOne.Runtime.Host.HostWindow.GraphicsOptions;

namespace Nfs4Port;

internal static unsafe class DesktopRace
{
    private const string Library = "nfs4-renderer";
    private static readonly string TracePath = Environment.GetEnvironmentVariable("NFS4_RENDER_TRACE");
    private static readonly Lazy<bool> Bridge = new(Initialize);
    private static IndexedScene _batch;
    private static string _track, _loadedTrack;
    private static int _generation;
    private static byte[] _file;
    private static readonly SceneView[] Views = [new(0), new(1)];
    private static SceneView _building;
    private static bool _tracedCarEffectWithoutGroup;

    private sealed class SceneView(uint slot)
    {
        public readonly uint Slot = slot;
        public uint Id;
        public SceneCamera Camera;
        public bool Pending, Split;
        private const int Stride = 14;
        private int[] _objects = new int[128 * Stride];
        private int _count;
        private bool _scheduled;
        private readonly ManualResetEventSlim _ready = new(true);
        private Exception _error;

        public Span<int> ReserveObject(uint definition, int light)
        {
            // A late submission after the world pass joins the first batch
            // before touching its array, and is flushed at DrawView.
            if (_scheduled) Finish();
            if (_count == _objects.Length / Stride) Array.Resize(ref _objects, 2 * _objects.Length);
            var target = _objects.AsSpan(_count++ * Stride, Stride);
            target[0] = (int)definition;
            target[1] = light;
            return target[2..];
        }

        // The worker reads only the sealed object records and its native view
        // slot. Guest RAM, GTE and the GL context stay on their owner threads.
        public void Schedule()
        {
            if (_count == 0 || _scheduled) return;
            _scheduled = true;
            _ready.Reset();
            if (_count < 32 || Environment.ProcessorCount < 3 ||
                !ThreadPool.UnsafeQueueUserWorkItem(static view => view.Transform(), this, preferLocal: false))
                Transform();
        }

        private void Transform()
        {
            try
            {
                fixed (int* records = _objects)
                {
                    uint done = TransformObjects(Slot, records, (uint)_count);
                    if (done != _count)
                        throw new InvalidOperationException($"Unknown track object 0x{records[done * Stride]:X8}.");
                }
            }
            catch (Exception e) { _error = e; }
            finally { _ready.Set(); }
        }

        public void Finish()
        {
            if (!_scheduled && _count > 0) Transform();
            _ready.Wait();
            _scheduled = false;
            _count = 0;
            if (_error != null)
            {
                var cause = _error;
                _error = null;
                throw new InvalidOperationException("Track object batch failed.", cause);
            }
        }
    }

    private struct Callbacks
    {
        public delegate* unmanaged[Cdecl]<nint> Texture;
        public delegate* unmanaged[Cdecl]<nint, int, int, int, int, uint*, void> Upload;
        public delegate* unmanaged[Cdecl]<byte*, uint, ushort*, uint, nint> Mesh;
        public delegate* unmanaged[Cdecl]<nint, void> Release;
        public delegate* unmanaged[Cdecl]<nint, nint, uint, uint, uint, int, int, float*, uint*, uint, float, float, void> Draw;
        public delegate* unmanaged[Cdecl]<byte*, byte*, uint, uint> ReadFile;
        public delegate* unmanaged[Cdecl]<byte*, void> Log;
    }

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "nfs4_present_part_v3")]
    private static extern int PresentPart(byte* ram, uint size, uint owner, uint slot, uint axes, uint origin,
        uint mesh, int first, uint camera, uint* output, float* bias, float* trace);

    private static bool firstPart;
    private static readonly bool TraceContacts = Environment.GetEnvironmentVariable("NFS4_CONTACT_TRACE") == "1";

    internal static bool PresentCarPart(CpuContext cpu, IMemory memory, uint owner, Span<uint> part, out Vector4 depthBias, out Vector4 archPlane)
    {
        depthBias = archPlane = default;
        if (memory is not PSMemory ps || !ps.CanMapSimulation) return false;
        float* bias = stackalloc float[8];
        bool first = firstPart;
        firstPart = false;
        float* metrics = stackalloc float[13];
        bool trace = first && TraceContacts && owner == ps.ReadU32(0x80110d0c);
        int changed;
        fixed (byte* ram = ps.Ram)
        fixed (uint* dst = part)
            changed = PresentPart(ram, (uint)ps.Ram.Length, owner, cpu.S4 / 36, cpu.A0, cpu.A1, cpu.A2,
                first ? 1 : 0, _building?.Slot ?? uint.MaxValue, dst, bias, trace ? metrics : null);
        if (trace)
            Console.WriteLine("[contact] " + string.Join(" ", new ReadOnlySpan<float>(metrics, 13).ToArray().Select(v => (int)(v * 100))));
        depthBias = new Vector4(bias[0], bias[1], bias[2], bias[3]) * 0.25f;
        archPlane = new Vector4(bias[4], bias[5], bias[6], bias[7]);
        return changed != 0;
    }

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "nfs4_scene_init_v4")]
    private static extern void Init(Callbacks* callbacks);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "nfs4_scene_reset")]
    private static extern void ResetScene();
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "nfs4_scene_load_v4")]
    private static extern int Load(byte* ram, uint size, ushort* vram, [MarshalAs(UnmanagedType.LPUTF8Str)] string track,
        uint animations, uint animationCount);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "nfs4_scene_view_slot_v4")]
    private static extern int View(byte* ram, uint size, uint view, uint context, float lens, float x, float y,
        uint* state, uint slot, int* fog, int drawPercent, int fogPercent);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "nfs4_scene_objects_v1")]
    private static extern uint TransformObjects(uint slot, int* objects, uint count);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "nfs4_scene_draw_slot")]
    private static extern void Draw(byte* ram, uint size, ushort* vram, int view, uint slot);

    private static bool Initialize()
    {
        var callbacks = new Callbacks
        {
            Texture = &CreateTexture, Upload = &UploadTexture, Mesh = &CreateMesh,
            Release = &Release, Draw = &RecordDraw, ReadFile = &ReadFile, Log = &Log
        };
        try { Init(&callbacks); }
        catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException or BadImageFormatException)
        {
            Trace("Indexed scene unavailable: " + ex.Message);
            return false;
        }
        Trace("Indexed scene bridge ready");
        return true;
    }

    private static void Trace(string message)
    {
        if (string.IsNullOrWhiteSpace(TracePath)) return;
        try { File.AppendAllText(TracePath, message + Environment.NewLine); }
        catch (IOException) { }
        catch (UnauthorizedAccessException) { }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(System.Runtime.CompilerServices.CallConvCdecl)])]
    private static void Log(byte* message) => Trace(Marshal.PtrToStringUTF8((nint)message));

    [UnmanagedCallersOnly(CallConvs = [typeof(System.Runtime.CompilerServices.CallConvCdecl)])]
    private static uint ReadFile(byte* name, byte* destination, uint capacity)
    {
        if (destination == null)
        {
            _file = null;
            try
            {
                var fs = Runtime.Cd?.Fs;
                if (fs != null && fs.Locate(Marshal.PtrToStringUTF8((nint)name), out var lba, out var size))
                    _file = fs.ReadSectors(lba, checked((int)size));
            }
            catch (Exception ex) when (ex is IOException or ArgumentException or OverflowException)
            {
                Trace("Reading indexed scene asset: " + ex.Message);
            }
            return (uint)(_file?.Length ?? 0);
        }
        var file = _file;
        _file = null;
        if (file == null || file.Length > capacity) return 0;
        file.AsSpan().CopyTo(new Span<byte>(destination, file.Length));
        return (uint)file.Length;
    }

    private static nint Hold(object value) => GCHandle.ToIntPtr(GCHandle.Alloc(value));
    private static T Get<T>(nint value) => (T)GCHandle.FromIntPtr(value).Target;

    [UnmanagedCallersOnly(CallConvs = [typeof(System.Runtime.CompilerServices.CallConvCdecl)])]
    private static nint CreateTexture() => Hold(new MeshAtlas(4096, 4096));

    [UnmanagedCallersOnly(CallConvs = [typeof(System.Runtime.CompilerServices.CallConvCdecl)])]
    private static void UploadTexture(nint handle, int x, int y, int w, int h, uint* pixels) =>
        Get<MeshAtlas>(handle).Upload(x, y, w, h, new ReadOnlySpan<uint>(pixels, checked(w * h)));

    [UnmanagedCallersOnly(CallConvs = [typeof(System.Runtime.CompilerServices.CallConvCdecl)])]
    private static nint CreateMesh(byte* vertices, uint vertexCount, ushort* indices, uint indexCount) =>
        Hold(new IndexedMesh(new ReadOnlySpan<byte>(vertices, checked((int)vertexCount * IndexedMesh.VertexStride)).ToArray(),
            new ReadOnlySpan<ushort>(indices, checked((int)indexCount)).ToArray()));

    [UnmanagedCallersOnly(CallConvs = [typeof(System.Runtime.CompilerServices.CallConvCdecl)])]
    private static void Release(nint handle) => GCHandle.FromIntPtr(handle).Free();

    [UnmanagedCallersOnly(CallConvs = [typeof(System.Runtime.CompilerServices.CallConvCdecl)])]
    private static void RecordDraw(nint atlas, nint mesh, uint firstVertex, uint firstIndex, uint count,
        int flags, int blend, float* matrix, uint* colors, uint vertexCount, float near, float scale)
    {
        _batch.Append(new IndexedDraw(Get<IndexedMesh>(mesh), Get<MeshAtlas>(atlas), firstVertex, firstIndex, count,
            *(Matrix4x4*)matrix, (flags & 1) != 0, (flags & 2) != 0, (flags & 4) != 0, blend,
            PaletteNear: near, PaletteScale: scale), new ReadOnlySpan<uint>(colors, checked((int)vertexCount)));
    }

    internal sealed class MissingTrackFile(string path)
        : IOException($"Track unavailable. Missing or empty disc file {path}.");

    public static void TrackPath(IMemory memory, uint address)
    {
        if (!Bridge.Value) return;
        Span<byte> path = stackalloc byte[96];
        int size = 0;
        for (; size < path.Length; size++)
        {
            byte next = memory.ReadU8(address + (uint)size);
            if (next == 0) break;
            path[size] = next;
        }
        var name = Encoding.ASCII.GetString(path[..size]);
        if (!name.EndsWith(".grp", StringComparison.OrdinalIgnoreCase)) return;
        // The guest loader polls for a texture even when the course is
        // absent. Check both files before it starts parsing the group.
        if (Runtime.Cd?.Fs is { } fs)
        {
            void Require(string file)
            {
                if (!fs.Locate(file, out _, out var size) || size == 0)
                    throw new MissingTrackFile(file);
            }
            Require(name);
            Require(name[..^4] + "0.psh");
        }
        _track = name;
    }

    public static void EndRace()
    {
        BeginFrame();
        Driving.ClearViews();
        _tracedCarEffectWithoutGroup = false;
        _track = _loadedTrack = null;
        if (Bridge.Value) ResetScene();
    }

    private static readonly SceneProbe[] FlareSamples = [new(), new()];

    public static void SampleFlare(CpuContext cpu, IMemory memory)
    {
        if (Display.RaceActive && cpu.S1 < FlareSamples.Length &&
            FlareSamples[cpu.S1].Queue(memory, cpu.A0, cpu.A1))
            cpu.V0 = 0;
        else Game.StoreImage_nfs4(cpu, memory);
    }

    public static void BeginFrame()
    {
        Driving.BeginViewFrame();
        // Apply in player order before any code reads the next flare cache.
        foreach (var probe in FlareSamples) probe.Complete();
        _building = null;
        foreach (var view in Views)
        {
            view.Finish();
            view.Pending = false;
        }
    }

    public static void BuildWorld(CpuContext cpu, IMemory memory)
    {
        _building = Prepare(cpu, memory) ?? throw new InvalidOperationException(
            $"Could not prepare the native race view {memory.ReadU32(cpu.A0)} for {_track ?? "the current track"}.");
        Game.BuildDesktopWorldEffects(cpu, memory);
        _building.Schedule();
    }

    private static SceneView Prepare(CpuContext cpu, IMemory memory)
    {
        if (!Bridge.Value || _track == null || !Display.RaceActive ||
            GpuHle.Backend is not { SupportsIndexedScenes: true } ||
            Runtime.Gpu is not { } gpu || memory is not PSMemory ps) return null;

        uint view = cpu.A0;
        uint id = memory.ReadU32(view);
        var ready = id == memory.ReadU32(cpu.GP + 0xe74) ? Views[0] :
                    id == memory.ReadU32(cpu.GP + 0xe78) ? Views[1] : null;
        if (ready == null) return null;
        ready.Finish();
        ready.Pending = false;

        if (_loadedTrack != _track)
        {
            fixed (byte* ram = ps.Ram)
            fixed (ushort* vram = gpu.Vram)
                if (Load(ram, (uint)ps.Ram.Length, vram, _track,
                    memory.ReadU32(cpu.GP + 0xf94), memory.ReadU32(cpu.GP + 0xf90)) == 0) return null;
            _loadedTrack = _track;
            ++_generation;
        }
        ready.Id = id;
        ready.Split = memory.ReadU32(0x8011486c) > 1;
        return ready;
    }

    public static void SelectWorldChunks(CpuContext cpu, IMemory memory)
    {
        var ps = (PSMemory)memory;
        uint* chunks = stackalloc uint[1025];
        int* fog = stackalloc int[] { (int)Gte.ReadControl(21), (int)Gte.ReadControl(22), (int)Gte.ReadControl(23),
            (short)Gte.ReadControl(27), (int)Gte.ReadControl(28), (short)Gte.ReadControl(30) };
        fixed (byte* ram = ps.Ram)
            if (View(ram, (uint)ps.Ram.Length, cpu.A0, memory.ReadU32(cpu.GP + 0x248),
                Gte.ReadControl(26) & 65535, (int)Gte.ReadControl(24) / 65536f,
                (int)Gte.ReadControl(25) / 65536f, chunks, _building.Slot, fog,
                Graphics.DrawDistance, Graphics.FogDistance) == 0)
                throw new InvalidOperationException($"Could not select native race geometry for {_track}.");

        // Snapshot the same view as read_track_view, including the Y flip.
        uint address = cpu.A0;
        int Read(uint offset) => (int)memory.ReadU32(address + offset);
        float Axis(uint i) => Read(0x44 + 4 * i) / 65536f;
        float lens = Gte.ReadControl(26) & 65535;
        _building.Camera = new SceneCamera(Read(8), Read(12), Read(16),
            new Matrix4x4(Axis(0), -Axis(1), Axis(2), 0, Axis(3), -Axis(4), Axis(5), 0,
                          Axis(6), -Axis(7), Axis(8), 0, 0, 0, 0, 1),
            new Vector4(lens / 160, -lens / 120, (int)Gte.ReadControl(24) / 65536f / 160 - 1,
                        1 - (int)Gte.ReadControl(25) / 65536f / 120), _generation);
        uint count = chunks[0];
        for (uint i = 0; i < count; i++) memory.WriteU32(0x801102b0 + 4 * i, chunks[i + 1]);
        cpu.V0 = count;
    }

    public static void SelectRivalModel(CpuContext cpu, IMemory memory)
    {
        uint car = cpu.S4;
        if (cpu.S5 >= 28 || memory.ReadU32(cpu.GP + 0xdcc) != 0 ||
            (memory.ReadU32(car + 0x260) & 4) != 0 || !Graphics.MaxRivals) return;
        // Only the player's H archive includes the detailed wheels and cabin.
        memory.WriteU8(car + 0x8b2, 0);
        memory.WriteU16(car + 0x8c0, 1);
    }

    public static void SelectRivalDetail(uint car, IMemory memory)
    {
        if (memory.ReadU16(car + 0x8c2) is > 0 and <= 3 && memory.ReadU16(car + 0x8bc) < 28 &&
            memory.ReadU8(car + 0x8b2) == 0 && (memory.ReadU32(car + 0x260) & 4) == 0 &&
            Graphics.MaxRivals) memory.WriteU16(car + 0x8c2, 0);
    }

    public static void BuildHorizon(CpuContext cpu, IMemory memory)
    {
        NativeEffects.BeginSkyLights();
        BuildingHorizon = true;
        try { Game.Hrz_BuildHorizon__FP13DRender_tView(cpu, memory); }
        finally { BuildingHorizon = false; }
    }

    public static bool SubmitObject(CpuContext cpu, IMemory memory, bool transformed)
    {
        if (_building == null) return false;
        uint definition = transformed ? cpu.A3 : cpu.A2;
        uint position = transformed ? memory.ReadU32(cpu.SP + 0x10) : cpu.A3;
        int light = transformed ? (short)memory.ReadU16(cpu.SP + 0x18) : -1;
        // A sign's animated pose can live on the game's temporary stack. Copy
        // both translation and the scaled local axes before that stack unwinds.
        var pose = _building.ReserveObject(definition, light);
        for (int i = 0; i < 3; i++) pose[i] = (int)memory.ReadU32(position + 4u*(uint)i);
        for (int i = 0; i < 9; i++)
            pose[i + 3] = transformed ? (int)memory.ReadU32(cpu.A2 + 4u*(uint)i) : (i % 4 == 0 ? 65536 : 0);
        cpu.V0 = memory.ReadU8(definition + 3);
        return true;
    }

    public static bool BuildingHorizon { get; private set; }
    internal static byte LightView => _building == null ? (byte)0 : (byte)(_building.Slot + 1);

    public static bool CapturingCarEffects { get; private set; }

    public static void BuildCarEffects(CpuContext cpu, IMemory memory)
    {
        CapturingCarEffects = true;
        firstPart = true;
        NativePreview.ResetMaterialState(true);
        try { Game.BuildDesktopCarEffects(cpu, memory); }
        finally { CapturingCarEffects = false; }
    }

    public static void QueueCarEffectWithoutGroup(IMemory memory, in NativeDraw draw)
    {
        // A visible car can belong to a group whose leading car was culled in this view.
        if (_building == null) throw new InvalidOperationException("Car effect has no active race view.");
        uint faceDepth = (Gte.Read(17) + Gte.Read(18) + Gte.Read(19)) / 24;
        uint lastWorldLayer = memory.ReadU32(0x8013ea98) - 3;
        LibGpu.QueueNativePassDraw(_building.Id, Math.Min(faceDepth, lastWorldLayer), draw);
        if (!_tracedCarEffectWithoutGroup)
        {
            _tracedCarEffectWithoutGroup = true;
            Trace($"Native car effect submitted directly in view {_building.Id} without a car subpass");
        }
    }

    public static void BuildCars(CpuContext cpu, IMemory memory)
    {
        if (_building == null) throw new InvalidOperationException("Cars have no active race view.");
        Game.BuildDesktopCars(cpu, memory);
        _building.Pending = true;
        _building = null;
    }

    public static bool DrawView(IMemory memory, uint view)
    {
        if (memory is not PSMemory ps || Runtime.Gpu is not { } gpu) return false;
        SceneView ready = null;
        foreach (var candidate in Views)
            if (candidate.Pending && view == candidate.Id)
            {
                ready = candidate;
                break;
            }
        if (ready == null) return false;
        ready.Pending = false;
        ready.Finish();
        _batch = IndexedScene.Rent();
        fixed (byte* ram = ps.Ram)
        fixed (ushort* vram = gpu.Vram)
            Draw(ram, (uint)ps.Ram.Length, vram, (int)view, ready.Slot);
        var scene = _batch;
        _batch = null;
        scene.ViewId = ready.Slot;
        scene.Camera = ready.Camera;
        scene.ClipToView = ready.Split;
        scene.ReverseWinding = memory.ReadU32(0x801144d0) != 0;
        return LibGpu.SubmitScenePass(view, scene);
    }
}
