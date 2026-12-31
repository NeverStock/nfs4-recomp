using RecompOne.Runtime.Config;
using Silk.NET.GLFW;
using Monitor = Silk.NET.GLFW.Monitor;

namespace RecompOne.Runtime.Host;

public static partial class HostWindow
{
    internal static unsafe partial class DisplayModes
    {
        private readonly record struct Mode(int Width, int Height, int Hz);
        private sealed record Screen(nint Device, string Name, int X, int Y, Mode Desktop, Mode[] Modes);
        private static Screen[] screens = [];
        private static int monitor, width, height, hz;
        private static bool fullscreen;
        private static (int X, int Y)? previousPosition;
        private static ViewConfig Config => ConfigManager.View;
        private static WindowHandle* Handle => (WindowHandle*)(_window?.Native?.Glfw ?? 0);

        private static void ReadScreens()
        {
            var glfw = Glfw.GetApi();
            var list = glfw.GetMonitors(out int count);
            var exclusive = Handle == null ? null : glfw.GetWindowMonitor(Handle);
            var result = new List<Screen>();
            for (int i = 0; i < count; i++)
            {
                Monitor* device = list[i];
                var current = glfw.GetVideoMode(device);
                var modes = glfw.GetVideoModes(device, out int n);
                if (current == null || modes == null) continue;
                glfw.GetMonitorPos(device, out var x, out var y);
                // In exclusive mode GLFW reports the game's mode. Keep the
                // original desktop size for windowed choices and AUTO Hz.
                var original = device == exclusive
                    ? Array.Find(screens, s => s.Device == (nint)device) : null;
                var desktop = original?.Desktop ?? new Mode(current->Width, current->Height, current->RefreshRate);
                var available = new HashSet<Mode> { desktop };
                for (int j = 0; j < n; j++)
                    if (modes[j].Width >= 640 && modes[j].Height >= 480)
                        available.Add(new(modes[j].Width, modes[j].Height, modes[j].RefreshRate));
                var name = glfw.GetMonitorName(device);
                result.Add(new Screen((nint)device, $"{i + 1}. {name}", x, y, desktop,
                    available.OrderBy(m => m.Width).ThenBy(m => m.Height).ThenBy(m => m.Hz).ToArray()));
            }
            screens = result.ToArray();
        }

        private static void LoadSelection(bool on)
        {
            fullscreen = on;
            monitor = Math.Clamp(Config.GetInt("Monitor"), 0, Math.Max(0, screens.Length - 1));
            string prefix = on ? "Fullscreen" : "Window";
            width = Config.GetInt(prefix + "Width", on ? 0 : 1280);
            height = Config.GetInt(prefix + "Height", on ? 0 : 720);
            hz = on ? Config.GetInt("RefreshRate") : 0;
            Validate();
        }

        private static void Validate()
        {
            if (screens.Length == 0) return;
            var s = screens[monitor];
            if (fullscreen)
            {
                if (!s.Modes.Any(m => m.Width == width && m.Height == height))
                    (width, height) = (s.Desktop.Width, s.Desktop.Height);
                if (!s.Modes.Contains(new(width, height, hz))) hz = 0;
            }
            else
            {
                if (width < 640 || height < 360 || width > s.Desktop.Width || height > s.Desktop.Height)
                    (width, height) = (Math.Min(1280, s.Desktop.Width), Math.Min(720, s.Desktop.Height));
                hz = 0;
            }
        }

        internal static void LoadInterface()
        {
            bool modern = Config.GetBool("ModernInterface", true);
            Hle.GlCore.ModernInterface = modern;
            Hle.GlCore.SmoothInterface = Config.GetBool(modern ? "SmoothInterface" : "ClassicSmoothInterface", true);
            Hle.GlCore.HdInterface = Config.GetBool("HdInterface", true);
        }

