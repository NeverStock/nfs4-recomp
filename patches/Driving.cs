using System.Numerics;
using RecompOne.Runtime;
using RecompOne.Runtime.Config;
using RecompOne.Runtime.Hardware;
using RecompOne.Runtime.Host;
using RecompOne.Runtime.Host.Window;
using RecompOne.Runtime.Memory;

namespace Nfs4Port;

internal static class HighStakesSettings
{
    private const string UnlockKey = "HighStakes.UnlockAll";
    internal static volatile bool UnlockAll;
    internal static void Load() => UnlockAll = ConfigManager.View.GetBool(UnlockKey);

    // Extend the desktop Game Options page without modifying its six item pointers.
    private enum Focus { Stock, Unlocks, Driving, UnlockChoices, DrivingOptions }
    private static Focus focus;
    private static uint ticker = 14;
    private static bool all;
    private static int drivingChoice;

    private static void Save(string key, bool value)
    {
        GpuJobs.Run(() =>
        {
            ConfigManager.View.SetBool(key, value);
            if (key == UnlockKey) UnlockAll = value;
            try { ConfigManager.SaveView(PanelManager.Panels); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException)
            {
                Console.Error.WriteLine($"[Game Options] Could not save {key}: {e.Message}");
            }
        });
    }

    // The controller page cycles A/B/C/M. Only A/B/C are valid indices
    // in the game's tables and on its memory card. M lives in interface.ini.
    internal static bool StepDrivingPreset(IMemory memory, uint iterator, bool forward)
    {
        const uint presets = 0x80115c1a;
        if (memory.ReadU32(iterator + 4) != presets || !RecompOne.Runtime.Hle.GlCore.ModernInterface ||
            InputPrompts.Get(Controller.Cross).Family == PromptFamily.Keyboard) return false;
        uint port = memory.ReadU8(memory.ReadU32(iterator + 0x10));
        if (port > 1) return false;
        if (HostWindow.GraphicsOptions.ModernDriving)
        {
            memory.WriteU8(presets + port, forward ? (byte)0 : (byte)2);
            Save(nameof(HostWindow.GraphicsOptions.ModernDriving), false);
        }
        else
        {
            if (memory.ReadU8(presets + port) != (forward ? 2 : 0)) return false;
            Save(nameof(HostWindow.GraphicsOptions.ModernDriving), true);
        }
        return true;
    }

    internal static bool GameOptions(PSMemory m, uint screen, uint key, uint stack, uint row, out uint result)
    {
        result = 0;
        if (screen == 0 || m.ReadU16(screen + 4) != 94 || m.ReadU32(screen + 0x28) != 0)
        {
            if (key == 0 && stack == 0) { focus = Focus.Stock; ticker = 14; }
            return false;
        }
        ReadOnlySpan<uint> ids = [454, 455, 457, 458, 459, 461];
        for (uint i = 0; i < 6; i++)
        {
            var item = m.ReadU32(screen + 16 + i * 4);
            if (item == 0 || m.ReadU32(item + 4) != ids[(int)i]) return false;
        }
        if (key != 0)
        {
            uint k = m.ReadU32(key), selected = m.ReadU32(screen + 8);
            const uint up = 0x200, down = 0x400, left = 0x800, right = 0x1000, back = 0x10;
            bool confirm = k is 2 or 0x2000;
            if (k <= 1) return true;
            if (focus == Focus.Stock)
            {
                if (k == up && selected == 0) focus = Focus.Driving;
                else if (k == down && selected == 5) focus = Focus.Unlocks;
                else return true;
            }
            else if (focus is Focus.Unlocks or Focus.Driving)
            {
                if (confirm)
                {
                    if (focus == Focus.Unlocks) { all = UnlockAll; focus = Focus.UnlockChoices; }
                    else { drivingChoice = 0; focus = Focus.DrivingOptions; }
                    ticker = 14;
                }
                else if (k == down && focus == Focus.Unlocks) focus = Focus.Driving;
                else if (k == up && focus == Focus.Driving) focus = Focus.Unlocks;
                else if (k is up or down or back)
                {
                    m.WriteU32(screen + 8, k == up ? 5u : 0u);
                    focus = Focus.Stock;
                }
            }
            else if (focus == Focus.DrivingOptions)
            {
                if (k is up or down) drivingChoice = (drivingChoice + (k == up ? 2 : 1)) % 3;
                else if (k == back || confirm && drivingChoice == 2) focus = Focus.Driving;
                else if (confirm || k is left or right)
                {
                    if (drivingChoice == 0)
                        Save(nameof(HostWindow.GraphicsOptions.ModernDriving), !HostWindow.GraphicsOptions.ModernDriving);
                    else if (drivingChoice == 1)
                        Save(nameof(HostWindow.GraphicsOptions.StartChaseCamera), !HostWindow.GraphicsOptions.StartChaseCamera);
                }
            }
            else if (k is up or down) all = !all;
            else if (confirm || k == back)
            {
                if (k != back && UnlockAll != all) Save(UnlockKey, all);
                focus = Focus.Unlocks;
            }
            m.WriteU32(key, 1);
            result = k switch { up => 3u, left => 5u, right => 6u, _ => 4u };
            return true;
        }
        // A normal range query must reach the native hook once per draw
        // to close Display and LAN when their screens are no longer active.
        if (stack == 0) { result = ExtraRows; return false; }
        bool active = focus switch
        {
            Focus.Unlocks => row == 6,
            Focus.Driving => row == 7,
            Focus.UnlockChoices => (row == 1) == all,
            Focus.DrivingOptions => row == (drivingChoice switch { 0 => 1u, 1 => 3u, _ => 4u }),
            _ => false
        };
        bool driving = focus == Focus.DrivingOptions;
        // The original row renderer draws arrows around the measured value.
        bool arrows = driving && active && row != 4;
        if (row == 6) ticker = !active && ticker < 16 ? 14u : (ticker + (active ? 163u : 161u)) % 165;
        m.WriteU32(stack + 0x10, active ? 128u : 0u);
        m.WriteU32(stack + 0x14, arrows ? 1u : 0u);
        m.WriteU32(stack + 0x18, 0);
        m.WriteU32(stack + 0x1C, row == 6 ? ticker : 14);
        m.WriteU32(stack + 0x20, 10 | ((43 + row * 18) << 16));
        m.WriteU32(stack + 0x24, 115 | (11 << 16));
        if (!driving && focus != Focus.UnlockChoices && row < 6)
        {
            uint item = m.ReadU32(screen + 16 + row * 4);
            result = (m.ReadU32(item) & 1) != 0 ? uint.MaxValue : ids[(int)row];
            return true;
        }
        string label = focus switch
        {
            Focus.UnlockChoices => row == 1 ? "ALL" : "CAREER",
            Focus.DrivingOptions => row switch
            {
                0 => "GAMEPAD",
                1 => HostWindow.GraphicsOptions.ModernDriving ? "MODERN" : "CLASSIC",
                2 => "START VIEW",
                3 => HostWindow.GraphicsOptions.StartChaseCamera ? "CHASE" : "ORIGINAL",
                _ => "BACK"
            },
            _ => row == 6 ? "UNLOCKS" : "DRIVING"
        };
        for (int i = 0; i < label.Length; ++i) m.WriteU8(stack + 0x28 + (uint)i, (byte)label[i]);
        m.WriteU8(stack + 0x28 + (uint)label.Length, 0);
        result = 0x4C414E;
        return true;
    }

