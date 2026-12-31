using RecompOne.Runtime.Config;
using RecompOne.Runtime.Hardware;
using Silk.NET.Input;
using Silk.NET.SDL;

namespace RecompOne.Runtime.Host;

public enum PromptFamily { Keyboard, Xbox, Nintendo, PlayStation }

public readonly record struct InputPrompt(PromptFamily Family, string Label);

public static class InputPrompts
{
    // Only the input thread mutates the selection. The renderer takes a single
    // snapshot and never holds an SDL device handle across hotplug events.
    private sealed record Device(int Port, PromptFamily Family, int Id = -1,
        GameControllerType Type = default, bool UseButtonLabels = true);

    private static readonly Device[] Keys = [new(0, PromptFamily.Keyboard), new(1, PromptFamily.Keyboard)];
    private static readonly Device?[] Pads = new Device?[2];
    private static volatile Device _active = Keys[0];
    private static readonly ushort[] LastKeys = [0xffff, 0xffff];
    private static readonly ushort[] LastButtons = [0xffff, 0xffff];
    private static readonly bool[] StickMoved = new bool[2];

    private static PromptFamily Identify(GameControllerType type, ushort vendor, string name)
    {
        if (type is GameControllerType.PS3 or GameControllerType.PS4 or GameControllerType.PS5)
            return PromptFamily.PlayStation;
        if (type is GameControllerType.NintendoSwitchPro or GameControllerType.NintendoSwitchJoyconLeft
            or GameControllerType.NintendoSwitchJoyconRight or GameControllerType.NintendoSwitchJoyconPair)
            return PromptFamily.Nintendo;
        if (type is GameControllerType.Xbox360 or GameControllerType.Xboxone) return PromptFamily.Xbox;

        // Some adapters only expose a vendor ID or the original product name.
        bool Has(string text) => name.Contains(text, StringComparison.OrdinalIgnoreCase);
        if (vendor == 0x054c || Has("DualSense") || Has("DualShock") || Has("PlayStation")
            || Has("PS3") || Has("PS4") || Has("PS5")) return PromptFamily.PlayStation;
        if (vendor == 0x057e || Has("Nintendo") || Has("Joy-Con") || Has("JoyCon")
            || Has("Switch Pro")) return PromptFamily.Nintendo;
        return PromptFamily.Xbox;
    }

    internal static void Connect(int port, int id, GameControllerType type, ushort vendor, string name, bool useButtonLabels)
    {
        var prior = Pads[port];
        Device? pad = id < 0 ? null : new(port, Identify(type, vendor, name), id, type, useButtonLabels);
        Pads[port] = pad;
        if (pad?.Id != prior?.Id)
        {
            LastButtons[port] = 0xffff;
            StickMoved[port] = false;
        }
        // Prefer a newly attached primary pad until the first key press.
        // Rescanning unchanged devices must not steal keyboard focus.
        if (_active == prior || (port == 0 && pad != null && prior?.Id != id))
            _active = pad ?? Pads[0] ?? Keys[0];
    }

    // Both masks are active low. Held buttons, releases and scripted input
    // must not switch prompts back after the player has changed devices.
    internal static void Keyboard(int port, ushort state)
    {
        if ((LastKeys[port] & ~state) != 0) _active = Keys[port];
        LastKeys[port] = state;
    }

    internal static void Gamepad(int port, ushort state, byte lx, byte ly, byte rx, byte ry)
    {
        int movement = Math.Max(Math.Max(Math.Abs(lx - 128), Math.Abs(ly - 128)),
            Math.Max(Math.Abs(rx - 128), Math.Abs(ry - 128)));
        // Digital profiles already report bound stick directions as buttons.
        bool moved = ConfigManager.Game.KindFor(port) == PadKind.Analog &&
                     movement >= (StickMoved[port] ? 40 : 64);
        if (((LastButtons[port] & ~state) != 0 || (moved && !StickMoved[port])) && Pads[port] is { } pad)
            _active = pad;
        LastButtons[port] = state;
        StickMoved[port] = moved;
    }