        internal static void Initialize()
        {
            if (_window != null)
            {
                _window.Resize += _ => GraphicsOptions.WindowChanged();
                _window.Move += _ => GraphicsOptions.WindowChanged();
            }
            LoadInterface();
            if (Handle == null) return;
            ReadScreens();
            LoadSelection(Config.Fullscreen);
            if (screens.Length == 0) return;
            var s = screens[monitor];
            Console.WriteLine($"[Display] {s.Name} {s.Desktop.Width}x{s.Desktop.Height} {s.Desktop.Hz} Hz, {s.Modes.Length} modes, smooth UI {Hle.GlCore.SmoothInterface}");
            if (fullscreen || Config.Has("WindowWidth") || Config.Has("Monitor"))
                Apply(false);
        }

        internal static Monitor* CurrentMonitor(Glfw glfw, WindowHandle* window)
        {
            var active = glfw.GetWindowMonitor(window);
            if (active != null) return active;
            glfw.GetWindowPos(window, out int x, out int y);
            glfw.GetWindowSize(window, out int w, out int h);
            var list = glfw.GetMonitors(out int count);
            int area = 0;
            for (int i = 0; i < count; i++)
            {
                var mode = glfw.GetVideoMode(list[i]);
                if (mode == null) continue;
                glfw.GetMonitorPos(list[i], out int l, out int t);
                int overlap = Math.Max(0, Math.Min(l + mode->Width, x + w) - Math.Max(l, x)) *
                              Math.Max(0, Math.Min(t + mode->Height, y + h) - Math.Max(t, y));
                if (overlap > area) { active = list[i]; area = overlap; }
            }
            return active;
        }

        internal static void Toggle(bool on)
        {
            if (Handle == null) return;
            ReadScreens();
            int active = ActiveScreen();
            LoadSelection(on);
            if (active >= 0) monitor = active;
            Apply(false);
            GraphicsOptions.WindowChanged();
        }

        private static int ActiveScreen()
        {
            var current = (nint)CurrentMonitor(Glfw.GetApi(), Handle);
            return Array.FindIndex(screens, s => s.Device == current);
        }

        static partial void ApplyPlatform(nint device, bool save, ref bool handled);

        private static void Apply(bool save)
        {
            var glfw = Glfw.GetApi();
            var list = glfw.GetMonitors(out int count);
            if (Handle == null || count == 0 || monitor >= screens.Length) return;
            var s = screens[monitor];
            bool present = false;
            for (int i = 0; i < count; ++i)
                if ((nint)list[i] == s.Device) present = true;
            if (!present)
            {
                ReadScreens();
                LoadSelection(Config.Fullscreen);
                return;
            }
            Validate();
            bool handled = false;
            ApplyPlatform(s.Device, save, ref handled);
            if (handled) return;
            Monitor* device = (Monitor*)s.Device;
            bool wasFullscreen = glfw.GetWindowMonitor(Handle) != null;
            if (!wasFullscreen && fullscreen)
            {
                glfw.GetWindowPos(Handle, out int x, out int y);
                previousPosition = (x, y);
            }
            int left = s.X + Math.Max(0, (s.Desktop.Width - width) / 2);
            int top = s.Y + Math.Max(32, (s.Desktop.Height - height) / 2);
            if (!save && !fullscreen && previousPosition is { } pos)
                (left, top) = pos;
            int refresh = !fullscreen ? 0 : hz != 0 ? hz : s.Modes
                .Where(m => m.Width == width && m.Height == height)
                .MinBy(m => Math.Abs(m.Hz - s.Desktop.Hz)).Hz;
            if (fullscreen) SetAutoIconify(false);
            glfw.SetWindowMonitor(Handle, fullscreen ? device : null, left, top, width, height,
                fullscreen && refresh > 0 ? refresh : -1);
            glfw.GetWindowSize(Handle, out int actualW, out int actualH);
            var activeDevice = glfw.GetWindowMonitor(Handle);
            bool active = activeDevice != null;
            var actualMode = glfw.GetVideoMode(device);
            int rate = actualMode == null ? 0 : actualMode->RefreshRate;
            bool match = fullscreen == active && (!active || activeDevice == device) &&
                         actualW == width && actualH == height &&
                         (!fullscreen || hz == 0 || hz == rate);
            Console.WriteLine($"[Display] active {actualW}x{actualH} {rate} Hz, fullscreen {active}, matched {match}");
            Config.Fullscreen = active;
            if (save && match)
            {
                Config.SetInt("Monitor", monitor);
                string prefix = active ? "Fullscreen" : "Window";
                Config.SetInt(prefix + "Width", width);
                Config.SetInt(prefix + "Height", height);
                if (active) Config.SetInt("RefreshRate", hz);
            }
            if (_gl != null) SetVSync(Config.VSync);
        }

