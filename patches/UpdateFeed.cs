using System.Globalization;
using System.Net;
using System.Security.Cryptography;
using System.Text;

namespace Nfs4Port;

internal static class UpdateFeed
{
    private const string Releases = "https://github.com/NeverStock/nfs4-recomp/releases/";
    private const int MaxManifest = 4096, MaxPackage = 512 * 1024 * 1024;
    private static readonly string Platform = OperatingSystem.IsWindows() ? "win-x64" :
        OperatingSystem.IsMacOS() ? "osx-arm64" : "linux-x64";
    internal static readonly Version Installed = Version.Parse(typeof(UpdateFeed).Assembly.GetName().Version.ToString(3));
    private static readonly HttpClient Client = new(new HttpClientHandler { AllowAutoRedirect = false })
    {
        Timeout = Timeout.InfiniteTimeSpan
    };

    internal sealed record Offer(Version Release, int Size, byte[] Sha256, byte[] Manifest);

    private static ECParameters ReadKey()
    {
        using var input = typeof(UpdateFeed).Assembly.GetManifestResourceStream("update-key");
        using var reader = new StreamReader(input);
        string header = reader.ReadToEnd();
        if (!header.Contains($"#define NFS4_RELEASE_VERSION \"{Installed}\"", StringComparison.Ordinal))
            throw new InvalidDataException("Mismatched release header.");
        string key = header.Split("#define NFS4_SIGNER_HEX \"")[1].Split('"')[0];
        if (key.Length != 128) throw new InvalidDataException();
        return new ECParameters { Curve = ECCurve.NamedCurves.nistP256,
            Q = new ECPoint { X = Convert.FromHexString(key[..64]), Y = Convert.FromHexString(key[64..]) } };
    }

    private static Offer Parse(byte[] bytes) => Parse(bytes, ReadKey(), Platform);

    // Never accept a download URL from the server. Only a signed release tag,
    // platform identifier, exact size and file digest enter the update decision.
    internal static Offer Parse(byte[] bytes, ECParameters key, string platform)
    {
        const int trailer = 10 + 128 + 1;
        if (bytes.Length <= trailer || bytes.Length > MaxManifest || bytes.AsSpan().Contains((byte)0) || bytes[^1] != '\n' ||
            bytes[^(trailer+1)] != '\n' || !bytes.AsSpan(bytes.Length-trailer,10).SequenceEqual("signature "u8))
            throw new InvalidDataException();
        using var verifier = ECDsa.Create(key);
        if (bytes.AsSpan(bytes.Length-129,128).IndexOfAnyInRange((byte)'A',(byte)'F') >= 0)
            throw new InvalidDataException("Non-canonical signature.");
        var signature = Convert.FromHexString(Encoding.ASCII.GetString(bytes,bytes.Length-129,128));
        if (!verifier.VerifyData(bytes.AsSpan(0,bytes.Length-trailer),signature,HashAlgorithmName.SHA256,
            DSASignatureFormat.IeeeP1363FixedFieldConcatenation))
            throw new InvalidDataException("Untrusted update manifest.");
        string[] lines = Encoding.ASCII.GetString(bytes,0,bytes.Length-trailer-1).Split('\n');
        const string prefix = "NFS4-UPDATE-1 ";
        if (!lines[0].StartsWith(prefix, StringComparison.Ordinal) ||
            !Version.TryParse(lines[0][prefix.Length..], out var version) ||
            version.Build < 0 || version.Revision >= 0 || version.Major > 99999 || version.Minor > 99999 ||
            version.Build > 99999 || lines[0] != prefix + version.ToString(3))
            throw new InvalidDataException("Invalid release tag.");
        Offer found = null;
        var seen = new HashSet<string>(StringComparer.Ordinal);
        foreach (string row in lines.Skip(1))
        {
            string[] fields = row.Split(' ');
            if (fields.Length != 3 || fields[0].Length == 0 || !seen.Add(fields[0]) ||
                !int.TryParse(fields[1],NumberStyles.None,CultureInfo.InvariantCulture,out int size) ||
                size <= 0 || size > MaxPackage || fields[1][0] == '0' || fields[2].Length != 64 ||
                fields[2].AsSpan().IndexOfAnyInRange('A','F') >= 0 ||
                (fields[0] == platform && (platform is "switch" or "vita") && size > 64 * 1024 * 1024))
                throw new InvalidDataException("Invalid release asset.");
            var digest = Convert.FromHexString(fields[2]);
            if (fields[0] == platform) found = new(version,size,digest,bytes);
        }
        return found ?? throw new InvalidDataException("No release for this platform.");
    }

