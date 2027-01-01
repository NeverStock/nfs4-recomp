using System.Numerics;
using System.Runtime.InteropServices;
using ImGuiNET;
using RecompOne.Runtime.Hle;
using Silk.NET.Input;

namespace RecompOne.Runtime.Host;

public static partial class HostWindow
{
    [DllImport("nfs4-metal")]
    private static extern void metal_prepare_app();

    private static bool PrepareMetal()
    {
        if (!OperatingSystem.IsMacOS()) return false;
        metal_prepare_app();
        return true;
    }

    [DllImport("libglfw.3.dylib")]
    private static extern nint glfwGetCocoaWindow(nint handle);

    private static readonly bool UseMetal = PrepareMetal();
    private static IMouse? _metalMouse;
    private static nint _metalGui;
    private static float _fontScale;
    private static (int Width, int Height, bool Full) _lastOutput;
    private static (int Width, int Height, int Mode) _preparedFx;

    private static unsafe void InitMetal(IInputContext input)
    {
        nint handle = _window!.Native?.Glfw ?? 0;
        if (handle == 0 || Metal.metal_init(glfwGetCocoaWindow(handle), GlVram.Scale) == 0)
            throw new InvalidOperationException("Could not initialize Metal on the GLFW Cocoa window.");
        _glBackend = GlCore.CreateMetal();
        _metalGui = ImGui.CreateContext();
        ConfigureImGui();
        _fontScale = _dpiScale;
        var io = ImGui.GetIO();
        io.BackendFlags |= ImGuiBackendFlags.RendererHasVtxOffset;
        io.Fonts.GetTexDataAsRGBA32(out byte* pixels, out int w, out int h, out _);
        io.Fonts.SetTexID((nint)Metal.Upload(new ReadOnlySpan<byte>(pixels, w * h * 4), w, h));
        io.Fonts.ClearTexData();

        _metalMouse = input.Mice.FirstOrDefault();
        if (_metalMouse != null)
        {
            _metalMouse.Scroll += (_, wheel) => ImGui.GetIO().AddMouseWheelEvent(wheel.X, wheel.Y);
            _metalMouse.MouseDown += (_, button) => GuiButton(button, true);
            _metalMouse.MouseUp += (_, button) => GuiButton(button, false);
        }
        foreach (var keyboard in input.Keyboards)
        {
            keyboard.KeyChar += (_, ch) => ImGui.GetIO().AddInputCharacter(ch);
            keyboard.KeyDown += (_, key, _) => GuiKey(key, true);
            keyboard.KeyUp += (_, key, _) => GuiKey(key, false);
        }
        _window.FocusChanged += focus => ImGui.GetIO().AddFocusEvent(focus);
    }

    private static void GuiButton(MouseButton button, bool down)
    {
        if ((uint)button < 5) ImGui.GetIO().AddMouseButtonEvent((int)button, down);
    }

    private static void GuiKey(Key key, bool down)
    {
        var code = key switch
        {
            Key.Up => ImGuiKey.UpArrow, Key.Down => ImGuiKey.DownArrow,
            Key.Left => ImGuiKey.LeftArrow, Key.Right => ImGuiKey.RightArrow,
            Key.ShiftLeft or Key.ShiftRight => ImGuiKey.ModShift,
            Key.ControlLeft or Key.ControlRight => ImGuiKey.ModCtrl,
            Key.AltLeft or Key.AltRight => ImGuiKey.ModAlt,
            Key.SuperLeft or Key.SuperRight => ImGuiKey.ModSuper,
            >= Key.Number0 and <= Key.Number9 => ImGuiKey._0 + (key - Key.Number0),
            _ => Enum.TryParse<ImGuiKey>(key.ToString(), true, out var result) ? result : ImGuiKey.None
        };
        if (code != ImGuiKey.None) ImGui.GetIO().AddKeyEvent(code, down);
    }

