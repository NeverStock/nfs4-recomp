using RecompOne.Runtime.Memory;
using Nfs4Port;

if (UpdateInstaller.RunHelper(args)) return;
RecompOne.Runtime.Host.Window.Localization.EnglishOnly = true;
LaunchOptions options;
try
{
    options = LaunchOptions.Parse(args);
}
catch (ArgumentException error)
{
    Console.Error.WriteLine(error.Message);
    Console.Error.WriteLine("Usage: nfs4 [--lan host|host@IPv4|join|IPv4] [disc.cue|disc.chd]");
    Environment.ExitCode = 2;
    return;
}

if (OperatingSystem.IsMacOS())
{
    // Finder starts apps outside their bundle. Keep saves and edits writable
    // even when the bundle is signed or installed on a read-only volume.
    if (options.DiscPath != null) options = options with { DiscPath = Path.GetFullPath(options.DiscPath) };
    var home = Environment.GetEnvironmentVariable("NFS4_DATA_DIR");
    if (string.IsNullOrWhiteSpace(home))
        home = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile),
            "Library", "Application Support", "NFS4 High Stakes");
    Directory.CreateDirectory(home);
    Directory.SetCurrentDirectory(home);
    // GLFW otherwise chdirs into Contents/Resources on first Cocoa initialization.
    Silk.NET.GLFW.Glfw.GetApi().InitHint(Silk.NET.GLFW.InitHint.CocoaChdirResources, false);
    foreach (var folder in new[] { "mods", "packs" })
    {
        string source = Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "Resources", folder));
        if (!Directory.Exists(source) || Directory.Exists(folder)) continue;
        foreach (var file in Directory.EnumerateFiles(source, "*", SearchOption.AllDirectories))
        {
            string dest = Path.Combine(folder, Path.GetRelativePath(source, file));
            Directory.CreateDirectory(Path.GetDirectoryName(dest)!);
            File.Copy(file, dest, overwrite: false);
        }
    }
}

if (Environment.GetEnvironmentVariable("NFS4_TRACE") == "1")
{
    RecompOne.Runtime.Log.CdOn = true;
    RecompOne.Runtime.Log.SdkOn = true;
}

var input = Environment.GetEnvironmentVariable("NFS4_INPUT");
Lan.Configure(options.Network);
RendererStartup.Configure();
DesktopWarmup.Start();
if (!string.IsNullOrEmpty(input)) ScriptedInput.Start(input);

RecompOne.Runtime.Hle.Display.AdaptiveCamera = Environment.GetEnvironmentVariable("NFS4_WIDE") != "0";
RecompOne.Runtime.Hle.Display.SeparateFrontEnd = true;
// The race and the 512-wide loading screen reuse the same VRAM origin.
RecompOne.Runtime.Hle.Display.RacePageSize = (320, 240);

RecompOne.Runtime.Runtime.Defaults(view =>
{
    view.Default(RecompOne.Runtime.Pgxp.Pgxp.KeyEnable, true);
    view.Default(RecompOne.Runtime.Pgxp.Pgxp.KeyCpu, true);
    view.Default(RecompOne.Runtime.Pgxp.Pgxp.KeyMemory, true);
    view.Default(RecompOne.Runtime.Pgxp.Pgxp.KeyVertexCache, true);
    view.Default(RecompOne.Runtime.Pgxp.Pgxp.KeyCacheW, true);
    view.Default(RecompOne.Runtime.Pgxp.Pgxp.KeyTextureCorrection, true);
});

RecompOne.Runtime.Config.KeyBindings.Default = () => new()
{
    Cross = "W, Enter", Square = "S", Circle = "Space", Triangle = "C, Backspace",
    L1 = "Q", R1 = "E", L2 = "Z", R2 = "X", L3 = "F", R3 = "G",
    Start = "Escape", Select = "ShiftRight",
    Up = "Up", Down = "Down", Left = "A, Left", Right = "D, Right"
};

RecompOne.Runtime.Config.ConfigManager.Load();
Nfs4Port.HighStakesSettings.Load();
GraphicsMenu.Register();
GameUpdates.Register();
var game = RecompOne.Runtime.Config.ConfigManager.Game;

