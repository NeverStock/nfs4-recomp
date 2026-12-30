# Run against the managed assemblies produced by the Windows release build.
[CmdletBinding()]
param([string]$Configuration = 'Release')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$out = Join-Path $root "bin/$Configuration/net10.0/win-x64"
$net = Join-Path $root 'build/.tools/dotnet'
$cli = Join-Path $net 'dotnet.exe'
if (!(Test-Path -LiteralPath $cli)) {
    $cli = (Get-Command dotnet.exe -CommandType Application).Source
    $net = Split-Path -Parent $cli
}
$compiler = Get-ChildItem "$net/sdk/10.*/Roslyn/bincore/csc.dll" | Sort-Object FullName -Descending |
    Select-Object -First 1 -ExpandProperty FullName
$refs = Get-ChildItem "$net/packs/Microsoft.NETCore.App.Ref/10.*/ref/net10.0" -Directory |
    Sort-Object FullName -Descending | Select-Object -First 1
if (!$compiler -or !$refs -or !(Test-Path "$out/nfs4.dll")) {
    throw 'Build the win-x64 project using the .NET 10 SDK first.'
}
$lib = Get-ChildItem -LiteralPath $refs.FullName -Filter '*.dll' | ForEach-Object { "-r:$($_.FullName)" }
$source = Join-Path $root 'build/pc-runtime-checks.cs'
@'
using System;
using System.Threading;
using System.Threading.Tasks;
using RecompOne.Runtime.Context;
using RecompOne.Runtime.Host;
using RecompOne.Runtime.Memory;
using Game=Recompiled.nfs4_nfs4;
internal static class Check
{
    // The 4-player pursuit has eight cars sharing a six-row scoreboard.
    // Row seven aliases the text resource names needed by the next menu.
    static void CheckPursuitRanking()
    {
        const uint table = 0x8011f398, names = table + 6*16, car = 0x80160000;
        var mem = new PSMemory();
        var c = new CpuContext { GP=0x8013d83c, SP=0x801fc000 };
        mem.WriteU32(0x8011f368, 2000);
        mem.WriteU32(0x8013dabc, 1086);
        mem.WriteU32(0x801144a8, 2);
        for (uint n=4; n<=9; n++)
        {
            mem.WriteU32(0x8013daec, n);
            for (uint j=0; j<12; j++) mem.WriteU32(names+4*j, 0x80056da4+j);
            Game.Stats_ClearPosition__Fv(c,mem);
            for (uint j=0; j<n; j++)
            {
                c.A0 = car+0x1000*j;
                mem.WriteU32(c.A0+0x254, j);
                mem.WriteU16(c.A0+8, (ushort)(20+j));
                Game.Stats_TrackStats__FP8Car_tObj(c,mem);
            }
            if (mem.ReadU32(table)!=n-1) throw new Exception("Pursuit leader missing");
            for (uint j=0; j<12; j++)
                if (mem.ReadU32(names+4*j)!=0x80056da4+j)
                    throw new Exception("Pursuit standings overwrote the language table");
            Game.Stats_GetNumOpponents__Fv(c,mem);
            if (c.V0!=Math.Min(n,6u)) throw new Exception("Pursuit table size");
        }
        Console.WriteLine("Pursuit standings and menu text boundaries passed");
    }

    static void CheckRivalModels()
    {
        var scene=typeof(Game).Assembly.GetType("Nfs4Port.DesktopRace",true);
        var model=scene.GetMethod("SelectRivalModel");
        var detail=scene.GetMethod("SelectRivalDetail");
        var texture=typeof(Game).Assembly.GetType("Nfs4Port.CarMaterials",true).GetMethod("LoadRaceTexture");
        var m=new PSMemory();
        const uint player=0x80180000, car=0x80181000, table=0x80160000;
        var c=new CpuContext { GP=0x8013d83c, S4=car, A1=car, A2=0x19 };
        var config=RecompOne.Runtime.Config.ConfigManager.View;
        foreach (bool max in new[]{false,true})
        foreach (var (id,flags) in new (uint,uint)[]{(0,0x105),(8,0x10b),(22,0x22),(24,0x22),
                                                    (25,0x22),(26,0x22),(27,0x22),(28,0x22),(30,0x12)})
        {
            config.SetBool("MaxRivals",max);
            c.S5=id;
            m.WriteU32(car+0x260,flags);
            m.WriteU16(car+0x8bc,(ushort)id);
            m.WriteU16(car+0x8c0,0);
            m.WriteU8(car+0x8b2,1);
            model.Invoke(null,new object[]{c,m});
            bool high=max&&id<28&&(flags&4)==0;
            if(m.ReadU16(car+0x8c0)!=(high?1:0)||m.ReadU8(car+0x8b2)!=(high?0:1))
                throw new Exception($"Wrong race archive for car {id}, Max={max}");
            foreach(ushort lod in new ushort[]{0,1,2,3,65535})
            {
                m.WriteU16(car+0x8c2,lod);
                detail.Invoke(null,new object[]{car,m});
                if(m.ReadU16(car+0x8c2)!=(high&&lod<4?0:lod))
                    throw new Exception("Wrong vehicle detail or invisible car made visible");
            }
        }
        m.WriteU32(0x80110ca0,player);
        m.WriteU32(0x80110ca4,car);
        m.WriteU16(player+0x8c0,1);
        m.WriteU16(car+0x8c0,1);
        m.WriteU16(car+0x8bc,25);
        m.WriteU32(car+0x260,0x22);
        m.WriteU32(c.GP+0x11c8,table);
        m.WriteU32(player+0x8c8,0x12345678);
        m.WriteU32(car+0x844,51);
        for(uint i=0;i<2*51*16;i+=4)m.WriteU32(table+i,i+1);
        texture.Invoke(null,new object[]{c,m});
        for(uint i=0;i<51*16;i+=4)
        {
            uint slot=i/16;
            uint expected=i+1+(slot==21||slot>=43?0u:51*16u);
            if(m.ReadU32(table+51*16+i)!=expected)throw new Exception($"Wrong patrol material {slot}");
        }
        if(m.ReadU32(car+0x8c8)!=0x12345678)throw new Exception("Cockpit texture origin");
        config.SetBool("MaxRivals",false);
        Console.WriteLine("Racers, patrol cars, traffic, visibility and shared interior materials passed");
    }

