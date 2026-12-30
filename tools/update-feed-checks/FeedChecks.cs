using System.Diagnostics;
using System.Security.Cryptography;
using System.Text;

namespace Nfs4Port;

// A parser test must never reach the actual installer.
internal static class UpdateInstaller
{
    internal static string StagingDirectory() => throw new NotSupportedException();
    internal static void Discard(string _) => throw new NotSupportedException();
}

public static class FeedChecks
{
    private static string Hex(byte[] data) => Convert.ToHexStringLower(data);
    private static byte[] Text(string text) => Encoding.ASCII.GetBytes(text);
    private static bool Rejected(Exception ex) =>
        ex is InvalidDataException or FormatException or CryptographicException;

    public static void Run(ECDsa signer, string dir, string native)
    {
        var key = signer.ExportParameters(false);
        var payload = new byte[4097];
        RandomNumberGenerator.Fill(payload);
        string hash = Hex(SHA256.HashData(payload));
        string[] platforms = ["win-x64","linux-x64","osx-arm64","switch","vita"];
        string Row(string id) => $"{id} {payload.Length} {hash}\n";
        string Body(string release) => "NFS4-UPDATE-1 "+release+"\n" + string.Concat(platforms.Select(Row));
        byte[] Sign(string body, ECDsa alternate = null)
        {
            var signature = (alternate ?? signer).SignData(Text(body), HashAlgorithmName.SHA256,
                DSASignatureFormat.IeeeP1363FixedFieldConcatenation);
            return Text(body+"signature "+Hex(signature)+"\n");
        }

        int checks = 0;
        var failures = new List<string>();
        void Check(string name, byte[] manifest, string expected="Invalid", string version=null,
                   byte[] file=null, string platform="switch", bool duplicateOther=false)
        {
            ++checks;
            var actual = file ?? payload;
            File.WriteAllBytes(Path.Combine(dir,"nfs4-updates.txt"),manifest);
            File.WriteAllBytes(Path.Combine(dir,"package.zip"),actual);
            string result = "Invalid";
            try
            {
                var parsed = UpdateFeed.Parse(manifest,key,platform);
                var status = parsed.Release > UpdateFeed.Installed ? "Newer" : "Current";
                bool match = parsed.Size == actual.Length && parsed.Sha256.SequenceEqual(SHA256.HashData(actual));
                result = $"{status} {parsed.Release} {parsed.Size} {Hex(parsed.Sha256)} {(match?1:0)}";
            }
            catch (Exception e) when (Rejected(e)) { }

            string installed = null;
            try { installed = UpdateFeed.VerifyStaged(dir); }
            catch (Exception e) when (Rejected(e)) { }
            var info = new ProcessStartInfo(native) {
                WorkingDirectory=dir, UseShellExecute=false, CreateNoWindow=true,
                RedirectStandardOutput=true, ArgumentList={platform}
            };
            using var child = Process.Start(info);
            string console = child.StandardOutput.ReadToEnd().Trim();
            child.WaitForExit();
            if (child.ExitCode!=0) throw new Exception($"Native probe failed in {name}, code {child.ExitCode}.");
            bool correctFile = actual.SequenceEqual(payload);
            string wanted = expected == "Invalid" ? expected :
                $"{expected} {version} {payload.Length} {hash} {(correctFile?1:0)}";
            var desktop = duplicateOther ? "Invalid" : wanted;
            var shouldStage = !duplicateOther && expected == "Newer" && correctFile ? version : null;
            if (desktop!=result || wanted!=console || installed!=shouldStage)
                failures.Add($"{name} C# [{result}] expected [{desktop}], C++ [{console}] expected [{wanted}], staged [{installed}]");
        }

        const string newer = "0.10.0";
        string body = Body(newer);
        byte[] good = Sign(body);
        Check("numeric minor",good,"Newer",newer);
        Check("Vita",good,"Newer",newer,platform:"vita");
        Check("same",Sign(Body("0.2.0")),"Current","0.2.0");
        Check("older",Sign(Body("0.1.99")),"Current","0.1.99");
        Check("patch",Sign(Body("0.2.1")),"Newer","0.2.1");
        Check("major",Sign(Body("1.0.0")),"Newer","1.0.0");
        Check("missing asset",Sign("NFS4-UPDATE-1 "+newer+"\n"+Row("vita")));
        Check("no assets",Sign("NFS4-UPDATE-1 "+newer+"\n"));
        Check("noncanonical tag",Sign(Body("0.02.1")));
        Check("prerelease",Sign(Body("0.10.0-alpha")));
        Check("missing patch",Sign(Body("0.10")));
        Check("revision",Sign(Body("0.10.0.1")));
        Check("oversized asset",Sign(body.Replace(" 4097 "," 536870913 ")));
        Check("oversized console asset",Sign(body.Replace(" 4097 "," 67108865 ")));
        Check("empty asset",Sign(body.Replace(" 4097 "," 0 ")));
        Check("noncanonical size",Sign(body.Replace(" 4097 "," 04097 ")));
        Check("duplicate platform",Sign(body+Row("switch")));
        // The desktop rejects any duplicate. A console checks uniqueness of
        // its own asset only. Both reject duplicate rows for the active build.
        Check("duplicate unrelated platform",Sign(body+Row("vita")),"Newer",newer,duplicateOther:true);
        Check("invalid hex",Sign(body.Replace(hash,"x"+hash[1..])));
        Check("noncanonical digest",Sign(body.Replace(hash,hash.ToUpperInvariant())));
        Check("short digest",Sign(body.Replace(hash,hash[2..])));
        using (var wrong = ECDsa.Create(ECCurve.NamedCurves.nistP256))
            Check("wrong public key",Sign(body,wrong));
        byte[] changed = good.ToArray();
        changed[^2] = (byte)(changed[^2]=='a'?'b':'a');
        Check("altered signature",changed);
        string hex = Encoding.ASCII.GetString(good,good.Length-129,128);
        Check("noncanonical signature",Text(body+"signature "+hex.ToUpperInvariant()+"\n"));
        Check("altered version",Text(Encoding.ASCII.GetString(good).Replace(newer,"0.10.1")));
        Check("altered length",Text(Encoding.ASCII.GetString(good).Replace("4097 ","4098 ")));
        changed = good.ToArray();
        changed[body.IndexOf(hash,StringComparison.Ordinal)] ^= 1;
        Check("altered digest",changed);
        foreach (int end in new[]{0,1,14,139,body.Length,good.Length-2,good.Length-1})
            Check($"truncated at {end}",good[..end]);
        Check("trailing byte",[..good,0]);

        // Keep the signature valid when crossing the maximum manifest size.
        string padded = body;
        for (int i=0; padded.Length+139+160 < 4096; ++i) padded += Row("future"+i);
        padded += Row(new string('x',4096-139-padded.Length-Row("").Length));
        Check("exactly 4096 bytes",Sign(padded),"Newer",newer);
        Check("4097 bytes",Sign(padded.Insert(padded.LastIndexOf('x'),"x")));
        Check("truncated file",good,"Newer",newer,payload[..^1]);
        Check("extra byte",good,"Newer",newer,[..payload,0]);
        changed = payload.ToArray();
        changed[^1] ^= 1;
        Check("file hash mismatch",good,"Newer",newer,changed);
        if (failures.Count>0) throw new Exception(string.Join(Environment.NewLine,failures));
        Console.WriteLine($"PASS {checks} signed-feed and file checks including the unrelated-duplicate policy difference");
    }
}
