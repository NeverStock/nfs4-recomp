using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using RecompOne.Runtime.Host;

namespace Nfs4Port;

// The front end owns navigation and uses the game's text renderer. Populate
// its fixed-size rows only when opening a page or changing a setting.
internal static unsafe class GraphicsMenu
{
    [DllImport("nfs4-renderer", CallingConvention = CallingConvention.Cdecl)]
    private static extern void nfs4_set_graphics_provider(
        delegate* unmanaged[Cdecl]<int, int, byte*, uint, uint> query);

    internal static void Register()
    {
        try { nfs4_set_graphics_provider(&Query); }
        catch (Exception error) when (error is DllNotFoundException or EntryPointNotFoundException or BadImageFormatException)
        {
            Console.Error.WriteLine("[Graphics] Native menu extension unavailable. " + error.Message);
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint Query(int index, int delta, byte* rows, uint capacity)
    {
        // Never let an exception escape through a reverse P/Invoke.
        try
        {
            string[] items = null;
            GpuJobs.Run(() => items = HostWindow.GraphicsOptions.Query(index, delta));
            if (items == null || items.Length > capacity) return 0;
            for (int i = 0; i < items.Length; i++)
            {
                Span<byte> dst = new(rows + i * 32, 32);
                int n = Encoding.ASCII.GetBytes(items[i], dst[..31]);
                dst[n] = 0;
            }
            Console.WriteLine("[Graphics] " + string.Join(", ", items));
            return (uint)items.Length;
        }
        catch (Exception error)
        {
            Console.Error.WriteLine("[Graphics] " + error.GetBaseException().Message);
            return 0;
        }
    }
}
