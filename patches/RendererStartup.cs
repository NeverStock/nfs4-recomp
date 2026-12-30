using RecompOne.Runtime.Hle;

namespace Nfs4Port;

internal readonly record struct LaunchOptions(string DiscPath, string Network)
{
    public static LaunchOptions Parse(string[] args)
    {
        bool rendererSpecified = false;
        string discPath = null;
        string network = null;
        bool options = true;

        for (int i = 0; i < args.Length; i++)
        {
            string arg = args[i];
            if (options && arg == "--")
            {
                options = false;
                continue;
            }

            if (options && (arg == "--renderer" || arg.StartsWith("--renderer=", StringComparison.Ordinal)))
            {
                // Older launch scripts pass --renderer native explicitly.
                if (rendererSpecified) throw new ArgumentException("Specify --renderer only once.");
                rendererSpecified = true;
                string value = arg == "--renderer"
                    ? i + 1 < args.Length ? args[++i] : ""
                    : arg["--renderer=".Length..];
                if (!value.Equals("native", StringComparison.OrdinalIgnoreCase))
                    throw new ArgumentException("Only the native renderer is supported.");
                continue;
            }

            if (options && arg == "--lan")
            {
                if (network != null || ++i == args.Length || string.IsNullOrWhiteSpace(args[i]) || args[i].StartsWith("-"))
                    throw new ArgumentException("Expected --lan host, host@IPv4, join or IPv4.");
                network = args[i];
                continue;
            }

            if (options && arg.StartsWith("--", StringComparison.Ordinal))
                throw new ArgumentException($"Unknown option {arg}.");
            if (discPath != null) throw new ArgumentException("Specify only one disc image.");
            discPath = arg;
        }

        return new LaunchOptions(discPath, network);
    }
}

internal static class RendererStartup
{
    public static void Configure()
    {
        // On the supported disc, the menu assets precede the first music
        // archive. DCT video, music banks and STR files follow that boundary.
        RecompOne.Runtime.Sdk.LibCd.FirstStreamArchive = "ZZZZAMUS.VIV";
        GpuHle.TraceResolvedMaterials = !string.IsNullOrEmpty(Environment.GetEnvironmentVariable("NFS4_RENDER_TRACE"));
        Console.WriteLine("[Renderer] native");
    }
}
