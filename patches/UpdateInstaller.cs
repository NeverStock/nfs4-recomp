using System.Diagnostics;
using System.IO.Compression;
using System.Security.Cryptography;
using System.Security.AccessControl;
using System.Security.Principal;

namespace Nfs4Port;

// The signed release ZIP is the only source of files. The helper never accepts
// a destination, a download URL or a cleanup path on the command line.
internal static class UpdateInstaller
{
    const string Prefix = ".nfs4-update-";
    const string Command = "--nfs4-install-update";
    const string Bundle = "Need for Speed 4꞉ High Stakes.app";
    const string Receipt = "NFS4_UPDATE_RESULT";
    const string Cleanup = "NFS4_UPDATE_CLEANUP";
    static bool Mac => OperatingSystem.IsMacOS();
    static string Helper => OperatingSystem.IsWindows() ? "nfs4-update.exe" : "nfs4-update";
    static string Executable => OperatingSystem.IsWindows() ? "nfs4.exe" : "nfs4";
    static string Game(string root) => Mac ? Path.Combine(root, Bundle, "Contents", "MacOS", Executable)
                                           : Path.Combine(root, Executable);
    static string Self => Environment.ProcessPath ?? throw new IOException("Missing application path.");

    static void Require(bool condition)
    {
        if (!condition) throw new InvalidDataException("Invalid application, staging path or update package.");
    }

    static bool Exists(string path, bool directory)
    {
        FileAttributes attributes;
        try { attributes = File.GetAttributes(path); }
        catch (FileNotFoundException) { return false; }
        catch (DirectoryNotFoundException) { return false; }
        Require((attributes & FileAttributes.ReparsePoint) == 0 &&
                ((attributes & FileAttributes.Directory) != 0) == directory);
        return true;
    }

    static void CheckGame(string root)
    {
        Require(Exists(root, true));
        if (Mac)
        {
            Require(Exists(Path.Combine(root, Bundle), true));
            Require(Exists(Path.Combine(root, Bundle, "Contents"), true));
            Require(Exists(Path.Combine(root, Bundle, "Contents", "MacOS"), true));
        }
        Require(Exists(Game(root), false));
    }

    static string Location()
    {
        var root = Path.GetDirectoryName(Self);
        if (Mac) root = Path.GetFullPath(Path.Combine(root, "../../.."));
        Require(Self == Game(root));
        CheckGame(root);
        return root;
    }

    static void CheckStage(string root, string stage)
    {
        var name = Path.GetFileName(stage);
        Require(name.StartsWith(Prefix, StringComparison.Ordinal) &&
                Guid.TryParseExact(name.Substring(Prefix.Length), "N", out _) &&
                stage == Path.Combine(root, name) && Exists(stage, true));
    }

    internal static string StagingDirectory()
    {
        string stage = Path.Combine(Location(), Prefix + Guid.NewGuid().ToString("N"));
        Require(!Exists(stage, true));
        if (OperatingSystem.IsWindows())
        {
            using var identity = WindowsIdentity.GetCurrent();
            var acl = new DirectorySecurity();
            acl.SetAccessRuleProtection(true, false);
            acl.AddAccessRule(new FileSystemAccessRule(identity.User, FileSystemRights.FullControl,
                InheritanceFlags.ContainerInherit | InheritanceFlags.ObjectInherit,
                PropagationFlags.None, AccessControlType.Allow));
            new DirectoryInfo(stage).Create(acl);
        }
        else Directory.CreateDirectory(stage, UnixFileMode.UserRead | UnixFileMode.UserWrite | UnixFileMode.UserExecute);
        return stage;
    }

    internal static void Discard(string stage)
    {
        if (stage == null) return;
        try { RemoveDownload(Location(), stage); }
        catch { /* Never act on an unexpected location. */ }
    }

    static void RemoveDownload(string root, string stage)
    {
        CheckStage(root, stage);
        foreach (string name in new[] { "package.zip", "nfs4-updates.txt", Helper })
        {
            string file = Path.Combine(stage, name);
            if (Exists(file, false)) File.Delete(file);
        }
        Directory.Delete(stage); // Refuse to remove unknown files.
    }