    static void CheckNativeLaunch()
    {
        var options = typeof(Game).Assembly.GetType("Nfs4Port.LaunchOptions", true);
        var parse = options.GetMethod("Parse");
        object Parse(params string[] args) => parse.Invoke(null, new object[] { args });
        foreach (var args in new[] { new[] {"--renderer", "ps1"}, new[] {"--renderer=PS1"} })
        {
            try { Parse(args); }
            catch (System.Reflection.TargetInvocationException ex) when (ex.InnerException is ArgumentException)
            { continue; }
            throw new Exception("Accepted obsolete renderer argument");
        }
        var direct = Parse("--lan", "join", "disc.cue");
        if (!direct.Equals(Parse("--renderer", "native", "--lan", "join", "disc.cue")) ||
            !direct.Equals(Parse("--lan", "join", "--renderer=native", "disc.cue")))
            throw new Exception("Native launch changed LAN or disc arguments");
        Console.WriteLine("Native launch and obsolete renderer rejection passed");
    }

    // Test internal frame history without exporting runtime internals to mods.
    static void CheckParts()
    {
        var assembly = typeof(PSMemory).Assembly;
        Type RuntimeType(string name) => assembly.GetType("RecompOne.Runtime.Interp." + name, true);
        Type frame = RuntimeType("FrameGraph"), record = RuntimeType("TransformRecord");
        Type interp = RuntimeType("TransformInterp");
        object previous = Activator.CreateInstance(frame), current = Activator.CreateInstance(frame);
        System.Collections.IList Groups(object f) =>
            (System.Collections.IList)frame.GetField("Transforms").GetValue(f);
        void Part(object target, byte slot, int x, int sign, int center = 160, uint owner = 17)
        {
            object t = Activator.CreateInstance(record);
            void Set(string name, object value) => record.GetField(name).SetValue(t, value);
            Set("ModelPart", slot); Set("DepthOwner", owner); Set("Tris", slot==1 ? 80 : 8);
            Set("R0", (short)4096); Set("R4", (short)(sign*4096)); Set("R8", (short)(sign*4096));
            Set("TX", x); Set("TZ", 1000); Set("OFX", center<<16); Set("H", 200);
            Set("Pages", 1u); Set("Match", -1); Groups(target).Add(t);
        }
        // Same page, swapped submission order and a half turn in one tick.
        Part(previous,1,0,1); Part(previous,2,-100,1); Part(previous,3,100,-1);
        Part(previous,3,100,1,80); Part(previous,3,100,1,160,18);
        Part(current,3,110,1); Part(current,1,10,1); Part(current,2,-90,-1);
        Part(current,4,125,1); Part(current,2,5,1,80,19);
        var engine = Activator.CreateInstance(interp);
        interp.GetMethod("Match").Invoke(engine,new[]{current,previous});
        interp.GetMethod("Build").Invoke(engine,new object[]{current,previous,.5f});
        var matches = new[]{2,0,1,-1,-1};
        for(int i=0;i<matches.Length;i++){
            if((int)record.GetField("Match").GetValue(Groups(current)[i])!=matches[i])
                throw new Exception("Incorrect car part or camera correspondence");
            if((bool)interp.GetMethod("Ready").Invoke(engine,new object[]{i+1})!=(i!=4))
                throw new Exception("Incorrect car body fallback");
        }
        Console.WriteLine("Spinning wheels, part order, new parts and separate owners/views passed");
    }
    static void Main()
    {
        CheckNativeLaunch();
        CheckRivalModels();
        CheckPursuitRanking();
        CheckParts();
        var mem=new PSMemory();
        const uint data=0x80050004,header=0x8004ff00,slot=0x80030000;
        var c=new CpuContext{SP=0x801fe000,A0=data,RA=0x80020204};
        mem.WriteU32(data-4,0xf110f140);
        void Rejected(string reason) {
            c.A0=data;
            c.V0=0x12345678;
            Game.iSNDstreamreleasecallback_Orig(c,mem);
            if(c.SP!=0x801fe000||c.RA!=0x80020204||c.V0!=0x12345678)throw new Exception(reason);
            Console.WriteLine("Rejected: "+reason);
        }
        Rejected("stale link F110F140");
        mem.WriteU32(data-4,header);
        mem.WriteU32(header,0);
        Rejected("empty slot");
        mem.WriteU32(0x8013fdbc,slot);
        mem.WriteU32(header,0xfffffffe);
        Rejected("released twice");
        mem.WriteU32(header,1);
        Rejected("bad slot");
        mem.WriteU32(header,0);
        c.A0=data;
        // Let the game's handle validator reject a dummy stream. The callback
        // must reach it for a valid channel instead of bailing at the guard.
        c.V0=0x12345678;
        Game.iSNDstreamreleasecallback_Orig(c,mem);
        if(c.V0==0x12345678 || c.SP!=0x801fe000)throw new Exception("Live link omitted");
        Console.WriteLine("Live link reached STREAM_release");
        GpuJobs.Claim();
        int done=0,failed=0,executed=0;
        var start=Environment.TickCount64;
        const int jobs=15000;
        var all=Task.Run(()=>Parallel.For(0,8,index=>{
            for(int j=0;j<jobs;j++){
                bool inject=j%503==0;
                int x=-1;
                try{
                    GpuJobs.Run(()=>{
                        if(!GpuJobs.IsOwner)throw new Exception("Wrong thread");
                        executed++; x=j;
                        if(inject)throw new ArithmeticException("test");
                    });
                    if(inject)throw new Exception("Exception dropped");
                }catch(InvalidOperationException e) when(e.InnerException is ArithmeticException && inject){
                    Interlocked.Increment(ref failed);
                }
                if(x!=j)throw new Exception("Early return");
                Interlocked.Increment(ref done);
            }
        }));
        while(!all.IsCompleted) {
            GpuJobs.Drain();
            if(Environment.TickCount64-start>60000)throw new TimeoutException();
            Thread.Yield();
        }
        all.GetAwaiter().GetResult();
        if(done!=8*jobs||executed!=done||failed!=8*((jobs+502)/503))throw new Exception("Missing GPU completions");
        Console.WriteLine($"GPU jobs: {done} completed, {failed} injected errors delivered");
    }
}
'@ | Set-Content -LiteralPath $source -Encoding UTF8
& $cli $compiler -nologo "-out:$out/pc-runtime-checks.dll" "-r:$out/nfs4.dll" "-r:$out/RecompOne.Runtime.dll" $lib $source
if ($LASTEXITCODE -ne 0) { throw 'Cannot compile runtime checks.' }
& $cli exec --runtimeconfig "$out/nfs4.runtimeconfig.json" --depsfile "$out/nfs4.deps.json" "$out/pc-runtime-checks.dll"
if ($LASTEXITCODE -ne 0) { throw 'Runtime checks failed.' }

