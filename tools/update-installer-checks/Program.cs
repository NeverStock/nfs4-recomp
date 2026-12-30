// Publish this project self-contained. It never starts or modifies the real game.
using System.Diagnostics;
using System.IO.Compression;
using System.Security.Cryptography;

namespace Nfs4Port;

// The real feed's signature and version tests run separately. A digest fixture
// lets us exercise the production helper in another process with arbitrary ZIPs.
internal static class UpdateFeed
{
    internal static string VerifyStaged(string stage)
    {
        using var input = File.OpenRead(Path.Combine(stage, "package.zip"));
        if (File.ReadAllText(Path.Combine(stage, "nfs4-updates.txt")) != Convert.ToHexString(SHA256.HashData(input)))
            throw new InvalidDataException("Unexpected digest");
        return "0.2.1";
    }
}

internal static class Check
{
    static string Exe => OperatingSystem.IsWindows() ? "nfs4.exe" : "nfs4";
    static string Renderer => OperatingSystem.IsWindows() ? "nfs4-renderer.dll" : "libnfs4-renderer.so";

    static void Require(bool ok, string message)
    {
        if (!ok) throw new Exception(message);
    }

    static void Add(ZipArchive zip, string name, string text, bool symlink = false)
    {
        var item = zip.CreateEntry(name);
        if (symlink) item.ExternalAttributes = unchecked((int)0xa1ff0000);
        using var writer = new StreamWriter(item.Open());
        writer.Write(text);
    }

    static void Stage(string scenario)
    {
        var discard = UpdateInstaller.StagingDirectory();
        File.WriteAllText(Path.Combine(discard, "package.zip"), "canceled");
        UpdateInstaller.Discard(discard);
        Require(!Directory.Exists(discard), "Canceled download was kept.");
        string stage = UpdateInstaller.StagingDirectory();
        string path = Path.Combine(stage, "package.zip");
        using (var archive = ZipFile.Open(path, ZipArchiveMode.Create))
        {
            if (scenario != "incomplete") Add(archive, Renderer, "new");
            Add(archive, "mods/netplay/Netplay.cs", "stock");
            Add(archive, "packs/README.md", "stock");
            Add(archive, "LICENSE", "new");
            Add(archive, "VERSION", scenario == "wrong-version" ? "0.2.0" : "0.2.1");
            switch (scenario)
            {
                case "traversal": Add(archive, "../../escape", "invalid"); break;
                case "profile": Add(archive, "settings.json", "invalid"); break;
                case "symlink": Add(archive, "RecompOne-LICENSE", "target", true); break;
                case "collision": Add(archive, "VERSION", "duplicate"); break;
                case "rollback": Add(archive, "Artwork/icon.png", "new"); break;
            }
            archive.CreateEntryFromFile(Environment.ProcessPath, Exe, CompressionLevel.NoCompression);
        }
        using (var stream = File.OpenRead(path))
            File.WriteAllText(Path.Combine(stage, "nfs4-updates.txt"), Convert.ToHexString(SHA256.HashData(stream)));
        if (scenario == "tamper") File.AppendAllText(path, "tampered after validation");
        UpdateInstaller.Launch(stage);
    }

    static void Run(string scenario)
    {
        var dir = Directory.CreateTempSubdirectory("nfs4 installer check ");
        try
        {
            string game = Path.Combine(dir.FullName, Exe);
            File.Copy(Environment.ProcessPath, game);
            string profile = dir.CreateSubdirectory("test profile").FullName;
            string[] userFiles = { "mods/netplay/Netplay.cs", "packs/README.md", "carda.sav", "settings.json", "disc/own.cue" };
            foreach (string name in userFiles.Append("VERSION").Append(Renderer))
            {
                string path = Path.Combine(dir.FullName, name);
                Directory.CreateDirectory(Path.GetDirectoryName(path));
                File.WriteAllText(path, "old");
            }
            if (scenario == "rollback") File.WriteAllText(Path.Combine(dir.FullName, "Artwork"), "block directory creation");
            using var parent = Process.Start(new ProcessStartInfo(game) {
                WorkingDirectory = profile, UseShellExecute = false, ArgumentList = { "--stage-test", scenario }
            });
            Require(parent.WaitForExit(30000) && parent.ExitCode == 0, "Staging failed");
            var result = Path.Combine(profile, "result");
            Require(SpinWait.SpinUntil(() => File.Exists(result), 45000), "No restart in original working directory");
            string expected = scenario == "success" ? "new" : "old";
            Require(File.ReadAllText(result) == expected, "Incorrect error notification");
            Require(File.ReadAllText(Path.Combine(dir.FullName, Renderer)) == expected, "Wrong renderer");
            Require(File.ReadAllText(Path.Combine(dir.FullName, "VERSION")) == (expected == "new" ? "0.2.1" : "old"), "Version mismatch");
            Require(File.Exists(Path.Combine(dir.FullName, "LICENSE")) == (expected == "new"), "Rollback left new file");
            Require(!File.Exists(Path.Combine(dir.FullName, "escape")), "ZIP traversal");
            foreach (string name in userFiles)
                Require(File.ReadAllText(Path.Combine(dir.FullName, name)) == "old", "Overwrote " + name);
            Require(SpinWait.SpinUntil(() => !dir.EnumerateFileSystemInfos(".nfs4-update*").Any(), 12000), "Stage leaked");
            Console.WriteLine("PASS " + scenario);
        }
        finally
        {
            for (int i = 0; ; i++)
            {
                try { dir.Delete(true); break; }
                catch (IOException) when (i < 30) { Thread.Sleep(200); }
                catch (UnauthorizedAccessException) when (i < 30) { Thread.Sleep(200); }
            }
        }
    }

    static void Main(string[] args)
    {
        if (UpdateInstaller.RunHelper(args)) return;
        if (args is ["--stage-test", var scenario]) { Stage(scenario); return; }
        if (args is ["--test"] && !OperatingSystem.IsMacOS())
        {
            foreach (var test in new[] { "success", "tamper", "wrong-version", "incomplete", "traversal", "profile", "symlink", "collision", "rollback" })
                Run(test);
            return;
        }
        if (Path.GetFileName(Environment.CurrentDirectory) != "test profile") throw new Exception("Run with --test");
        var status = UpdateInstaller.TakeError() == null ? "new" : "old";
        SpinWait.SpinUntil(() => !Directory.EnumerateDirectories(AppContext.BaseDirectory, ".nfs4-update-*").Any(), 5000);
        File.WriteAllText("result.tmp", status);
        File.Move("result.tmp", "result");
    }
}
