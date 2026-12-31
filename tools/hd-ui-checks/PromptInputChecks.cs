using Nfs4Port;
using RecompOne.Runtime.Memory;
using RecompOne.Runtime.Hle;
using System.Reflection;
using RecompOne.Runtime.Config;
using RecompOne.Runtime.Hardware;
using RecompOne.Runtime.Host;
using Silk.NET.SDL;

internal static class PromptInputChecks
{
    // Drive the input-thread methods without opening physical controllers or
    // depending on which devices are present on the machine running the tests.
    private static T Hook<T>(string method) where T : Delegate => typeof(InputPrompts)
        .GetMethod(method, BindingFlags.Static | BindingFlags.NonPublic)!.CreateDelegate<T>();

    internal static void Run()
    {
        var connect = Hook<Action<int, int, GameControllerType, ushort, string, bool>>("Connect");
        var keyboard = Hook<Action<int, ushort>>("Keyboard");
        var gamepad = Hook<Action<int, ushort, byte, byte, byte, byte>>("Gamepad");
        static void Check(ushort action, PromptFamily family, string label, bool menu = true)
        {
            var got = InputPrompts.Get(action, menu);
            if (got != new InputPrompt(family, label))
                throw new InvalidOperationException($"Action {action:x4} expected {family}/{label}, got {got}");
        }
        const PromptFamily kb = PromptFamily.Keyboard, xbox = PromptFamily.Xbox;
        const PromptFamily ps = PromptFamily.PlayStation, ns = PromptFamily.Nintendo;
        const ushort released = 0xffff, pressed = released ^ Controller.Cross;
        var game = ConfigManager.Game;
        var prior = (game.Keys, game.Pad, game.PadAnalog, game.PadKind, game.Pad2, game.PadKind2);
        try
        {
            game.Keys = new()
            {
                Cross = "W, Enter", Triangle = "C, Backspace", Circle = "Space", Start = "Escape", Left = "A, Left"
            };
            game.PadKind = PadKind.Analog;
            game.PadAnalog = GamepadBindings.DefaultAnalog();
            game.Pad = new() { Cross = [2] };
            Check(Controller.Cross, kb, "ENTER");
            Check(Controller.Cross, kb, "W", false);
            Check(Controller.Triangle, kb, "BACK");
            Check(Controller.Triangle, kb, "C", false);
            Check(Controller.Left, kb, "LEFT");
            Check(Controller.Circle, kb, "SPACE");
            Check(Controller.Start, kb, "ESC");
            game.Keys.Cross = "NoSuchKey, F12";
            Check(Controller.Cross, kb, "F12");
            game.Keys.Cross = "";
            Check(Controller.Cross, kb, "");
            game.Keys.Cross = "Enter";

            connect(0, 12, GameControllerType.Xboxone, 0, "", true);
            Check(Controller.Cross, xbox, "A");
            Check(Controller.L2, xbox, "LT");
            Check(Controller.R1, xbox, "RB");
            var replay = new HleRect { X = 10, W = 9, H = 6, R = 190, G = 190 };
            PrimFlags material = default;
            if (!ButtonPrompts.Race(170, ref material, ref replay) || replay.X != 11 || replay.W != 7 ||
                replay.B != 128 || material.Atlas != PromptArt.For(new(xbox, "X")))
                throw new InvalidOperationException("Replay button inherited the caption tint or aspect ratio");
            game.PadKind = PadKind.Digital;
            Check(Controller.Cross, xbox, "X");
            game.PadKind = PadKind.Analog;
            game.PadAnalog.Cross = [999, 1];
            Check(Controller.Cross, xbox, "B");
            game.PadAnalog.Cross = [];
            Check(Controller.Cross, xbox, "");
            game.PadAnalog.Cross = [0];

            keyboard(0, pressed);
            connect(0, 12, GameControllerType.Xboxone, 0, "", true);
            gamepad(0, released, 144, 128, 127, 128);
            Check(Controller.Cross, kb, "ENTER");
            gamepad(0, pressed, 128, 128, 128, 128);
            keyboard(0, pressed);
            keyboard(0, released);
            Check(Controller.Cross, xbox, "A");
            keyboard(0, pressed);
            gamepad(0, pressed, 128, 128, 128, 128);
            Check(Controller.Cross, kb, "ENTER");
            gamepad(0, released, 212, 128, 128, 128);
            Check(Controller.Cross, xbox, "A");
            keyboard(0, released);
            keyboard(0, pressed);
            gamepad(0, released, 200, 128, 128, 128);
            Check(Controller.Cross, kb, "ENTER");
            keyboard(0, released);

            connect(0, 13, GameControllerType.NintendoSwitchPro, 0, "", true);
            Check(Controller.Cross, ns, "A");
            Check(Controller.Select, ns, "-");
            Check(Controller.L2, ns, "ZL");
            if (InputPrompts.Stick(false).Label != "LS" || InputPrompts.Stick(true).Label != "RS")
                throw new InvalidOperationException("Wrong analog stick labels");
            game.PadAnalog.LeftStickX = 2;
            if (InputPrompts.Stick(false).Label != "RS") throw new InvalidOperationException("Stick axis remap");
            game.PadAnalog.LeftStickX = 0;
            connect(0, 14, GameControllerType.NintendoSwitchJoyconPair, 0, "", false);
            Check(Controller.Cross, ns, "B");
            Check(Controller.Circle, ns, "A");
            Check(Controller.Triangle, ns, "X");
            Check(Controller.Square, ns, "Y");

            connect(0, 15, GameControllerType.PS5, 0, "", true);
            Check(Controller.Cross, ps, "CROSS");
            Check(Controller.Circle, ps, "CIRCLE");
            Check(Controller.Square, ps, "SQUARE");
            Check(Controller.Triangle, ps, "TRIANGLE");
            Check(Controller.R2, ps, "R2");
            game.PadAnalog.Cross = [1];
            game.PadAnalog.Circle = [0];
            Check(ButtonPrompts.GuideButton(27, 0), ps, "CIRCLE", false);
            Check(ButtonPrompts.GuideButton(25, 0), ps, "CROSS", false);
            game.PadAnalog.Cross = [0];
            game.PadAnalog.Circle = [1];
            connect(0, 16, default, 0x057e, "", true);
            Check(Controller.Start, ns, "+");
            connect(0, 17, default, 0, "DualSense Wireless Controller", true);
            Check(Controller.Cross, ps, "CROSS");

            game.PadKind2 = PadKind.Digital;
            game.Pad2 = new() { Cross = [1] };
            connect(1, 18, GameControllerType.Xbox360, 0, "", true);
            Check(Controller.Cross, ps, "CROSS");
            gamepad(1, pressed, 128, 128, 128, 128);
            Check(Controller.Cross, xbox, "B");
            connect(1, -1, default, 0, "", true);
            Check(Controller.Cross, ps, "CROSS");
            connect(0, -1, default, 0, "", true);
            Check(Controller.Cross, kb, "ENTER");
        }
        finally
        {
            connect(1, -1, default, 0, "", true);
            connect(0, -1, default, 0, "", true);
            keyboard(0, released);
            (game.Keys, game.Pad, game.PadAnalog, game.PadKind, game.Pad2, game.PadKind2) = prior;
        }
        Console.WriteLine("Verified device switching, hotplug, bindings, profile selection and stick drift.");
    }
}
