using Nfs4Port;
using RecompOne.Runtime.Hardware;
using RecompOne.Runtime.Host;
using RecompOne.Runtime.Memory;

internal static class RaceControlsChecks
{
    public static void Run()
    {
        var memory = new PSMemory();
        const uint map = RaceControls.Map, flags = 0x8013e4ff;
        static byte Button(DriveAction action) => (byte)(1 << (int)action);
        static void Require(bool ok, string message)
        {
            if (!ok) throw new InvalidOperationException(message);
        }
        foreach (uint port in new uint[] { 0, 1 })
        {
            uint address = map + RaceControls.Stride * port;
            uint state = flags + port * 4;
            RaceControls Capture(DrivingPad pad) => port == 0 ? new(pad, default) : new(default, pad);
            var sample = new DrivingPad(0, 0, 172, 83, true);
            var controls = Capture(sample);
            memory.WriteU8(state, 0x7f);
            memory.WriteU8(state - 3, 29);
            foreach (var (gas, brake) in new (uint, uint)[] { (0x400002, 0x800002), (0x800002, 0x400002), (1, 1) })
            {
                memory.WriteU32(address + 16, gas);
                memory.WriteU32(address + 20, brake);
                controls.Pedals(memory, port, state);
                Require(memory.ReadU8(state - 2) == 172 && memory.ReadU8(state - 1) == 83 &&
                    memory.ReadU8(state) == 0x7f && memory.ReadU8(state - 3) == 29, "Pedal isolation");
                Capture(sample with { Keys = Controller.Cross }).Pedals(memory, port, state);
                Require(memory.ReadU8(state - 2) == (gas == 0x400002 ? 255 : 172) &&
                    memory.ReadU8(state - 1) == (brake == 0x400002 ? 255 : 83), "Keyboard pedal fallback");
            }
            foreach (var (slot, action) in new (int, DriveAction)[] {
                (0, DriveAction.PoliceMenu), (6, DriveAction.Handbrake), (24, DriveAction.Camera),
                (25, DriveAction.ShiftUp), (26, DriveAction.ShiftDown), (40, DriveAction.Camera),
                (45, DriveAction.ShiftDown), (46, DriveAction.Handbrake), (47, DriveAction.Camera),
                (-1, DriveAction.LookBehind) })
            {
                uint binding = slot < 0 ? RaceControls.Look + 4 * port : address + 4u * (uint)slot;
                var pressed = Capture(sample with { Buttons = Button(action) });
                Require(pressed.Button(memory, binding, 0) == 255 && controls.Button(memory, binding, 255) == 0,
                    $"Wrong mapping for action {slot}");
            }
            Require(controls.Button(memory, map + 2 * RaceControls.Stride, 211) == 211 &&
                controls.Button(memory, RaceControls.Look + 4 * (1 - port), 255) == 255 &&
                default(RaceControls).Button(memory, address, 128) == 128, "Pause, replay or disconnected pad affected");
        }
        memory.WriteU32(0x8013e510, 1);
        memory.WriteU32(map + 45 * 4, 0x800002);
        var radio = new RaceControls(new(0, Button(DriveAction.ShiftDown), 0, 91, true), default);
        Require(radio.Button(memory, map + 45 * 4, 0) == 255 &&
            radio.Button(memory, map + 26 * 4, 255) == 0, "Calling backup shifted gears");
        radio.Pedals(memory, 0, flags);
        Require(memory.ReadU8(flags - 2) == 0 && memory.ReadU8(flags - 1) == 91, "Radio froze pedals");
        Console.WriteLine("Verified race bindings, simultaneous pedals, radio commands and both player slots.");
    }
}