    private static uint ExtraRows => focus switch
    {
        Focus.Unlocks or Focus.Driving => 0x10800u,
        Focus.UnlockChoices => 0x10200u,
        // 0x10500 is reserved for the LAN entry and four stock items.
        Focus.DrivingOptions => 0x30500u,
        _ => 0x806u
    };
}

internal static class Driving
{
    // A wall can move the chase camera sideways and back on consecutive
    // simulation ticks. Filter the aim in the temporary view only. Do not
    // move the collision-tested eye or feed the result back into the car.
    internal struct ChaseAim
    {
        private Vector2 _last, _older;
        private bool _initialized;
        private int _release;

        internal Vector2 Correction(Vector2 angles, bool wall)
        {
            const float rad = MathF.PI / 180f;
            float Wrap(float angle) => MathF.IEEERemainder(angle, MathF.Tau);
            var previous = _last - angles;
            previous.X = Wrap(previous.X);
            if (!_initialized || previous.LengthSquared() > (45 * rad) * (45 * rad))
            {
                _initialized = true;
                _last = _older = angles;
                _release = 0;
                return default;
            }

            var prior = _older - angles;
            prior.X = Wrap(prior.X);
            _older = _last;
            _last = angles;
            if (wall) _release = 3;
            if (_release == 0) return default;
            --_release;
            // Three raw 64 Hz samples, weights 1:2:1. Limit tracking error
            // when very close to the car. No smoothing on the open road.
            var offset = (prior + 2 * previous) * .25f;
            const float limit = 10 * rad;
            return offset.LengthSquared() > limit * limit ? Vector2.Normalize(offset) * limit : offset;
        }
    }

    private struct ChaseView
    {
        internal ChaseAim Aim;
        internal uint Frame, Anchor, View;
        internal int Mode;
        internal Vector3 Requested;
    }

    private static readonly ChaseView[] Chase = new ChaseView[2];
    private static uint _frame;
    internal static void BeginViewFrame() => ++_frame;
    internal static void ClearViews() => Array.Clear(Chase);