        internal static void AddSettings(List<GraphicsOptions.Row> rows)
        {
            if (Handle == null) return;
            ReadScreens();
            if (screens.Length == 0) return;

            // Also reflect changes made via F11 or dragging the game to
            // another monitor since the last visit to the menu.
            var glfw = Glfw.GetApi();
            LoadSelection(OperatingSystem.IsMacOS() ? Config.Fullscreen : glfw.GetWindowMonitor(Handle) != null);
            int active = ActiveScreen();
            if (active >= 0) monitor = active;
            var screen = screens[monitor];
            glfw.GetWindowSize(Handle, out int w, out int h);
            if (w > 0 && h > 0) (width, height) = (w, h);
            int rate = QueryRefreshRate();
            if (rate > 0 && rate != Interp.Interp.RefreshRate) RefreshVSync();
            if (screens.Length > 1)
                rows.Add(new("MONITOR", $"{monitor + 1} OF {screens.Length}", delta =>
                {
                    monitor = (monitor + screens.Length + delta) % screens.Length;
                    Apply(true);
                }));

            rows.Add(new("MODE", fullscreen ? "FULLSCREEN" : "WINDOWED", _ =>
            {
                int selected = monitor;
                LoadSelection(!fullscreen);
                monitor = selected;
                Apply(true);
            }));

            // Borderless Cocoa windows always use the desktop timing and
            // Retina pixel density. Only their windowed size is adjustable.
            if (fullscreen && OperatingSystem.IsMacOS()) return;
            var sizes = screen.Modes.Select(m => (m.Width, m.Height));
            if (!fullscreen)
                sizes = sizes.Append((960, 540)).Append((960, 544)).Append((1280, 720)).Append((1600, 900))
                    .Append((1920, 1080)).Append((2560, 1440)).Append((3840, 2160))
                    .Where(p => p.Item1 <= screen.Desktop.Width && p.Item2 <= screen.Desktop.Height);
            var choices = sizes.Append((width, height)).Distinct().OrderBy(p => p.Item1).ThenBy(p => p.Item2).ToArray();
            if (choices.Length > 1)
                rows.Add(new(OperatingSystem.IsMacOS() ? "WINDOW SIZE" : "RESOLUTION", $"{width}X{height}", delta =>
                {
                    (width, height) = GraphicsOptions.Next(choices, (width, height), delta);
                    Apply(true);
                }));

            if (!fullscreen) return;
            var rates = screen.Modes.Where(m => m.Width == width && m.Height == height && m.Hz > 0)
                .Select(m => m.Hz).Prepend(0).Distinct().ToArray();
            if (rates.Length <= 2) return;
            if (hz != 0 && rates.Contains(rate)) hz = rate;
            string auto = rate > 0 ? $"AUTO {rate} HZ" : "AUTO";
            rows.Add(new("REFRESH RATE", hz == 0 ? auto : $"{hz} HZ", delta =>
            {
                hz = GraphicsOptions.Next(rates, hz, delta);
                Apply(true);
            }));
        }
    }
}