# Compile the reference blocks directly from the generated slow path. This
# also checks that the patches survived regeneration by the recompiler.
$generated = Get-Content -LiteralPath (Join-Path $root 'generated/nfs4.cs') -Raw
function Get-ReferenceKernel([string]$name) {
    $pattern = "DesktopVehicles\." + $name + "\(c, mem\)\) goto Desktop" + $name + "Done;\s+#else\s+#endif\s+(.*?)#if NFS4_DESKTOP_RENDERER\s+Desktop" + $name + "Done:"
    $match = [regex]::Match($generated, $pattern, 'Singleline')
    if (!$match.Success) { throw "Cannot locate $name kernel" }
    return $match.Groups[1].Value
}
$advance = Get-ReferenceKernel Advance
$local = Get-ReferenceKernel ResolveLocal
@"
using System;
using System.Numerics;
using System.Reflection;
using System.Collections.Generic;
using RecompOne.Runtime.Interp;
using RecompOne.Runtime.Pgxp;
using RecompOne.Runtime.Context;
using RecompOne.Runtime.Memory;
using RecompOne.Runtime.Hle;
using nfs4_nfs4 = Recompiled.nfs4_nfs4;
sealed class Capture : IGpuBackend
{
    public bool Ready => true;
    public bool SupportsIndexedScenes => true;
    public readonly List<uint> Output = new();
    public readonly List<HleRect> Stars = new();
    public readonly List<HleVertex> Lights = new();
    public readonly List<HleVertex> Rays = new();
    public void DrawIndexedScene(IndexedScene scene)
    {
        if(scene.Draws.Length != 1 || scene.VertexLights.Length != 1 ||
           scene.Draws[0].FirstIndex != scene.VertexLights[0]) throw new Exception("Reused scene storage");
        Output.Add(scene.Draws[0].FirstIndex);
    }
    public void SetDrawEnv(in HleDrawEnv env) {}
    public void DrawTri(in HleVertex a,in HleVertex b,in HleVertex c,in PrimFlags f) => Lights.Add(b);
    public void DrawRect(in HleRect r,in PrimFlags f) => Stars.Add(r);
    public void DrawLine(in HleVertex a,in HleVertex b,in PrimFlags f) => Rays.Add(a);
    public void FillRect(int x,int y,int w,int h,ushort color) {}
    public void CopyVram(int sx,int sy,int dx,int dy,int w,int h) {}
    public void WriteVram(int x,int y,int w,int h,ReadOnlySpan<ushort> px) {}
    public void ReadVram(int x,int y,int w,int h,Span<ushort> px) {}
    public int RegisterImage(ReadOnlySpan<byte> rgba,int width,int height) => 0;
    public void Flush() {}
    public void Present(in HleDispEnv disp) {}
}
static class Verify
{
    private delegate double NextSwap(double target, double now, double interval, ref double recovery);
    static void Motion(CpuContext c, PSMemory mem) { IMemory m = mem;
        $advance
        L800A2A40: ;
    }
    static void Basis(CpuContext c, PSMemory mem) { IMemory m = mem;
        $local
    }
    static void Main()
    {
        var type = typeof(nfs4_nfs4).Assembly.GetType("Nfs4Port.DesktopVehicles", true);
        var advance = type.GetMethod("Advance").CreateDelegate<Func<CpuContext,PSMemory,bool>>();
        var basis = type.GetMethod("ResolveLocal").CreateDelegate<Func<CpuContext,PSMemory,bool>>();
        var rng = new Random(47);
        var a = new PSMemory();
        var b = new PSMemory();
        const uint car=0x80054000;
        for(int i=0; i<4096; i++)
        {
            uint Next() => (uint)rng.NextInt64(0x100000000L);
            for(uint n=0x90; n<0x430; n+=4) {
                uint x=Next();
                a.WriteU32(car+n,x); b.WriteU32(car+n,x);
            }
            foreach(var m in new[]{a,b}) {
                m.WriteU8(car+0x91,1);
                m.WriteU32(0x801144dc,(uint)(i&1)*4);
            }
            var ca=new CpuContext{S2=car,S5=car,A0=Next(),A1=Next(),V1=Next(),S0=Next(),S1=Next(),RA=Next(),HI=Next(),LO=Next()};
            var cb=new CpuContext();
            cb.Restore(ca.Snapshot());
            Motion(ca,a);
            if(!advance(cb,b) || !ca.Snapshot().Equals(cb.Snapshot()))throw new Exception("motion registers "+i);
            Basis(ca,a);
            if(!basis(cb,b) || !ca.Snapshot().Equals(cb.Snapshot()))throw new Exception("local registers "+i);
            if(!a.Ram.Slice(0x54000,0x430).SequenceEqual(b.Ram.Slice(0x54000,0x430)))throw new Exception("vehicle memory "+i);
        }
        Console.WriteLine("4096 vehicle states match both original kernels, registers and memory");
        var camera = new SceneCamera(1024,0,0,Matrix4x4.Identity,new Vector4(2,-2,0,0),1);
        var prior = camera with { X = 0 };
        const BindingFlags methods = BindingFlags.Instance | BindingFlags.NonPublic;
        var blend = typeof(SceneCamera).GetMethod("CanBlend",methods);
        var relative = typeof(SceneCamera).GetMethod("Relative",methods);
        var project = typeof(SceneCamera).GetMethod("Reproject",methods);
        if(!(bool)blend.Invoke(camera,new object[]{prior}) ||
            (bool)blend.Invoke(camera,new object[]{prior with { Generation=2 }}) ||
            (bool)blend.Invoke(camera,new object[]{prior with { X=1000000 }}) ||
            (bool)blend.Invoke(camera,new object[]{prior with { Axes=Matrix4x4.CreateRotationY(1) }}))
            throw new Exception("Camera discontinuity");
        // Adjacent 64 Hz views from the wall contact on Durham Road.
        var wallA = new SceneCamera(21440244,225457,24609562,new Matrix4x4(
            -.39823914f,-.047698975f,.8236084f,0, 0,-.8503723f,-.068847656f,0,
            -.5686798f,.03338623f,-.5767822f,0, 0,0,0,1),new Vector4(1.1875f,-1.5833334f,0,0),1);
        var wallB = new SceneCamera(21427742,264401,24497506,new Matrix4x4(
            -.16448975f,-.17803955f,.95072937f,0, 0,-.83462524f,-.2147522f,0,
            -.67793274f,.04319763f,-.23069763f,0, 0,0,0,1),wallA.Lens,1);
        bool Continuous(SceneCamera a, SceneCamera b) => (bool)blend.Invoke(b,new object[]{a});
        if(!Continuous(wallA,wallB) || !Continuous(wallB,wallA) ||
           Continuous(wallA,wallA with { Axes=wallB.Axes }) ||
           Continuous(wallA,wallB with { Z=2*wallA.Z-wallB.Z }) ||
           Continuous(wallA,wallB with { Lens=Vector4.One }) ||
           Continuous(wallA,wallB with { Generation=2 }))
            throw new Exception("Chase camera wall motion or cut guard");
        double heading=Math.Atan2(wallA.Axes.M13,wallA.Axes.M33), peak=0;
        for(int pose=1;pose<=5;pose++) {
            var shift=(Matrix4x4)relative.Invoke(wallB,new object[]{wallA,pose/5f});
            var wallAxes=wallB.Axes*shift;
            double next=Math.Atan2(wallAxes.M13,wallAxes.M33);
            var turn=(heading-next)*180/Math.PI;
            if(!(turn>0 && turn<5) || (pose==5 && shift!=Matrix4x4.Identity))
                throw new Exception("320 Hz camera step at wall");
            heading=next;
            peak=Math.Max(peak,turn);
        }
        Console.WriteLine($"Durham Road wall replay at 320 Hz, five poses, max {peak:F3} degrees, exact endpoint");
        // Real chase poses from the full-grid run, including the much closer
        // wall contact at tick 6985. Apply the actual game-side filter.
        var aimType = typeof(nfs4_nfs4).Assembly.GetType("Nfs4Port.Driving+ChaseAim",true);
        var aim = Activator.CreateInstance(aimType);
        var filter = aimType.GetMethod("Correction", methods);
        Vector2 Correct(Vector2 v, bool hit) => (Vector2)filter.Invoke(aim,new object[]{v,hit});
        SceneCamera Filtered(SceneCamera c) {
            var q = c.Axes;
            float yaw = MathF.Atan2(q.M13,q.M33);
            var off = Correct(new Vector2(yaw, MathF.Atan2(q.M23, MathF.Sqrt(q.M13*q.M13+q.M33*q.M33))), true);
            var rot = Matrix4x4.CreateRotationY(-yaw)*Matrix4x4.CreateRotationX(-off.Y)*Matrix4x4.CreateRotationY(yaw+off.X);
            return c with { Axes=Matrix4x4.Transpose(rot)*q };
        }
        Correct(new(2.0758498f,-.5172129f),true);
        Correct(new(2.0494134f,-.58556f),true);
        var tightA = new SceneCamera(21561175,284391,24478521,new Matrix4x4(
            -.39431763f,-.44958496f,.66470337f,0, 0,-.6713257f,-.61535645f,0,
            -.63768005f,.27799988f,-.411026f,0, 0,0,0,1),wallA.Lens,1);
        var tightB = new SceneCamera(21630854,280117,24491218,new Matrix4x4(
            -.6692047f,-.25912476f,.30529785f,0, 0,-.6016388f,-.7140198f,0,
            -.3179474f,.54541016f,-.6425781f,0, 0,0,0,1),wallA.Lens,1);
        var easedA=Filtered(tightA);
        var easedB=Filtered(tightB);
        if (!Continuous(easedA,easedB) || Continuous(easedA,easedB with {Generation=2}))
            throw new Exception("Durham Road 6985 lost interpolation");
        if(Correct(new(0,0),true)!=Vector2.Zero || Correct(new(.02f,.01f),false)!=Vector2.Zero)
            throw new Exception("Filter carried through a cut or damped normal motion");
        aim = Activator.CreateInstance(aimType);
        Correct(new(2.668979f,-.1211112f),true);
        Correct(new(2.6487499f,-.1347396f),true);
        Vector2 FilterAim(Vector2 pos) => pos + Correct(pos,true);
        var before = FilterAim(new(2.6186031f,-.1596862f));
        var at = FilterAim(new(2.607125f,-.1730474f));
        var after = FilterAim(new(2.61872f,-.1595908f));
        // The camera should keep moving through the turn, not reverse its
        // direction for a single tick or freeze both steps.
        if (Vector2.Dot(at-before, after-at)<=0 || Vector2.Distance(before,after)<.005f)
            throw new Exception("Raceway 3 one-tick aim reversal");
        Console.WriteLine("Durham Road 6985 and Raceway 3 9868 chase motion passed");
        var delta=relative.Invoke(camera,new object[]{prior,.5f});
        var matrix=new Matrix4x4(2,0,0,0,0,-2,0,0,0,0,.99998f,1,0,0,8,10);
        var projected=(Matrix4x4)project.Invoke(camera,new object[]{matrix,delta});
        matrix.M41=1;
        if(!matrix.Equals(projected)) throw new Exception("Camera motion or depth bias");
        Console.WriteLine("Camera interpolation, depth bias and cut guards passed");

        // A skipped frame must replay its writes in order. The next frame and
        // both visible frames must never receive the same storage.
        var sink=new Capture();
        var backend=new InterpBackend(sink);
        var mesh=new IndexedMesh(Array.Empty<byte>(),Array.Empty<ushort>());
        var atlas=new MeshAtlas(1,1);
        // Use the replay path itself, with the lamp preceding the indexed
        // scene, a changing set of visible stars and an alternating VRAM page.
        void CheckLights(){
            var capture = new Capture();
            var renderer = new InterpBackend(capture);
            object Sample(bool next){
                var star=new HleRect { X=next?342.75f:20.25f,Y=30.125f,W=1,H=1 };
                renderer.DrawRect(star,new PrimFlags { LightKey=next?6u:4u });
                renderer.DrawRect(star,new PrimFlags { LightKey=2 });
                var dot=new HleVertex { X=160,Y=120,Depth=640,WorldDepthScale=1,WorldDepthBias=2,Camera=new Vector3(0,0,640) };
                var glow=new PrimFlags { LampView=1 };
                renderer.DrawTri(dot,dot,dot,glow);
                renderer.DrawLine(dot,dot,glow);
                dot.X=next?52:50;dot.R=next?(byte)100:(byte)50;
                renderer.DrawTri(dot,dot,dot,new PrimFlags { LightKey=8 });
                renderer.DrawTri(dot,dot,dot,default);
                var sc=new IndexedScene(new[]{new IndexedDraw(mesh,atlas,0,2,1,Matrix4x4.Identity,false,false,true,-1)},
                                        0,0,false,false,new uint[]{2});
                sc.Camera=next?camera:prior;
                renderer.DrawIndexedScene(sc);
                var graph=typeof(InterpBackend).GetField("_recording",methods).GetValue(renderer);
                if(next){
                    var rects=(System.Collections.IList)graph.GetType().GetField("Rects").GetValue(graph);
                    var item=rects[1];
                    item.GetType().GetField("OffsetX").SetValue(item,320);
                    rects[1]=item;
                }
                renderer.Publish();
                return graph;
            }
            var old=Sample(false);
            var now=Sample(true);
            var replay=typeof(InterpBackend).GetMethod("Replay",methods);
            for(int i=1;i<=5;++i){
                float t=i*.2f;
                capture.Stars.Clear();capture.Lights.Clear();capture.Rays.Clear();
                replay.Invoke(renderer,new object[]{now,old,t});
                float x=160+.5f*(1-t);
                if(capture.Stars.Count!=2 || capture.Stars[0].X!=342.75f ||
                    Math.Abs(capture.Stars[1].X-(340.25f+2.5f*t))>.0001f ||
                    Math.Abs(capture.Lights[0].X-x)>.0001f || capture.Rays[0].X!=capture.Lights[0].X ||
                    capture.Rays[0].Depth!=640 || capture.Lights[0].WorldDepthBias!=2 ||
                    Math.Abs(capture.Lights[1].X-(50+2*t))>.0001f || capture.Lights[1].R!=50+i*10 ||
                    capture.Lights[2].X!=52)
                    throw new Exception("Light replay mismatch at pose "+i);
            }
            Console.WriteLine("Star identity and page offsets, halo depth, rays and five light poses passed");
        }
        CheckLights();
        IndexedScene Publish(uint n) {
            var scene=IndexedScene.Rent();
            scene.Camera=camera;
            scene.Append(new IndexedDraw(mesh,atlas,0,n,1,Matrix4x4.Identity,false,false,true,-1),new uint[]{n});
            backend.DrawIndexedScene(scene);
            backend.Publish();
            return scene;
        }
        var first=Publish(1);
        var second=Publish(2);
        if(!backend.Acquire())throw new Exception("No queued scenes");
        backend.BeginPresent(); backend.Compose(0); backend.EndPresent();
        var third=Publish(3);
        if(ReferenceEquals(first,third) || ReferenceEquals(second,third))
            throw new Exception("Premature retirement");
        if(!backend.Acquire())throw new Exception("Missing next frame");
        backend.BeginPresent(); backend.Compose(0); backend.EndPresent();
        if(string.Join(",",sink.Output)!="1,2,3")throw new Exception("Wrong replay order");
        if(first.Draws.Length!=0 || second.Draws.Length!=1 || third.Draws.Length!=1)
            throw new Exception("Retirement order");
        Console.WriteLine("Queued, skipped, previous and current scene ownership passed");

        var clockType=typeof(InterpBackend).Assembly.GetType("RecompOne.Runtime.Interp.InterpClock",true);
        var clock=Activator.CreateInstance(clockType);
        var step=clockType.GetMethod("Advance").CreateDelegate<Func<int,int,int>>(clock);
        var duePose=clockType.GetMethod("DuePose", BindingFlags.Static|BindingFlags.NonPublic)
            .CreateDelegate<Func<int,int,double,double,int>>();
        const double period320=1000.0/320;
        var align=clockType.GetMethod("AlignFirstPose",BindingFlags.Static|BindingFlags.NonPublic)
            .CreateDelegate<Func<double,double,double,double,double,double>>();
        foreach (double startAge in new[]{1.4,5.5}) {
            double age=startAge;
            for(int i=0;i<150;i++){
                double nudge=align(0,period320,0,age,.2);
                if(Math.Abs(nudge)>period320/32)throw new Exception("Publication noise reached the display");
                age+=nudge;
            }
            if(Math.Abs(age-3.625)>.025 || align(0,period320,2,5.625,.2)!=0)
                throw new Exception("320 Hz phase after camera cut");
        }
        var nextSwap=clockType.GetMethod("NextDeadline",BindingFlags.Static|BindingFlags.NonPublic)
            .CreateDelegate<NextSwap>();
        double deadline=0,debt=0;
        for (int frame=0;frame<48;frame++) {
            double actual=deadline+(frame==2 ? 3.66 : 0);
            deadline=nextSwap(deadline,actual,period320,ref debt);
            if(deadline-actual<period320*.9375-1e-6 || deadline-actual>period320+1e-6)
                throw new Exception("Unbounded short interval after a slow frame");
        }
        if(Math.Abs(deadline-48*period320)>1e-6 || debt!=0 ||
            nextSwap(1,60,period320,ref debt)!=60+period320 || debt!=0)
            throw new Exception("Deadline drift or failure to resync");
        for(int j=0;j<5;j++)
            if(duePose(j,5,j*period320+.35,period320)!=j)
                throw new Exception("An on-time 320 Hz camera sample was dropped");
        if(duePose(1,5,2*period320,period320)!=1 || duePose(3,5,12.9513,period320)!=3 ||
           duePose(2,5,60,period320)!=4 || duePose(1,5,3*period320,period320)!=3 ||
           duePose(1,2,20,1000.0/120)!=1 || duePose(1,5,60,0)!=1)
            throw new Exception("Late camera sample recovery");
        Console.WriteLine("320 Hz sample order, late recovery and 120 Hz endpoint passed");
        foreach(var rate in new[]{50,60,120,144,165,240,320}) {
            int displayed=0;
            for(int i=0;i<640;i++) displayed+=step(64,rate);
            if(displayed!=10*rate) throw new Exception("Cadence "+rate);
        }
        Console.WriteLine("64 Hz simulation to 50/60/120/144/165/240/320 Hz output counts passed");
        // A uniform pan exposes alternating long and short steps even at a
        // perfectly regular swap interval. Use the real cadence and a view
        // with the track's unequal column lengths and inverted screen Y.
        var weights=(float[])clockType.GetField("_weights",methods).GetValue(clock);
        Matrix4x4 Pan(float tick,float sign) {
            var stretch=Matrix4x4.CreateScale(.695f+tick*.0001f,sign*.853f,1.008f-tick*.0001f);
            stretch.M21=.001f;
            stretch.M32=.0003f;
            return Matrix4x4.CreateRotationY(2.9f+.012f*tick)*Matrix4x4.CreateRotationX(.08f)*stretch;
        }
        foreach(float sign in new[]{-1f,1f})
        foreach(int rate in new[]{50,60,120,144,165,240,320}) {
            int displayed=0;
            for(int i=1;i<=64;i++) {
                var oldView=prior with { X=-107000000, Axes=Pan(i-1,sign) };
                var view=oldView with { X=oldView.X+32768, Axes=Pan(i,sign) };
                if(!(bool)blend.Invoke(view,new object[]{oldView})) throw new Exception("Unexpected cut");
                int count=step(64,rate);
                for(int part=0;part<count;part++) {
                    float t=weights[part], exact=(++displayed*64f)/rate;
                    var change=(Matrix4x4)relative.Invoke(view,new object[]{oldView,t});
                    var actual=view.Axes*change;
                    var expected=Pan(exact,sign);
                    for(int row=0;row<3;row++)
                    for(int col=0;col<3;col++)
                        if(!(MathF.Abs(actual[row,col]-expected[row,col])<.000004f))
                            throw new Exception("Camera basis drift at "+rate+" Hz, sample "+displayed);
                    var shift=Vector3.TransformNormal(new Vector3((i-exact)*32f,0,0),expected);
                    if(!(Vector3.Distance(shift,change.Translation)<.0002f))
                        throw new Exception("Camera translation drift at "+rate+" Hz");
                }
            }
        }
        Console.WriteLine("Uniform camera pans with asymmetric scale, shear and both axis signs passed");
        var recover=clockType.GetMethod("RecoverLateSkip", methods).CreateDelegate<Func<double,bool>>(clock);
        if(step(64,60)!=0 || recover(22) || !recover(14) || step(64,60)!=0 ||
            recover(22) || step(64,60)!=1 || step(64,120)!=1 || recover(2))
            throw new Exception("Late source recovery changed nominal cadence");
        // At 60 Hz a source with 14 ms of lead cannot be dropped safely.
        // A queued tick may look equally late on acquisition but still have
        // 22 ms at publication. Constant stalls must not disable drops forever.
        var clearClock=clockType.GetMethod("Reset").CreateDelegate<Action>(clock);
        var firstBudget=clockType.GetMethod("FirstBudget",BindingFlags.NonPublic|BindingFlags.Static)
            .CreateDelegate<Func<double,double,double,double>>();
        double interval=1000d/60;
        if(firstBudget(interval,20.66,6.74)!=0 || firstBudget(interval,17.03,5.43)!=0 ||
           firstBudget(interval,1,4)!=4 || Math.Abs(firstBudget(interval,12,8)-(interval-12))>1e-6)
            throw new Exception("Double delay on entry to race");
        clearClock();
        if(step(64,60)!=0 || !recover(firstBudget(interval,1.98,double.PositiveInfinity)))
            throw new Exception("Skipped first timely scene after an unpaced frame");
        Console.WriteLine("Transition from unpaced intro to race passed");
        foreach(int rate in new[]{50,60}) {
            clearClock();
            int deferrals=0;
            while(step(64,rate)==0 && recover(14)) {
                if(++deferrals>8) throw new Exception("Unbounded source deferral");
            }
            if(deferrals==0 || step(64,rate)!=1) throw new Exception("Deferred source not consumed");
            clearClock();
            int delivered=0;
            // The flare visibility wait can leave under 9 ms of lead.
            // Eight deferrals can still leave too little time to skip safely.
            double lead=8.3;
            for(int t=0;t<64*60;t++) {
                int frames=step(64,rate);
                if(frames==0 && recover(lead)) frames=1;
                if(frames==0 && lead<20) throw new Exception("Next source would miss the deadline");
                delivered+=frames;
                lead+=frames*(1000.0/rate)-1000.0/64;
            }
            if(Math.Abs(delivered-60*rate)>1) throw new Exception("Clock drift after recovery");
        }
        Console.WriteLine("Late source recovery, steady rate and bounded deferral passed");
        var originalTags = new PgxpValue[PgxpCpu.RegisterCount];
        var testTags = new PgxpValue[PgxpCpu.RegisterCount];
        var restoredTags = new PgxpValue[PgxpCpu.RegisterCount];
        PgxpCpu.SaveRegisters(originalTags);
        for (int i = 0; i < testTags.Length; ++i)
            testTags[i] = new PgxpValue { Value=(uint)(i * 7), Z=i, Flags=PgxpFlags.ValidAll };
        PgxpCpu.RestoreRegisters(testTags);
        PgxpCpu.SaveRegisters(restoredTags);
        PgxpCpu.RestoreRegisters(originalTags);
        for (int i = 0; i < testTags.Length; ++i)
            if (!testTags[i].Equals(restoredTags[i])) throw new Exception("PGXP register " + i);
        Console.WriteLine("PGXP register preservation for result audio passed");
        PgxpMemory.Init((uint)b.Ram.Length);
        foreach(string flag in new[]{"CpuTracking","MemoryTracking"})
            typeof(Pgxp).GetProperty(flag).SetValue(null,true);
        PgxpMemory.Store(car+0xac,new PgxpValue { Flags=PgxpFlags.ValidAll },0);
        if(PgxpMemory.HasProjection(car+0xac,1))throw new Exception("Zero register is a scalar");
        var tag=new PgxpValue { Flags=PgxpFlags.ValidAll, Transform=2, Z=1 };
        PgxpMemory.Store(car+0xac,tag,b.ReadU32(car+0xac));
        var tagged=new CpuContext{S2=car,S5=car};
        if(advance(tagged,b) || basis(tagged,b)) throw new Exception("Projected vehicle fallback");
        var contacts = type.GetMethod("Contacts").CreateDelegate<Func<CpuContext,PSMemory,bool>>();
        var axes = type.GetMethod("CollisionAxes").CreateDelegate<Func<CpuContext,PSMemory,bool>>();
        var check = new CpuContext { S4=car, S2=car, S3=car+0x1000, A1=0x80140000, SP=0x801fc000 };
        PgxpMemory.Store(car+0xfc,tag,b.ReadU32(car+0xfc));
        if(contacts(check,b) || axes(check,b))throw new Exception("Projected contact fallback");
        check.S4=check.S2=0x1f801800;
        if(contacts(check,b) || axes(check,b))throw new Exception("Device mapping");
        PgxpMemory.Free();
        Console.WriteLine("PGXP projection fallback passed");
    }
}
"@ | Set-Content -LiteralPath $source -Encoding UTF8
& $cli $compiler -nologo "-out:$out/pc-vehicle-checks.dll" "-r:$out/nfs4.dll" "-r:$out/RecompOne.Runtime.dll" $lib $source
if ($LASTEXITCODE -ne 0) { throw 'Cannot compile runtime checks.' }
& $cli exec --runtimeconfig "$out/nfs4.runtimeconfig.json" --depsfile "$out/nfs4.deps.json" "$out/pc-vehicle-checks.dll"
if ($LASTEXITCODE -ne 0) { throw 'Runtime checks failed.' }

$python = Join-Path $root 'build/.tools/python/python.exe'
if (!(Test-Path -LiteralPath $python)) { $python = (Get-Command python -CommandType Application).Source }
& $python (Join-Path $root 'tools/test_pc_frame_times.py')
if ($LASTEXITCODE -ne 0) { throw 'Frame timing checks failed.' }
& $python (Join-Path $root 'tools/check_pc_simulation.py')
if ($LASTEXITCODE -ne 0) { throw 'Cannot extract simulation references.' }
$source = Join-Path $root 'build/pc-simulation-checks.cs'
& $cli $compiler -nologo "-out:$out/pc-simulation-checks.dll" "-r:$out/nfs4.dll" "-r:$out/RecompOne.Runtime.dll" $lib $source
if ($LASTEXITCODE -ne 0) { throw 'Cannot compile simulation checks.' }
& $cli exec --runtimeconfig "$out/nfs4.runtimeconfig.json" --depsfile "$out/nfs4.deps.json" "$out/pc-simulation-checks.dll"
if ($LASTEXITCODE -ne 0) { throw 'Simulation checks failed.' }
