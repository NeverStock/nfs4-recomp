using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using RecompOne.Runtime.Config;
using RecompOne.Runtime.Host;
using RecompOne.Runtime.Host.Window;

namespace Nfs4Port;

// GAME SETUP owns all navigation, rendering and confirmation. This provider
// supplies the same actions and state as the two handhelds (shared/update/menu.hpp).
internal static class GameUpdates
{
    private const string Preference = "CheckForUpdates";
    private enum State : uint { Idle, Checking, Current, Available, Downloading, Installed,
                                Unavailable, Unpublished, StorageError }
    private static State state;
    private static bool automatic;
    private static int percent;
    private static readonly string CurrentVersion = UpdateFeed.Installed.ToString(3);
    private static string version = CurrentVersion;
    private static UpdateFeed.Offer offer;
    private static Task<UpdateFeed.Offer> check;
    private static Task<string> download;
    private static CancellationTokenSource cancel;

    [DllImport("nfs4-renderer", CallingConvention = CallingConvention.Cdecl)]
    private static extern unsafe void nfs4_set_update_provider(delegate* unmanaged[Cdecl]<int,byte*,uint> callback);

    internal static unsafe void Register()
    {
        automatic = ConfigManager.View.GetBool(Preference,true);
        if (UpdateInstaller.TakeError() is { } receipt)
        {
            Console.Error.WriteLine("[Updates] " + receipt);
            state = State.StorageError;
        }
        try { nfs4_set_update_provider(&Query); }
        catch (Exception error) when (error is EntryPointNotFoundException or DllNotFoundException or BadImageFormatException)
        {
            Console.Error.WriteLine("[Updates] Missing menu provider. " + error.Message);
        }
    }

    private static void Toggle()
    {
        bool next = !automatic;
        GpuJobs.Run(() =>
        {
            ConfigManager.View.SetBool(Preference,next);
            try { ConfigManager.SaveView(PanelManager.Panels); }
            catch
            {
                ConfigManager.View.SetBool(Preference,automatic);
                throw;
            }
        });
        automatic = next;
        Console.WriteLine("[Updates] Automatic checks " + (automatic ? "enabled" : "disabled"));
    }

    private static void Check()
    {
        cancel = new();
        var token = cancel.Token;
        offer = null;
        version = CurrentVersion;
        check = Task.Run(() => UpdateFeed.Check(token));
        state = State.Checking;
        Console.WriteLine("[Updates] Checking GitHub Releases");
    }

    private static void StartDownload()
    {
        cancel = new();
        var token = cancel.Token;
        percent = 0;
        download = Task.Run(() => UpdateFeed.Download(offer,n => Volatile.Write(ref percent,n),token));
        state = State.Downloading;
    }

    private static void Complete()
    {
        if (check is { IsCompleted:true })
        {
            try
            {
                offer = check.GetAwaiter().GetResult();
                cancel.Token.ThrowIfCancellationRequested();
                state = offer == null ? State.Current : State.Available;
                if (offer != null) version = offer.Release.ToString(3);
            }
            catch (Exception ex)
            {
                state = ex switch
                {
                    OperationCanceledException when cancel.IsCancellationRequested => State.Idle,
                    HttpRequestException { StatusCode:System.Net.HttpStatusCode.NotFound } => State.Unpublished,
                    _ => State.Unavailable
                };
            }
            finally { check = null; cancel.Dispose(); }
            Console.WriteLine($"[Updates] {state}");
        }
        if (download is { IsCompleted:true })
        {
            string stage = null;
            try
            {
                stage = download.GetAwaiter().GetResult();
                cancel.Token.ThrowIfCancellationRequested();
                UpdateInstaller.Launch(stage);
                state = State.Installed;
                HostWindow.ExitRequested = true;
            }
            catch (Exception ex)
            {
                if (stage != null) UpdateInstaller.Discard(stage);
                state = cancel.IsCancellationRequested ? State.Available :
                    ex is HttpRequestException or OperationCanceledException or InvalidDataException ? State.Unavailable : State.StorageError;
                if (state != State.Available) version = CurrentVersion;
                Console.Error.WriteLine($"[Updates] {ex.GetBaseException().Message}");
            }
            finally { download = null; cancel.Dispose(); }
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static unsafe uint Query(int action, byte* output)
    {
        try
        {
            // Process actions against the state that the user actually saw.
            // Poll only after interpreting input to avoid accepting a check
            // that completed while the user was pressing Cancel.
            if (check != null || download != null)
            {
                if (action == 4) cancel.Cancel();
                Complete();
            }
            else if (state != State.Installed)
            {
                switch (action)
                {
                    case 1: Toggle(); break;
                    case 2: Check(); break;
                    case 3 when state == State.Available && offer != null: StartDownload(); break;
                    case 5 when automatic && state == State.Idle: Check(); break;
                }
            }
            var buffer = new Span<byte>(output,32);
            int n = Encoding.ASCII.GetBytes(version,buffer[..31]);
            buffer[n] = 0;
            uint progress = state == State.Downloading ? (uint)Volatile.Read(ref percent) : 0;
            return (uint)state | (automatic ? 256u : 0u) | progress << 16;
        }
        catch (Exception ex)
        {
            Console.Error.WriteLine($"[Updates] {ex.GetBaseException().Message}");
            state = State.StorageError;
            return (uint)state | (automatic ? 256u : 0u);
        }
    }
}
