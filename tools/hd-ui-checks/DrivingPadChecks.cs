using System.Reflection;
using RecompOne.Runtime.Config;
using RecompOne.Runtime.Hardware;
using RecompOne.Runtime.Host;
using Silk.NET.SDL;

internal static class DrivingPadChecks
{
    private const BindingFlags Hidden = BindingFlags.Static | BindingFlags.NonPublic;

    // Run inside the display checks' temporary profile so SaveView and Load
    // exercise the same file as Game Options without touching a user's saves.
    internal static void Run()
    {
        var pressure = typeof(DrivingPad).GetMethod("Pressure", Hidden)!.CreateDelegate<Func<short, byte>>();
        var binding = typeof(DrivingPad).GetMethod("Binding", Hidden)!.CreateDelegate<Func<DriveAction, bool, int>>();
        var swapFaces = typeof(InputPrompts).GetMethod("SwapFaces", Hidden, [typeof(int)])!.CreateDelegate<Func<int, bool>>();
        var connect = typeof(InputPrompts).GetMethod("Connect", Hidden)!
            .CreateDelegate<Action<int, int, GameControllerType, ushort, string, bool>>();

        if (pressure(short.MinValue) != 0 || pressure(0) != 0 || pressure(1024) != 0 ||
            pressure(16896) != 128 || pressure(short.MaxValue) != 255)
            throw new InvalidOperationException("Incorrect trigger dead zone, midpoint or full pressure");
        int previous = 0;
        for (int axis = 1025; axis <= short.MaxValue; ++axis)
        {
            int value = pressure((short)axis);
            if (value < previous || value > previous + 1)
                throw new InvalidOperationException($"Nonlinear trigger step at {axis}");
            previous = value;
        }

        static void Reload(bool modern, bool chase)
        {
            ConfigManager.SaveView([]);
            ConfigManager.Load();
            if (HostWindow.GraphicsOptions.ModernDriving != modern ||
                HostWindow.GraphicsOptions.StartChaseCamera != chase)
                throw new InvalidOperationException("Gamepad and start camera settings must persist independently");
        }

        void CheckPad(int id, GameControllerType type, bool labels, PromptFamily family, string[] expected)
        {
            connect(0, id, type, 0, "", labels);
            bool swap = swapFaces(0);
            if (swap != (family == PromptFamily.Nintendo && labels) || !InputPrompts.ModernPadActive)
                throw new InvalidOperationException($"Incorrect driving profile for {type}, labels={labels}");

            void Check(DriveAction action, int button, string label)
            {
                var prompt = InputPrompts.Driving(action);
                if (binding(action, swap) != button || prompt != new InputPrompt(family, label))
                    throw new InvalidOperationException($"Incorrect {action} binding or prompt for {type}, labels={labels}");
            }

            Check(DriveAction.Handbrake, (int)(swap ? GameControllerButton.B : GameControllerButton.A), expected[0]);
            Check(DriveAction.LookBehind, (int)(swap ? GameControllerButton.A : GameControllerButton.B), expected[1]);
            Check(DriveAction.PoliceMenu, (int)(swap ? GameControllerButton.Y : GameControllerButton.X), expected[2]);
            Check(DriveAction.Camera, (int)(swap ? GameControllerButton.X : GameControllerButton.Y), expected[3]);
            Check(DriveAction.ShiftDown, (int)GameControllerButton.Leftshoulder, expected[4]);
            Check(DriveAction.ShiftUp, (int)GameControllerButton.Rightshoulder, expected[5]);
            Check(DriveAction.Accelerate, 101, expected[6]);
            Check(DriveAction.Brake, 100, expected[7]);
            if (InputPrompts.Get(Controller.Cross).Label != (swap ? "A" : expected[0]))
                throw new InvalidOperationException("Driving preset changed menu confirmation");
        }

        try
        {
            Reload(false, false);
            connect(0, 20, GameControllerType.Xboxone, 0, "", true);
            ConfigManager.View.SetBool("StartChaseCamera", true);
            Reload(false, true);
            if (InputPrompts.ModernPadActive) throw new InvalidOperationException("Camera enabled modern controls");
            ConfigManager.View.SetBool("ModernDriving", true);
            Reload(true, true);
            ConfigManager.View.SetBool("StartChaseCamera", false);
            Reload(true, false);
            CheckPad(21, GameControllerType.Xboxone, true, PromptFamily.Xbox,
                ["A", "B", "X", "Y", "LB", "RB", "RT", "LT"]);
            CheckPad(22, GameControllerType.PS5, true, PromptFamily.PlayStation,
                ["CROSS", "CIRCLE", "SQUARE", "TRIANGLE", "L1", "R1", "R2", "L2"]);
            string[] nintendo = ["B", "A", "Y", "X", "L", "R", "ZR", "ZL"];
            CheckPad(23, GameControllerType.NintendoSwitchPro, true, PromptFamily.Nintendo, nintendo);
            CheckPad(24, GameControllerType.NintendoSwitchPro, false, PromptFamily.Nintendo, nintendo);
        }
        finally
        {
            connect(0, -1, default, 0, "", true);
            ConfigManager.View.Values.Remove("ModernDriving");
            ConfigManager.View.Values.Remove("StartChaseCamera");
        }
        Console.WriteLine("Verified trigger pressure, gamepad bindings, Nintendo button modes and independent driving settings.");
    }
}