    internal static void Launch(string stage)
    {
        CheckStage(Location(), stage);
        string copy = Path.Combine(stage, Helper);
        File.Copy(Self, copy);
        if (!OperatingSystem.IsWindows()) File.SetUnixFileMode(copy, UnixFileMode.UserRead | UnixFileMode.UserExecute);
        using var current = Process.GetCurrentProcess();
        var start = new ProcessStartInfo(copy) { UseShellExecute = false, CreateNoWindow = true,
            ArgumentList = { Command, current.Id.ToString(), current.StartTime.ToUniversalTime().Ticks.ToString() } };
        using var child = Process.Start(start) ?? throw new IOException("Could not start the updater.");
    }

    internal static string TakeError()
    {
        var error = Environment.GetEnvironmentVariable(Receipt);
        Environment.SetEnvironmentVariable(Receipt, null);
        if (error == "failed") return "The update failed. Your previous version was kept.";
        // A failed OS-level launch cannot carry an environment receipt. In
        // that case leave a one-shot notice for the next manual start.
        try
        {
            var notice = Path.Combine(Location(), ".nfs4-update-failed");
            if (Exists(notice, false) && new FileInfo(notice).Length == 0)
            {
                File.Delete(notice);
                return "The update was interrupted. Check your installation before retrying.";
            }
        }
        catch (Exception) { }
        return null;
    }

    static void CleanupHelper()
    {
        // Windows locks the helper executable until the helper process exits.
        var id = Environment.GetEnvironmentVariable(Cleanup);
        Environment.SetEnvironmentVariable(Cleanup, null);
        if (!Guid.TryParseExact(id, "N", out _)) return;
        _ = Task.Run(async () =>
        {
            for (int i = 0; i < 60; i++)
            {
                try
                {
                    string root = Location();
                    var stage = Path.Combine(root, Prefix + id);
                    if (!Exists(stage, true)) return;
                    CheckStage(root, stage);
                    var helper = Path.Combine(stage, Helper);
                    if (Exists(helper, false)) File.Delete(helper);
                    Directory.Delete(stage);
                    return;
                }
                catch (IOException) { }
                catch (UnauthorizedAccessException) { }
                await Task.Delay(250);
            }
        });
    }

    static void Restart(string root, string stage, bool failed)
    {
        CheckGame(root);
        var launch = new ProcessStartInfo(Game(root)) { UseShellExecute = false };
        launch.Environment[Cleanup] = Path.GetFileName(stage).Substring(Prefix.Length);
        launch.Environment[Receipt] = failed ? "failed" : null;
        using var child = Process.Start(launch) ?? throw new IOException("Could not start the game.");
    }

    static void WaitForGame(string root, int pid, long ticks)
    {
        Require(pid > 0 && pid != Environment.ProcessId);
        Process parent;
        try { parent = Process.GetProcessById(pid); }
        catch (ArgumentException) { return; } // Already exited during startup.
        using (parent)
        {
            try
            {
                if (parent.HasExited) return;
                Require(Math.Abs(parent.StartTime.ToUniversalTime().Ticks - ticks) < TimeSpan.TicksPerSecond &&
                        (Mac || parent.MainModule?.FileName == Game(root)));
                if (!parent.WaitForExit(120000)) throw new TimeoutException("The game did not close.");
            }
            catch (Exception) when (parent.HasExited) { }
        }
    }

