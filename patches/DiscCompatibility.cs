using System.Security.Cryptography;
using System.Text.Json;
using RecompOne.Runtime.Cdrom;

namespace Nfs4Port;

internal static class DiscCompatibility
{
    internal const string Prompt = "Select the US PlayStation disc (SLUS-00826) for Need for Speed: High Stakes. " +
        "Choose the CUE beside its BIN, or a lossless CHD.";
    private const int Sectors = 311720, SectorSize = 2352;
    private const string WrongSize = "Unexpected disc size. The original BIN must be exactly 733,165,440 bytes.";
    private const string WrongImage = "Disc checksum mismatch. Use an unmodified US disc (SLUS-00826) or make a new dump.";
    private static readonly byte[] Expected = ReadReference();

    private static byte[] ReadReference()
    {
        using var input = typeof(DiscCompatibility).Assembly.GetManifestResourceStream("disc-reference");
        using var info = JsonDocument.Parse(input);
        return Convert.FromHexString(info.RootElement.GetProperty("original").GetProperty("sha1").GetString());
    }

    internal static string Validate(string path)
    {
        try
        {
            if (string.IsNullOrWhiteSpace(path) || !File.Exists(path)) return "Disc image not found.";
            if (Path.GetExtension(path).Equals(".cue", StringComparison.OrdinalIgnoreCase) &&
                new FileInfo(path).Length > 1024 * 1024) return "Choose a CUE sheet, not the BIN itself.";
            using var image = DiscImage.Open(path);
            if (image.Tracks is not [{ Number: 1, Kind: DiscTrackKind.Data, StartLba: 0, SectorSize: SectorSize }])
                return "Expected a single data track starting at sector 0 (MODE2/2352).";
            if (image.DataSectors != Sectors) return WrongSize;

            if (image is CueBinImage cue)
            {
                if (!cue.DataTrackMode.Equals("MODE2/2352", StringComparison.OrdinalIgnoreCase))
                    return "The CUE must describe a MODE2/2352 data track.";
                using var bin = File.OpenRead(cue.DataFilePath);
                if (bin.Length != (long)Sectors * SectorSize) return WrongSize;
                if (!SHA1.HashData(bin).AsSpan().SequenceEqual(Expected)) return WrongImage;
            }
            else if (image is ChdImage chd)
            {
                if (!CheckChd(path, chd)) return WrongImage;
            }
            else return Prompt;
            Console.WriteLine($"[Disc] Verified US SLUS-00826 ({image.Format})");
            return null;
        }
        catch (FileNotFoundException)
        {
            return "The BIN named in the CUE is missing. Check its file name and location.";
        }
        catch (Exception e) when (e is not OutOfMemoryException)
        {
            Console.Error.WriteLine($"[Disc] {e.Message}");
            return "Cannot read this image. Check the CUE and BIN files or use a supported CHD v5.";
        }
    }

    private static bool CheckChd(string path, ChdImage chd)
    {
        // Avoid decoding the entire disc on every boot. Bind a successful
        // result to the exact compressed file and the expected raw digest.
        const string cache = "disc-chd.verified";
        using var input = File.OpenRead(path);
        var key = Convert.ToHexString(Expected) + " " + Convert.ToHexString(SHA256.HashData(input));
        try
        {
            if (File.Exists(cache) && File.ReadAllText(cache) == key) return true;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }

        using var raw = IncrementalHash.CreateHash(HashAlgorithmName.SHA1);
        for (int lba = 0; lba < Sectors; ++lba)
            raw.AppendData(chd.RawSectorSpan(lba));
        if (!raw.GetHashAndReset().AsSpan().SequenceEqual(Expected)) return false;
        try
        {
            if (Path.GetFullPath(cache) != Path.GetFullPath(path))
            {
                var temp = Path.GetRandomFileName();
                try
                {
                    File.WriteAllText(temp, key);
                    File.Move(temp, cache, true);
                }
                finally { File.Delete(temp); }
            }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        return true;
    }
}
