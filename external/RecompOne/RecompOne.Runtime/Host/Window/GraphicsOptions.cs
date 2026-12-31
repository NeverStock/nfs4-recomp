using RecompOne.Runtime.Config;
using RecompOne.Runtime.Host.Window;
using FrameRate = RecompOne.Runtime.Interp.Interp;

namespace RecompOne.Runtime.Host;

public static partial class HostWindow
{
    /// <summary>Game menu rows. Read and change window state only on the display thread.</summary>
    public static partial class GraphicsOptions
    {
        internal sealed record Row(string Label, string Value, Action<int> Change);
        private static string[] labels = [];
        private static int windowChanged;

        internal static void WindowChanged() => Interlocked.Exchange(ref windowChanged, 1);
        public static bool ConsumeWindowChange() => Interlocked.Exchange(ref windowChanged, 0) != 0;

        // The native scheduler only paces racing views at 50 FPS or above.
        private static readonly int[] rates = FrameRate.Steps.Where(f => f == FrameRate.Native || f >= 50).ToArray();

        internal static T Next<T>(T[] choices, T value, int delta)
        {
            int index = Math.Max(0, Array.IndexOf(choices, value));
            return choices[(index + choices.Length + delta) % choices.Length];
        }

        static partial void AddPlatformSettings(List<Row> rows);

        // Each bit matches a persistent mode ID. Devices can expose any
        // subset, so changing GPUs must not reinterpret the saved index.
        private static readonly string[] upscalers = ["OFF", "FSR 1", "TEMPORAL", "FSR 2", "FSR 3", "FSR 4", "DLSS"];
        private static int upscalerMask;
        internal static int RaceUpscalerMask
        {
            get => Volatile.Read(ref upscalerMask);
            set
            {
                int supported = OperatingSystem.IsMacOS() ? 0 : value & ((1 << upscalers.Length) - 2);
                if (Interlocked.Exchange(ref upscalerMask, supported) != supported) WindowChanged();
            }
        }
        public static int RaceUpscaler
        {
            get
            {
                int mode = ConfigManager.View.GetInt(nameof(RaceUpscaler));
                return (uint)mode < upscalers.Length && (RaceUpscalerMask & (1 << mode)) != 0 ? mode : 0;
            }
        }

        private static readonly int[] aaModes = OperatingSystem.IsMacOS() ? [0, 2, 3] : [0, 1, 2, 3];
        private static readonly string[] aaNames = ["OFF", "FXAA FAST", "FXAA", "FXAA HIGH"];
        private static readonly int[] distances = [75, 100, 125, 150, 200, 300, 400, 0];
        private static readonly int[] fogDistances = [75, 100, 125, 150, 200, 0];

        private static int Choice(string key, int[] choices, int fallback)
        {
            int value = ConfigManager.View.GetInt(key, fallback);
            return Array.IndexOf(choices, value) >= 0 ? value : fallback;
        }
        public static int RaceAA => Choice("RaceAA", aaModes, 0);
        public static int DrawDistance => Choice("DrawDistance", distances, 100);
        public static int FogDistance => Choice("FogDistance", fogDistances, 100);
        public static bool MaxRivals => ConfigManager.View.GetBool("MaxRivals", false);
        public static bool ModernDriving => ConfigManager.View.GetBool(nameof(ModernDriving));
        public static bool StartChaseCamera => ConfigManager.View.GetBool(nameof(StartChaseCamera));