    // The argument is one Controller bit, not a fixed button index. Read
    // the same digital/analog profile and key alternatives as the poller.
    public static InputPrompt Get(ushort action, bool menu = true)
    {
        var device = _active;
        var config = ConfigManager.Game;
        var keys = device.Port == 0 ? config.Keys : config.Keys2;
        var pad = config.PadFor(device.Port);
        var (names, buttons) = action switch
        {
            Controller.Cross => (keys.Cross, pad.Cross),
            Controller.Circle => (keys.Circle, pad.Circle),
            Controller.Square => (keys.Square, pad.Square),
            Controller.Triangle => (keys.Triangle, pad.Triangle),
            Controller.L1 => (keys.L1, pad.L1), Controller.R1 => (keys.R1, pad.R1),
            Controller.L2 => (keys.L2, pad.L2), Controller.R2 => (keys.R2, pad.R2),
            Controller.L3 => (keys.L3, pad.L3), Controller.R3 => (keys.R3, pad.R3),
            Controller.Start => (keys.Start, pad.Start), Controller.Select => (keys.Select, pad.Select),
            Controller.Left => (keys.Left, pad.Left), Controller.Right => (keys.Right, pad.Right),
            Controller.Up => (keys.Up, pad.Up), Controller.Down => (keys.Down, pad.Down),
            _ => ("", Array.Empty<int>())
        };
        if (device.Family == PromptFamily.Keyboard)
            return new(device.Family, KeyboardLabel(action, names, menu));

        foreach (var binding in buttons)
        {
            var label = PadLabel(device, binding);
            if (label.Length != 0) return new(device.Family, label);
        }
        return new(device.Family, "");
    }

    // SDL's default Nintendo mapping uses printed letters. Driving
    // controls follow the physical south/east/west/north positions.
    private static bool SwapFaces(Device? pad) =>
        pad is { Family: PromptFamily.Nintendo, UseButtonLabels: true };

    internal static bool SwapFaces(int port) => SwapFaces(Pads[port]);

    public static bool ModernPadActive =>
        _active.Family != PromptFamily.Keyboard && HostWindow.GraphicsOptions.ModernDriving;

    public static InputPrompt Driving(DriveAction action)
    {
        var pad = _active;
        return new(pad.Family, PadLabel(pad, DrivingPad.Binding(action, SwapFaces(pad))));
    }

    public static InputPrompt Stick(bool right)
    {
        var device = _active;
        if (device.Family == PromptFamily.Keyboard) return new(device.Family, "");
        var pad = ConfigManager.Game.PadFor(device.Port);
        int axis = right ? pad.RightStickY : pad.LeftStickX;
        return new(device.Family, axis switch { 0 or 1 => "LS", 2 or 3 => "RS", _ => "" });
    }

    private static string KeyboardLabel(ushort action, string names, bool menu)
    {
        var preferred = menu ? action switch
        {
            Controller.Cross => Key.Enter, Controller.Triangle => Key.Backspace,
            Controller.Left => Key.Left, Controller.Right => Key.Right,
            Controller.Up => Key.Up, Controller.Down => Key.Down,
            _ => Key.Unknown
        } : Key.Unknown;
        string first = "";
        foreach (var key in InputManager.KeysFor(names))
        {
            if (!KeyLabels.TryGetValue(key, out var label)) continue;
            if (key == preferred) return label;
            if (first.Length == 0) first = label;
        }
        return first;
    }