    internal static bool RunHelper(string[] args)
    {
        if (args.Length == 0 || args[0] != Command)
        {
            CleanupHelper();
            return false;
        }
        try
        {
            Require(args.Length == 3 && Path.GetFileName(Self) == Helper);
            string stage = Path.GetDirectoryName(Self);
            string root = Path.GetDirectoryName(stage);
            CheckStage(root, stage);
            CheckGame(root);
            Require(Exists(Self, false));
            WaitForGame(root, int.Parse(args[1]), long.Parse(args[2]));
            using var guard = new FileStream(Path.Combine(root, ".nfs4-update.lock"), FileMode.CreateNew,
                FileAccess.Write, FileShare.None, 1, FileOptions.DeleteOnClose);
            using (var running = File.OpenRead(Self))
            using (var installed = File.OpenRead(Game(root)))
                Require(SHA256.HashData(running).SequenceEqual(SHA256.HashData(installed)));
            try { Install(root, stage); }
            catch
            {
                using var notice = new FileStream(Path.Combine(root, ".nfs4-update-failed"),
                    FileMode.CreateNew, FileAccess.Write);
                throw;
            }
        }
        catch (Exception ex)
        {
            Console.Error.WriteLine("Update failed: " + ex.Message);
            Environment.ExitCode = 1;
        }
        return true;
    }

    static void Install(string root, string stage)
    {
        var undo = new Stack<Action>();
        string fresh = Path.Combine(stage, "new"), backup = Path.Combine(stage, "old");
        bool created = false, keep = false;
        try
        {
            Require(!Exists(fresh, true) && !Exists(backup, true));
            Directory.CreateDirectory(fresh);
            Directory.CreateDirectory(backup);
            created = true;
            Require(Exists(Path.Combine(stage, "nfs4-updates.txt"), false) &&
                    Exists(Path.Combine(stage, "package.zip"), false));
            List<string> files;
            using (var input = File.OpenRead(Path.Combine(stage, "package.zip")))
            {
                string version = UpdateFeed.VerifyStaged(stage);
                files = Extract(input, fresh, version);
            }
            if (Mac)
            {
                string target = Path.Combine(root, Bundle), old = Path.Combine(backup, Bundle);
                string next = Path.Combine(fresh, Bundle);
                VerifyMac(target);
                VerifyMac(next);
                Directory.Move(target, old);
                undo.Push(() => Directory.Move(old, target));
                Directory.Move(next, target);
                undo.Push(() => Directory.Move(target, next));
                VerifyMac(target);
            }
            else
            {
                // Commit the executable last. Profiles, disc data and user-edited
                // mods and packs are never part of this replacement transaction.
                foreach (var file in files.OrderBy(name => name == Executable ? 2 : name == "VERSION" ? 1 : 0))
                {
                    string from = Path.Combine(fresh, file), to = Path.Combine(root, file);
                    string old = Path.Combine(backup, file);
                    if (file.StartsWith("Artwork/", StringComparison.Ordinal))
                    {
                        string art = Path.GetDirectoryName(to);
                        if (!Exists(art, true)) Directory.CreateDirectory(art);
                        Directory.CreateDirectory(Path.GetDirectoryName(old));
                    }
                    if (Exists(to, false))
                    {
                        File.Replace(from, to, old);
                        undo.Push(() => File.Move(old, to, true));
                    }
                    else
                    {
                        File.Move(from, to);
                        undo.Push(() => File.Move(to, from));
                    }
                }
            }
            Restart(root, stage, false);
        }
        catch (Exception error)
        {
            Console.Error.WriteLine("Update failed: " + error.Message);
            while (undo.TryPop(out var restore))
            {
                try { restore(); }
                catch { keep = true; }
            }
            if (keep) throw new IOException("Manual recovery needed. The backup remains in " + backup, error);
            Restart(root, stage, true);
        }
        finally
        {
            if (!keep)
            {
                try
                {
                    CheckStage(root, stage);
                    if (created)
                    {
                        if (Exists(fresh, true)) Directory.Delete(fresh, true);
                        if (Exists(backup, true)) Directory.Delete(backup, true);
                    }
                    RemoveDownload(root, stage);
                }
                catch (IOException) { }
                catch (UnauthorizedAccessException) { }
            }
        }
    }