        private static void AddInterfaceSettings(List<Row> rows, int index)
        {
            bool modern = Hle.GlCore.ModernInterface;
            int filter = !Hle.GlCore.SmoothInterface ? 0 : Hle.GlCore.HdInterface ? 2 : 1;
            void Apply(bool enabled, int? choice = null)
            {
                var view = ConfigManager.View;
                view.SetBool("ModernInterface", enabled);
                // Switching styles alone restores the last filter used in each.
                if (choice is int next)
                {
                    view.SetBool(enabled ? "SmoothInterface" : "ClassicSmoothInterface", next != 0);
                    if (enabled) view.SetBool("HdInterface", next == 2);
                }
                DisplayModes.LoadInterface();
            }

            // The native display page has seven rows plus navigation. A
            // second monitor can leave room for just one interface row.
            // MetalFX is the first item on the separate Race Graphics page.
            int displayRows = rows.Count - (rows.LastOrDefault()?.Label == "METALFX" ? 1 : 0);
            if (displayRows + 2 > 7)
            {
                string[] styles = ["CLASSIC", "CLASSIC SMOOTH", "MODERN", "MODERN SMOOTH", "MODERN HD"];
                int style = (modern ? 2 : 0) + filter;
                rows.Insert(index, new("UI STYLE", styles[style], delta =>
                {
                    int next = (style + delta + styles.Length) % styles.Length;
                    Apply(next >= 2, next >= 2 ? next - 2 : next);
                }));
                return;
            }
            rows.Insert(index, new("MODERN UI", modern ? "ON" : "OFF", _ => Apply(!modern)));
            int count = modern ? 3 : 2;
            rows.Insert(index + 1, new("SMOOTH UI", filter switch { 0 => "OFF", 1 => "ON", _ => "HD" },
                delta => Apply(modern, (filter + delta + count) % count)));
        }

        private static List<Row> Read()
        {
            var rows = new List<Row>(12);
            DisplayModes.AddSettings(rows);
            var view = ConfigManager.View;
            rows.Add(new("VSYNC", view.VSync ? "ON" : "OFF", _ =>
            {
                bool on = !view.VSync;
                SetVSync(on);
                view.VSync = on;
            }));
            if (FrameRate.Shown && FrameRate.Available)
            {
                int target = FrameRate.TargetFps;
                int effective = FrameRate.EffectiveTarget;
                string value = target == FrameRate.Native ? "NATIVE" :
                    effective < target ? $"{target} CAP {effective}" : $"{target} FPS";
                rows.Add(new("FRAME RATE", value, delta =>
                {
                    view.SetInt(FrameRate.KeyFps, Next(rates, target, delta));
                    FrameRate.Load();
                    RefreshVSync();
                    FrameClock.Resync();
                }));
            }
            int interfaceIndex = rows.Count;
            AddPlatformSettings(rows);
            AddInterfaceSettings(rows, interfaceIndex);
            // The optional upscaler precedes the four shared Race Graphics rows.
            int mask = RaceUpscalerMask;
            if (mask != 0)
            {
                int mode = RaceUpscaler;
                var choices = Enumerable.Range(0, upscalers.Length).Where(i => i == 0 || (mask & (1 << i)) != 0).ToArray();
                rows.Add(new("UPSCALER", upscalers[mode], d =>
                    view.SetInt(nameof(RaceUpscaler), Next(choices, mode, d))));
            }
            int aa = RaceAA, draw = DrawDistance, fog = FogDistance;
            rows.Add(new("ANTI-ALIASING", aaNames[aa], d => view.SetInt("RaceAA", Next(aaModes, aa, d))));
            rows.Add(new("DRAW DISTANCE", draw == 0 ? "UNLIMITED" : $"{draw}%",
                d => view.SetInt("DrawDistance", Next(distances, draw, d))));
            rows.Add(new("FOG DISTANCE", fog == 0 ? "OFF" : $"{fog}%",
                d => view.SetInt("FogDistance", Next(fogDistances, fog, d))));
            rows.Add(new("RIVAL MODELS", MaxRivals ? "MAX" : "AUTO", _ => view.SetBool("MaxRivals", !MaxRivals)));
            return rows;
        }

        /// <summary>Read with (-1, 0). A direction changes one row and returns the resulting LABEL|VALUE list.</summary>
        public static string[] Query(int index, int delta)
        {
            var rows = Read();
            // F11, hotplug and a resize can change the list. Never dispatch
            // the same index to an unrelated setting after such a change.
            if ((uint)index < rows.Count && delta is -1 or 1 &&
                (labels.Length == 0 || (index < labels.Length && labels[index] == rows[index].Label)))
            {
                rows[index].Change(delta);
                try { ConfigManager.SaveView(PanelManager.Panels); }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException)
                {
                    Console.Error.WriteLine($"[Display] Could not save interface.ini: {e.Message}");
                }
                rows = Read();
            }
            labels = rows.Select(r => r.Label).ToArray();
            return rows.Select(r => $"{r.Label}|{r.Value}").ToArray();
        }
    }
}