    private static readonly Dictionary<Key, string> KeyLabels =
        Enum.GetValues<Key>().Distinct().Where(k => k != Key.Unknown).ToDictionary(k => k, k => k switch
        {
            Key.Space => "SPACE", >= Key.Apostrophe and <= Key.GraveAccent => ((char)k).ToString(),
            Key.Escape => "ESC", Key.Backspace => "BACK", Key.Insert => "INS", Key.Delete => "DEL",
            Key.PageUp => "PGUP", Key.PageDown => "PGDN", Key.CapsLock => "CAPS",
            Key.ScrollLock => "SCR", Key.NumLock => "NUM", Key.PrintScreen => "PRT",
            >= Key.Keypad0 and <= Key.Keypad9 => $"N{(int)k - (int)Key.Keypad0}",
            Key.KeypadAdd => "N+", Key.KeypadSubtract => "N-", Key.KeypadMultiply => "N*",
            Key.KeypadDivide => "N/", Key.KeypadDecimal => "N.", Key.KeypadEqual => "N=", Key.KeypadEnter => "NENT",
            Key.ShiftLeft => "LSH", Key.ShiftRight => "RSH", Key.ControlLeft => "LCTL", Key.ControlRight => "RCTL",
            Key.AltLeft => "LALT", Key.AltRight => "RALT", Key.SuperLeft => "LSUP", Key.SuperRight => "RSUP",
            Key.World1 => "INT1", Key.World2 => "INT2",
            _ => k.ToString().ToUpperInvariant()
        });

    private static string PadLabel(Device device, int binding)
    {
        bool ps = device.Family == PromptFamily.PlayStation;
        bool nintendo = device.Family == PromptFamily.Nintendo;
        // SDL2 maps Switch buttons by the printed letters by default. Its
        // position-based mode instead reports the south button (B) as A.
        bool swap = nintendo && !device.UseButtonLabels;
        bool legacy = device.Type is GameControllerType.PS3 or GameControllerType.Xbox360;
        return (GameControllerButton)binding switch
        {
            GameControllerButton.A => ps ? "CROSS" : swap ? "B" : "A",
            GameControllerButton.B => ps ? "CIRCLE" : swap ? "A" : "B",
            GameControllerButton.X => ps ? "SQUARE" : swap ? "Y" : "X",
            GameControllerButton.Y => ps ? "TRIANGLE" : swap ? "X" : "Y",
            GameControllerButton.Start => legacy ? "START" : ps ? "OPT" : nintendo ? "+" : "MENU",
            GameControllerButton.Back => legacy ? (ps ? "SEL" : "BACK") : ps ? "SHARE" : nintendo ? "-" : "VIEW",
            GameControllerButton.Guide => ps ? "PS" : "HOME",
            GameControllerButton.Leftshoulder => ps ? "L1" : nintendo ? "L" : "LB",
            GameControllerButton.Rightshoulder => ps ? "R1" : nintendo ? "R" : "RB",
            GameControllerButton.Leftstick => ps ? "L3" : "LS",
            GameControllerButton.Rightstick => ps ? "R3" : "RS",
            GameControllerButton.DpadUp => "UP", GameControllerButton.DpadDown => "DOWN",
            GameControllerButton.DpadLeft => "LEFT", GameControllerButton.DpadRight => "RIGHT",
            GameControllerButton.Paddle1 => "P1", GameControllerButton.Paddle2 => "P2",
            GameControllerButton.Paddle3 => "P3", GameControllerButton.Paddle4 => "P4",
            GameControllerButton.Misc1 => nintendo ? "CAP" : "M1", GameControllerButton.Touchpad => "TOUCH",
            _ => binding switch
            {
                InputManager.LeftTrigger => ps ? "L2" : nintendo ? "ZL" : "LT",
                InputManager.RightTrigger => ps ? "R2" : nintendo ? "ZR" : "RT",
                InputManager.LeftStickLeft => "LSL", InputManager.LeftStickRight => "LSR",
                InputManager.LeftStickUp => "LSU", InputManager.LeftStickDown => "LSD",
                InputManager.RightStickLeft => "RSL", InputManager.RightStickRight => "RSR",
                InputManager.RightStickUp => "RSU", InputManager.RightStickDown => "RSD",
                _ => ""
            }
        };
    }
}