if (OperatingSystem.IsMacOS() && options.DiscPath != null)
{
    if (!File.Exists(options.DiscPath))
    {
        Console.Error.WriteLine($"Disc not found: {options.DiscPath}");
        Environment.ExitCode = 2;
        return;
    }
    game.CdPath = options.DiscPath;
    RecompOne.Runtime.Config.ConfigManager.SaveGame();
}

if (string.IsNullOrWhiteSpace(game.CdPath) || !File.Exists(game.CdPath))
{
    var disc = FindDisc(Path.Combine(AppContext.BaseDirectory, "disc"));
    if (OperatingSystem.IsMacOS()) disc ??= FindDisc(Path.GetFullPath("disc"));
    if (disc != null)
    {
        game.CdPath = disc;
        RecompOne.Runtime.Config.ConfigManager.SaveGame();
    }
}

using (var icon = System.Reflection.Assembly.GetExecutingAssembly().GetManifestResourceStream("icon.ico"))
{
    if (icon != null)
    {
        using var bytes = new MemoryStream();
        icon.CopyTo(bytes);
        RecompOne.Runtime.Runtime.SetIcon(bytes.ToArray());
    }
}

var m = new PSMemory();
// The title selects both video wall backgrounds before calling srand.
// Match the initial A0:2F word at 0x9010 in the NTSC disc reference.
// Keep the runtime default for other titles and preserve later game seeds.
const uint InitialRandomWord = 0x24040001u;
RecompOne.Runtime.Bios.BiosA.Dispatch(new RecompOne.Runtime.Context.CpuContext { A0 = InitialRandomWord }, m, 0x30);
bool trackRejected = false;
RecompOne.Runtime.Runtime.Run(() =>
{
    try
    {
        Recompiled.Entry.Run(m, options.DiscPath, "Need for Speed 4: High Stakes");
    }
    catch (DesktopRace.MissingTrackFile error)
    {
        Console.Error.WriteLine(error.Message);
        trackRejected = true;
    }
});
if (trackRejected)
{
    // The window and audio backend belong to the main thread.
    RecompOne.Runtime.Runtime.Shutdown();
    Environment.ExitCode = 2;
}

static string FindDisc(string dir)
{
    if (!Directory.Exists(dir)) return null;
    foreach (var pattern in new[] { "*.chd", "*.cue" })
    {
        var found = Directory.GetFiles(dir, pattern);
        if (found.Length > 0) return found.Length == 1 ? found[0] : null;
    }

    return null;
}

static class ScriptedInput
{
    private static readonly Dictionary<string, int> Bits = new()
    {
        ["select"] = 0, ["l3"] = 1, ["r3"] = 2, ["start"] = 3, ["up"] = 4, ["right"] = 5, ["down"] = 6, ["left"] = 7,
        ["l2"] = 8, ["r2"] = 9, ["l1"] = 10, ["r1"] = 11, ["triangle"] = 12, ["circle"] = 13, ["cross"] = 14, ["square"] = 15,
    };

    public static void Start(string script)
    {
        var steps = script.Split(',', StringSplitOptions.RemoveEmptyEntries).Select(s =>
        {
            var p = s.Split(':');
            var mask = p[1].Split('+').Aggregate(0, (acc, b) => acc | 1 << Bits[b.Trim().ToLowerInvariant()]);
            return (At: double.Parse(p[0], System.Globalization.CultureInfo.InvariantCulture), Mask: (ushort)mask,
                HoldMs: p.Length > 2 ? int.Parse(p[2]) : 150);
        }).OrderBy(s => s.At).ToList();

        new Thread(() =>
        {
            var clock = System.Diagnostics.Stopwatch.StartNew();
            foreach (var step in steps)
            {
                while (clock.Elapsed.TotalSeconds < step.At) Thread.Sleep(5);
                Console.WriteLine($"[input] t={step.At}s mask=0x{step.Mask:X4} hold={step.HoldMs}ms");
                // the window thread rewrites the pad state every frame and keeps forced buttons held
                RecompOne.Runtime.Hardware.Controller.Forced |= step.Mask;
                RecompOne.Runtime.Hardware.Controller.State = (ushort)(RecompOne.Runtime.Hardware.Controller.State & ~step.Mask);
                Thread.Sleep(step.HoldMs);
                RecompOne.Runtime.Hardware.Controller.Forced &= (ushort)~step.Mask;
            }
        }) { IsBackground = true, Name = "scripted-input" }.Start();
    }
}