    static bool Payload(string path)
    {
        if (Mac)
        {
            Require(path.StartsWith(Bundle + "/Contents/", StringComparison.Ordinal));
            return true;
        }
        if (path.StartsWith("mods/", StringComparison.Ordinal) ||
            path.StartsWith("packs/", StringComparison.Ordinal)) return false;
        Require(path is "VERSION" or "LICENSE" or "RecompOne-LICENSE" or "Start Here.txt" or
            "Artwork/icon.png" or "Artwork/SOURCES.md" or "Artwork/square.jpg" or "Artwork/cover.jpg" or "Artwork/wide.jpg" or
            "nfs4.exe" or "nfs4-renderer.dll" or "cimgui.dll" or "glfw3.dll" or "nfd.dll" or "SDL2.dll" or
            "soft_oal.dll" or "nfs4-upscale.dll" or "amd_fidelityfx_loader_dx12.dll" or "amd_fidelityfx_upscaler_dx12.dll" or
            "sl.common.dll" or "sl.dlss.dll" or "sl.interposer.dll" or "nvngx_dlss.dll" or
            "amd-fsr-license.md" or "amd-fsr-3rdpartynotice.md" or "streamline.license.txt" or "nvngx_dlss.license.txt" or
            "nfs4" or "libnfs4-renderer.so" or "libcimgui.so" or "libglfw.so.3" or "libopenal.so" or "libSDL2-2.0.so" or
            "nfd.so" or "Install.sh" or "install-launcher.py");
        return true;
    }

    static List<string> Extract(Stream input, string fresh, string version)
    {
        var files = new List<string>();
        var unique = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        long left = 768L << 20;
        using var zip = new ZipArchive(input, ZipArchiveMode.Read, true);
        Require(zip.Entries.Count is > 0 and <= 256);
        var buffer = new byte[81920];
        foreach (var item in zip.Entries)
        {
            string path = item.FullName;
            Require(path.Length is > 0 and < 240 && !path.Contains('\\') && !path.Contains(':') &&
                    !path.Any(char.IsControl) && unique.Add(path) &&
                    path.Split('/').All(s => s is not ("" or "." or "..") && !s.EndsWith(' ') && !s.EndsWith('.')) &&
                    ((item.ExternalAttributes >> 16) & 0xf000) is 0 or 0x8000 &&
                    (item.ExternalAttributes & (int)FileAttributes.ReparsePoint) == 0 &&
                    item.Length >= 0 && (left -= item.Length) >= 0);
            if (!Payload(path)) continue;
            string target = Path.GetFullPath(Path.Combine(fresh, path));
            Require(target.StartsWith(fresh + Path.DirectorySeparatorChar, StringComparison.Ordinal));
            Directory.CreateDirectory(Path.GetDirectoryName(target));
            using var source = item.Open();
            using var output = new FileStream(target, FileMode.CreateNew, FileAccess.Write);
            for (long bytes = item.Length; bytes > 0;)
            {
                int count = source.Read(buffer, 0, (int)Math.Min(buffer.Length, bytes));
                Require(count > 0);
                output.Write(buffer, 0, count);
                bytes -= count;
            }
            Require(source.ReadByte() == -1);
            output.Flush(true);
            if (!OperatingSystem.IsWindows() && (path == Executable || path == "Install.sh" ||
                path.StartsWith(Bundle + "/Contents/MacOS/", StringComparison.Ordinal)))
                File.SetUnixFileMode(target, (UnixFileMode)0x1ed); // 0755
            files.Add(path);
        }
        string marker = Mac ? Path.Combine(fresh, Bundle, "Contents", "Resources", "VERSION") : Path.Combine(fresh, "VERSION");
        CheckGame(fresh);
        Require(new FileInfo(Game(fresh)).Length > 0);
        if (!Mac)
            Require(new FileInfo(Path.Combine(fresh, OperatingSystem.IsWindows()
                ? "nfs4-renderer.dll" : "libnfs4-renderer.so")).Length > 0);
        Require(new FileInfo(marker).Length <= 64 && File.ReadAllText(marker).Trim() == version);
        return files;
    }

    static void VerifyMac(string path)
    {
        using var proc = Process.Start(new ProcessStartInfo("/usr/bin/codesign") {
            UseShellExecute = false, ArgumentList = { "--verify", "--strict", "--deep", path }
        });
        Require(proc != null && proc.WaitForExit(30000) && proc.ExitCode == 0);
    }
}
