using System.Reflection;
using RecompOne.Runtime.Sdk;
using Silk.NET.SDL;

// Exercise the actual SDL path without a game window. Only open the two
// devices we created, even if a real controller was already connected.
internal sealed unsafe class VirtualPads : IDisposable
{
    private const BindingFlags Private = BindingFlags.NonPublic | BindingFlags.Static;
    private static readonly Type Input = typeof(LibPad).Assembly.GetType("RecompOne.Runtime.Host.InputManager", true);
    private readonly object[] _handles = new object[2];
    private readonly (ushort Low, ushort High)[] _output = new (ushort, ushort)[2];
    private readonly PfnVvUsUsI _callback;
    private bool _closed;

    public VirtualPads()
    {
        var sdl = Sdl.GetApi();
        if (sdl.InitSubSystem(Sdl.InitGamecontroller) != 0) throw new Exception(sdl.GetErrorS());
        Input.GetField("_sdl", Private).SetValue(null, sdl);
        _callback = PfnVvUsUsI.From((void* user, ushort low, ushort high) =>
        {
            _output[(int)(nint)user] = (low, high);
            return 0;
        });
        for (int i = 0; i < 2; i++)
        {
            var desc = new VirtualJoystickDesc
            {
                Version = 1, Type = (ushort)JoystickType.Gamecontroller, Naxes = 6, Nbuttons = 16,
                Userdata = (void*)(nint)i, Rumble = _callback
            };
            int index = sdl.JoystickAttachVirtualEx(&desc);
            if (index < 0 || sdl.JoystickIsVirtual(index) != SdlBool.True) throw new Exception(sdl.GetErrorS());
            var pad = sdl.GameControllerOpen(index);
            if (pad == null) throw new Exception(sdl.GetErrorS());
            _handles[i] = Pointer.Box(pad, typeof(GameController*));
            Input.GetField("_pad" + i, Private).SetValue(null, _handles[i]);
        }
    }

    public void Focus(bool focused) => Input.GetMethod("SetFocus").Invoke(null, [focused]);

    public void Pump()
    {
        for (int i = 0; i < 2; i++)
            Input.GetMethod("PumpRumble", Private).Invoke(null, [i, _handles[i]]);
    }

    public void Check(int first, int second)
    {
        for (int i = 0; i < 2; i++)
        {
            int value = i == 0 ? first : second;
            var expected = ((value & 255) * 257, (value & 256) != 0 ? 65535 : 0);
            if (_output[i] != expected)
                throw new Exception($"P{i+1} expected {expected}, got {_output[i]}");
        }
    }

    public void Shutdown()
    {
        if (_closed) return;
        Input.GetMethod("Shutdown").Invoke(null, null);
        _closed = true;
    }

    public void Dispose()
    {
        Shutdown();
        _callback.Dispose();
    }
}
