using RecompOne.Runtime.Context;
using RecompOne.Runtime.Hardware;
using RecompOne.Runtime.Hle;
using RecompOne.Runtime.Memory;
using RecompOne.Runtime.Sdk;

using var pads = new VirtualPads();
var ram = new PSMemory();
var cpu = new CpuContext();

void Check(bool pass, string message)
{
    if (!pass) throw new Exception(message);
}
void Expect(int first, int second)
{
    LibPad.Refresh(ram);
    pads.Pump();
    pads.Check(first, second);
}
void Bind(uint port, uint address, uint map, uint length = 2)
{
    cpu.A0 = port;
    cpu.A1 = address;
    cpu.A2 = length;
    LibPad.PadSetAct(cpu, ram);
    Check(cpu.V0 == 1, "Actuator buffer registration failed");
    cpu.A1 = map;
    cpu.A2 = 0; // The alignment API does not take a length.
    LibPad.PadSetActAlign(cpu, ram);
    Check(cpu.V0 == 1, "Actuator mapping failed");
}

Controller.Connected2 = true;
cpu.A0 = 0x80001000;
cpu.A1 = 0x80002000;
LibPad.PadInitDirect(cpu, ram);
cpu.A0 = 0;
cpu.A1 = 4;
cpu.A2 = uint.MaxValue;
LibPad.PadInfoMode(cpu, ram);
Check(cpu.V0 == 2, "Missing controller modes");
cpu.A1 = 1;
LibPad.PadSetMainMode(cpu, ram);
ram.LoadBytes(0x3000, [0, 1, 255, 255, 255, 255]);
ram.LoadBytes(0x3010, [1, 0, 255, 255, 255, 255]);
ram.LoadBytes(0x3020, [255, 255, 255, 255, 255, 255]);
Bind(0, 0x80121056, 0x3000);
Bind(16, 0x8012105e, 0x3010);
Expect(0, 0);
Check(ram.ReadU8(0x1001) == 0x73 && ram.ReadU8(0x2001) == 0x41, "Port modes leaked");
ram.WriteU16(0x80121056, 0x8001);
ram.WriteU16(0x8012105e, 0x00fa);
Expect(256 + 128, 250);
pads.Focus(false);
pads.Check(0, 0);
Expect(0, 0);
pads.Focus(true);
Expect(256 + 128, 250);
Thread.Sleep(230); // Stop refreshing the guest buffers to simulate a stalled game.
pads.Pump();
pads.Check(0, 0);
Expect(256 + 128, 250);
ram.WriteU16(0x80121056, 0);
ram.WriteU16(0x8012105e, 0x0100);
Expect(0, 256);
Controller.Connected2 = false;
Expect(0, 0);
Bind(0, 0x5000, 0x3000, 1);
ram.WriteU16(0x5000, 0xff01);
Expect(256, 0);
cpu.A1 = 0x3020;
LibPad.PadSetActAlign(cpu, ram);
Expect(0, 0);
Bind(0, 0x5000, 0x3000);
Expect(511, 0);
LibPad.PadStopCom(cpu, ram);
Expect(0, 0);
Bind(0, 0x5000, 0x3000);
Display.EndRace();
Expect(0, 0);
cpu.A1 = 0x1f801000;
cpu.A2 = 2;
LibPad.PadSetAct(cpu, ram);
Check(cpu.V0 == 0, "Unexpected registration outside RAM");
Expect(0, 0);
Bind(0, 0x5000, 0x3000);
Expect(511, 0);
pads.Shutdown();
pads.Check(0, 0);
Console.WriteLine("PASS SDL rumble on two virtual controllers, modes, focus, expiry, stops and bounds");