    private static void StabilizeAim(IMemory m, uint player, uint view)
    {
        if (player >= Chase.Length) return;
        ref var state = ref Chase[player];
        if (state.View != view || state.Frame != _frame || state.Anchor == 0) return;
        state.View = 0;
        var eye = ReadVector(m, view);
        var delta = eye - state.Requested;
        // Vertical ground clearance alone must not damp bumps or body roll.
        bool wall = delta.X != 0 || delta.Z != 0;
        var forward = ReadVector(m, view + 36);
        var angles = new Vector2(MathF.Atan2(forward.X, forward.Z),
            MathF.Atan2(forward.Y, MathF.Sqrt(forward.X * forward.X + forward.Z * forward.Z)));
        var adjust = state.Aim.Correction(angles, wall);
        if (adjust == Vector2.Zero) return;
        var rotation = Matrix4x4.CreateRotationY(-angles.X) *
                       Matrix4x4.CreateRotationX(-adjust.Y) *
                       Matrix4x4.CreateRotationY(angles.X + adjust.X);
        for (uint row = view + 12; row <= view + 36; row += 12)
            WriteVector(m, row, Vector3.TransformNormal(ReadVector(m, row), rotation));
    }

    private static float Axis(byte value)
    {
        int delta = value - 128;
        const int deadZone = 15;
        int magnitude = Math.Abs(delta) - deadZone;
        if (magnitude <= 0) return 0;
        return Math.Sign(delta) * magnitude / (float)((delta < 0 ? 128 : 127) - deadZone);
    }

    // Apply steering while the game is sampling live input, before the queue and recorder.
    public static uint Steering(uint original, uint player)
    {
        float axis = Axis(player == 0 ? Controller.LeftX : Controller.LeftX2);
        if (axis == 0) return original;
        int steer = (int)MathF.Round(axis * 127);
        return unchecked((byte)steer);
    }

    private static Vector3 ReadVector(IMemory m, uint address) => new(
        (int)m.ReadU32(address), (int)m.ReadU32(address + 4), (int)m.ReadU32(address + 8));

    private static void WriteVector(IMemory m, uint address, Vector3 v)
    {
        m.WriteU32(address, unchecked((uint)(int)MathF.Round(v.X)));
        m.WriteU32(address + 4, unchecked((uint)(int)MathF.Round(v.Y)));
        m.WriteU32(address + 8, unchecked((uint)(int)MathF.Round(v.Z)));
    }

    private static float LookYaw(IMemory m, uint player, float carYawOffset = 0)
    {
        // The game's look-back button already turns the camera.
        if (player >= 2 || m.ReadU32(0x8013e508u + 4 * player) != 0) return 0;

        var stick = Controller.RightStick((int)player);
        int x = stick.X - 128;
        int y = 128 - stick.Y;
        if (m.ReadU32(0x801144d0) != 0) x = -x;
        const int deadZone = 21;
        return x * x + y * y > deadZone * deadZone
            ? MathF.IEEERemainder(MathF.Atan2(x, y) + carYawOffset, MathF.Tau)
            : 0;
    }

    // Move the chase camera before the original wall, ground and target tracking code.
    public static void Orbit(IMemory m, uint player, uint camera, uint view)
    {
        int mode = m.ReadU16(camera + 0x70);
        if (mode is < 2 or > 7) return;
        uint anchor = m.ReadU32(camera);
        if (anchor == 0) return;
        var center = ReadVector(m, anchor + 0xa0);
        var arm = ReadVector(m, view) - center;
        // The stock chase camera lags behind the body's heading during a turn or skid.
        var forward = ReadVector(m, anchor + 0x108);
        float carYawOffset = MathF.Atan2(arm.X * forward.Z - arm.Z * forward.X,
                                         -arm.X * forward.X - arm.Z * forward.Z);
        float yaw = LookYaw(m, player, carYawOffset);
        if (player < Chase.Length)
        {
            ref var state = ref Chase[player];
            if (yaw != 0 || m.ReadU32(0x8013e508u + 4 * player) != 0 ||
                (m.ReadU32(camera + 0x74) & 0x18) != 0x18)
                state = default;
            else
            {
                var requested = ReadVector(m, view);
                if (state.Frame + 1 != _frame || state.Anchor != anchor || state.Mode != mode ||
                    Vector3.DistanceSquared(requested, state.Requested) > 4f * 65536 * 65536)
                    state.Aim = default;
                state.Frame = _frame;
                state.Anchor = anchor;
                state.Mode = mode;
                state.View = view;
                state.Requested = requested;
            }
        }
        if (yaw == 0) return;
        var (sin, cos) = MathF.SinCos(yaw);
        m.WriteU32(view, unchecked((uint)(int)MathF.Round(center.X + arm.X * cos + arm.Z * sin)));
        m.WriteU32(view + 8, unchecked((uint)(int)MathF.Round(center.Z + arm.Z * cos - arm.X * sin)));
    }

    // Bumper and cockpit views pivot at the driver's eye. Rotate before mirror/aspect transforms.
    public static void LookFromCar(IMemory m, uint player, uint camera, uint view)
    {
        if (m.ReadU16(camera + 0x70) > 1)
        {
            StabilizeAim(m, player, view);
            return;
        }
        float yaw = LookYaw(m, player);
        if (yaw == 0) return;
        var right = ReadVector(m, view + 12);
        var forward = ReadVector(m, view + 36);
        var (sin, cos) = MathF.SinCos(yaw);
        WriteVector(m, view + 12, right * cos - forward * sin);
        WriteVector(m, view + 36, forward * cos + right * sin);
    }
}
