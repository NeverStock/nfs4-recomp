using System.Runtime.InteropServices;
using RecompOne.Runtime.Config;

namespace RecompOne.Runtime.Host;

public static partial class HostWindow
{
    internal static unsafe partial class DisplayModes
    {
        [DllImport("libglfw.3.dylib")]
        private static extern uint glfwGetCocoaMonitor(nint monitor);
        [DllImport("nfs4-metal")]
        private static extern int metal_window_mode(nint window, uint display, int full, int w, int h, int resize);
        [DllImport("nfs4-metal")]
        private static extern int metal_window_fullscreen(nint window);

        private static nint CocoaWindow => glfwGetCocoaWindow((nint)Handle);
        private static bool _active;
        internal static bool Fill => Config.GetBool("Metal.FillFullscreen", true);
        // Preserve the old Spatial switch for existing profiles.
        internal static int MetalFX => !Config.GetBool("Metal.Spatial", true) ? 0 :
            !Config.GetBool("Metal.Temporal", false) ? 1 :
            Config.GetBool("Metal.FrameGeneration", false) ? 3 : 2;
        internal static bool Vivid => Config.GetBool("Metal.Vivid", true);

        // Also track system-initiated transitions via the green window button.
        internal static void SyncMetal()
        {
            bool actual = metal_window_fullscreen(CocoaWindow) != 0;
            if (_active == actual)
            {
                if (Config.Fullscreen != actual) Config.Fullscreen = actual;
                return;
            }
            _active = Config.Fullscreen = actual;
            LoadSelection(actual);
            if (_glBackend != null) RefreshVSync();
            Console.WriteLine($"[Display] macOS fullscreen {actual}, desktop mode unchanged");
        }

        static partial void ApplyPlatform(nint device, bool save, ref bool handled)
        {
            if (!UseMetal) return;
            handled = true;
            uint display = glfwGetCocoaMonitor(device);
            if (metal_window_mode(CocoaWindow, display, fullscreen ? 1 : 0, width, height, save ? 1 : 0) == 0)
            {
                Config.Fullscreen = _active;
                Console.Error.WriteLine("[Display] macOS display unavailable");
                return;
            }
            if (save)
            {
                int actual = ActiveScreen();
                if (actual >= 0) Config.SetInt("Monitor", actual);
                if (!fullscreen && metal_window_fullscreen(CocoaWindow) == 0)
                {
                    // AppKit can clamp the frame to leave room for the Dock.
                    Silk.NET.GLFW.Glfw.GetApi().GetWindowSize(Handle, out int w, out int h);
                    Config.SetInt("WindowWidth", w);
                    Config.SetInt("WindowHeight", h);
                }
            }
            SyncMetal();
            FrameClock.Resync();
        }
    }

    public static partial class GraphicsOptions
    {
        static partial void AddPlatformSettings(List<Row> rows)
        {
            if (!UseMetal) return;
            var view = ConfigManager.View;
            if (view.Fullscreen)
                rows.Add(new("FILL SCREEN", DisplayModes.Fill ? "ON" : "OFF", _ =>
                    view.SetBool("Metal.FillFullscreen", !DisplayModes.Fill)));
            rows.Add(new("COLORS", DisplayModes.Vivid ? "VIVID" : "REFERENCE", _ =>
                view.SetBool("Metal.Vivid", !DisplayModes.Vivid)));
            // The macOS menu reserves the first Race Graphics row for MetalFX.
            int maximum = Hle.Metal.metal_fx_capabilities();
            int mode = Math.Min(maximum, DisplayModes.MetalFX);
            string label = mode switch
            {
                3 => Hle.Metal.CanPair ? "TEMPORAL + FG" : "TEMP (FG OFF)",
                2 => "TEMPORAL", 1 => "SPATIAL",
                _ => maximum == 0 ? "UNAVAILABLE" : "OFF"
            };
            rows.Add(new("METALFX", label, delta =>
            {
                if (maximum == 0) return;
                int next = (mode + delta + maximum + 1) % (maximum + 1);
                view.SetBool("Metal.Spatial", next != 0);
                view.SetBool("Metal.Temporal", next >= 2);
                view.SetBool("Metal.FrameGeneration", next == 3);
                Hle.Metal.Generating = false;
            }));
        }
    }
}