    private static void UpdateMetal(double dt)
    {
        var io = ImGui.GetIO();
        DisplayModes.SyncMetal();
        var fb = _window!.FramebufferSize;
        var sz = _window.Size;
        if (!Display.RaceActive && fb.X > 0 && fb.Y > 0)
        {
            // Compile the normal race configuration before loading the track.
            int mode = DisplayModes.MetalFX;
            if (mode == 3 && !Metal.CanPair) mode = 2;
            if (_preparedFx != (fb.X, fb.Y, mode))
            {
                _preparedFx = (fb.X, fb.Y, mode);
                Metal.metal_prepare_temporal(fb.X, fb.Y, mode);
            }
        }
        if (fb.X > 0 && sz.X > 0)
        {
            float scale = (float)fb.X / sz.X;
            if (Math.Abs(scale - _dpiScale) > .01f)
            {
                _dpiScale = scale;
                Window.Theme.Apply();
            }
            io.FontGlobalScale = Config.ConfigManager.View.UiScale * _dpiScale / _fontScale;
            var output = (fb.X, fb.Y, Config.ConfigManager.View.Fullscreen);
            if (output != _lastOutput)
            {
                _lastOutput = output;
                Console.WriteLine($"[Metal] {sz.X}x{sz.Y} pt, {fb.X}x{fb.Y} px, {_dpiScale:0.##}x, full {output.Item3}, linear Display P3");
            }
        }
        io.DisplaySize = new(fb.X, fb.Y);
        io.DisplayFramebufferScale = Vector2.One;
        io.DeltaTime = dt > 0 ? (float)dt : 1f / 60;
        if (_metalMouse != null && sz.X > 0 && sz.Y > 0)
        {
            var p = _metalMouse.Position;
            io.AddMousePosEvent(p.X * fb.X / sz.X, p.Y * fb.Y / sz.Y);
        }
        ImGui.NewFrame();
    }

    private static unsafe void RenderMetal()
    {
        ImGui.Render();
        // Both draws use the exact same ImGui command list. No extra
        // simulation, input poll, scene replay or clock tick for the midpoint.
        bool pair = Metal.Midpoint;
        Metal.Midpoint = false;
        DrawMetalUI();
        if (_scheduled is { } scheduled) Runtime.BeforeSwap(scheduled);
        if (pair)
        {
            Metal.metal_present_generated();
            DrawMetalUI();
        }
        Metal.metal_present();
        if (Metal.RaceTexture == 0 || Window.OutputPanel.TextureId != Metal.RaceTexture)
            Metal.Generating = false;
    }

    private static unsafe void DrawMetalUI()
    {
        var data = ImGui.GetDrawData();
        int w = (int)data.DisplaySize.X, h = (int)data.DisplaySize.Y;
        var bg = Window.Theme.Background;
        // Keep direct presentation for synced output, normal refresh rates,
        // menus, MetalFX and displays that can show every requested frame.
        int refresh = Interp.Interp.RefreshRate;
        bool unlocked = _scheduled is { SourceRate: FrameTiming.RaceHz, PaceMs: > 0 and <= 5 } &&
                        !Interp.Interp.VSync && refresh > 0 && Interp.Interp.EffectiveTarget > refresh &&
                        DisplayModes.MetalFX == 0;
        if (Metal.metal_begin_ui(w, h, bg.X, bg.Y, bg.Z, unlocked ? 1 : 0) != 0)
        {
            uint vividTexture = DisplayModes.Vivid ? Window.OutputPanel.TextureId : 0;
            for (int i = 0; i < data.CmdListsCount; ++i)
            {
                var list = data.CmdLists[i];
                Metal.metal_ui_buffers((void*)list.VtxBuffer.Data, list.VtxBuffer.Size,
                    (void*)list.IdxBuffer.Data, list.IdxBuffer.Size);
                for (int j = 0; j < list.CmdBuffer.Size; ++j)
                {
                    var cmd = list.CmdBuffer[j];
                    var r = cmd.ClipRect;
                    int x = Math.Max(0, (int)r.X), y = Math.Max(0, (int)r.Y);
                    int right = Math.Min(w, (int)MathF.Ceiling(r.Z)), bottom = Math.Min(h, (int)MathF.Ceiling(r.W));
                    if (right <= x || bottom <= y || cmd.UserCallback != 0 || cmd.ElemCount == 0) continue;
                    Metal.metal_ui_draw((uint)cmd.TextureId, x, y, right - x, bottom - y,
                        cmd.VtxOffset, cmd.IdxOffset, cmd.ElemCount,
                        vividTexture != 0 && (uint)cmd.TextureId == vividTexture ? 1f : 0f);
                }
            }
        }
    }
}