    private static async Task<HttpResponseMessage> Get(string url, CancellationToken token)
    {
        Uri address = new(url);
        for (int i=0;i<6;i++)
        {
            if (address.Scheme != Uri.UriSchemeHttps || !address.IsDefaultPort || address.UserInfo.Length != 0 ||
                (address.Host != "github.com" && !address.Host.EndsWith(".githubusercontent.com",StringComparison.Ordinal)))
                throw new InvalidDataException("Unexpected update host.");
            using var request = new HttpRequestMessage(HttpMethod.Get,address);
            request.Headers.UserAgent.ParseAdd($"NFS4-Recomp/{Installed}");
            var response = await Client.SendAsync(request,HttpCompletionOption.ResponseHeadersRead,token);
            if (response.StatusCode == HttpStatusCode.OK) return response;
            using (response)
            {
                if ((int)response.StatusCode is not (301 or 302 or 303 or 307 or 308) || response.Headers.Location == null)
                    throw new HttpRequestException("Release unavailable.",null,response.StatusCode);
                address = new Uri(address,response.Headers.Location);
            }
        }
        throw new HttpRequestException("Too many redirects.");
    }

    internal static async Task<Offer> Check(CancellationToken token)
    {
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(token);
        timeout.CancelAfter(TimeSpan.FromSeconds(10));
        using var response = await Get(Releases+"latest/download/nfs4-updates.txt",timeout.Token);
        using var stream = await response.Content.ReadAsStreamAsync(timeout.Token);
        byte[] bytes = new byte[MaxManifest+1];
        int count = await stream.ReadAtLeastAsync(bytes,bytes.Length,false,timeout.Token);
        var offer = Parse(bytes[..count]);
        return offer.Release > Installed ? offer : null;
    }

    internal static async Task<string> Download(Offer offer, Action<int> progress, CancellationToken token)
    {
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(token);
        timeout.CancelAfter(TimeSpan.FromMinutes(10));
        using var response = await Get($"{Releases}download/v{offer.Release}/NFS4-{Platform}.zip",timeout.Token);
        if (response.Content.Headers.ContentLength is long size && size != offer.Size) throw new InvalidDataException();
        string stage = UpdateInstaller.StagingDirectory();
        try
        {
            await File.WriteAllBytesAsync(Path.Combine(stage,"nfs4-updates.txt"),offer.Manifest,timeout.Token);
            using var source = await response.Content.ReadAsStreamAsync(timeout.Token);
            using (var output = new FileStream(Path.Combine(stage,"package.zip"),FileMode.CreateNew,FileAccess.Write,
                FileShare.None,65536,FileOptions.Asynchronous))
            {
                byte[] chunk = new byte[65536];
                int total=0;
                while (true)
                {
                    int n = await source.ReadAsync(chunk,timeout.Token);
                    if (n==0) break;
                    if (n>offer.Size-total) throw new InvalidDataException();
                    await output.WriteAsync(chunk.AsMemory(0,n),timeout.Token);
                    total+=n;
                    progress((int)(100L*total/offer.Size));
                }
                if (total!=offer.Size) throw new InvalidDataException();
                output.Flush(true);
            }
            VerifyStaged(stage);
            token.ThrowIfCancellationRequested();
            return stage;
        }
        catch { UpdateInstaller.Discard(stage); throw; }
    }

    internal static string VerifyStaged(string stage)
    {
        var path = Path.Combine(stage,"nfs4-updates.txt");
        if (new FileInfo(path).Length > MaxManifest) throw new InvalidDataException();
        var offer = Parse(File.ReadAllBytes(path));
        using var file = File.OpenRead(Path.Combine(stage,"package.zip"));
        if (offer.Release <= Installed || file.Length != offer.Size ||
            !CryptographicOperations.FixedTimeEquals(SHA256.HashData(file),offer.Sha256))
            throw new InvalidDataException("Invalid or outdated package.");
        return offer.Release.ToString(3);
    }
}
