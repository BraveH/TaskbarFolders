// The detailed log, for finding out why something does not work on somebody else's computer. While it is switched on
// (Settings, or TbfLoader.exe --log on) every part of the program writes to this one file: this one, the panel in Explorer,
// and the small programs (src\shell\log.h, which has the same names and the same way of writing a line). It stays on this
// computer until the user gives it to someone.
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Security.AccessControl;
using System.Security.Cryptography;
using System.Text;
using Microsoft.Win32;

namespace TbfSettings;

public static class Logbook
{
    const long Limit = 4 << 20;
    static readonly object turn = new();
    static readonly string who = $"{Path.GetFileNameWithoutExtension(Environment.ProcessPath) ?? "TbfSettings"} {Environment.ProcessId}";
    static string directory = "";

    public static void Use(Store store) => directory = store.Directory;

    public static string FilePath => Path.Combine(directory, "TaskbarFolders-log.txt");
    static string Older => Path.Combine(directory, "TaskbarFolders-log-older.txt");
    static string Mark => Path.Combine(directory, "state", "log.on");

    // Whether it is kept. The mark is a file, so that the others see it without being started again.
    public static bool On
    {
        get => directory.Length > 0 && File.Exists(Mark);
        set
        {
            if (value)
            {
                Directory.CreateDirectory(Path.GetDirectoryName(Mark)!);
                File.WriteAllText(Mark, "");
            }
            else File.Delete(Mark);
        }
    }

    public static bool Any => directory.Length > 0 && (File.Exists(FilePath) || File.Exists(Older));

    public static void Delete()
    {
        File.Delete(FilePath);
        File.Delete(Older);
    }

    // Never the reason that something else fails.
    public static void Write(string text)
    {
        if (!On) return;
        var stamp = DateTime.Now.ToString("MM-dd HH:mm:ss.fff", System.Globalization.CultureInfo.InvariantCulture);
        var lines = string.Concat(WithoutHome(text).ReplaceLineEndings("\n").Split('\n').Select(line => $"{stamp}  {who,-16} {line}\r\n"));
        lock (turn)
            try
            {
                var file = new FileInfo(FilePath);
                if (file.Exists && file.Length > Limit) File.Move(FilePath, Older, overwrite: true);
                // Only the right to add: what several programs write at once then comes one after the other.
                using var stream = new FileInfo(FilePath).Create(FileMode.OpenOrCreate, FileSystemRights.AppendData | FileSystemRights.Synchronize,
                    FileShare.ReadWrite | FileShare.Delete, 1, FileOptions.None, null);
                stream.Write(Encoding.UTF8.GetBytes(lines));
            }
            catch (Exception e) when (Files.IsTrouble(e)) { }
    }

    // The user's own directory often has their name in it, and this file is meant for others to read.
    internal static string WithoutHome(string text)
    {
        var home = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
        return home.Length > 3 ? text.Replace(home, "%USERPROFILE%", StringComparison.OrdinalIgnoreCase) : text;
    }

    // ---- what this computer is like --------------------------------------------------------

    // Written when the log is switched on, and each time this program starts while it is. It may take a few seconds, so it has
    // a thread of its own; and one that has to be of this kind, or Windows' list of pins cannot be read from it.
    public static void ReportSoon(Store store, Config config)
    {
        if (!On) return;
        var thread = new Thread(() => Report(store, config)) { IsBackground = true, Name = "log" };
        thread.SetApartmentState(ApartmentState.STA);
        thread.Start();
    }

    internal static void Report(Store store, Config config)
    {
        if (!On) return;
        var said = new StringBuilder("---- this computer ----\n");
        void Say(string what, Func<string> value)
        {
            string answer;
            try { answer = value(); }
            catch (Exception e) { answer = $"not known ({e.GetType().Name}: {e.Message})"; }
            said.Append(what).Append(": ").Append(answer).Append('\n');
        }
        Say("Taskbar Folders", () => $"{Updates.Current} from {AppContext.BaseDirectory}{(Pins.Installed ? "" : " (not the installed copy)")}");
        Say("Windows", Windows);
        Say("language", () => $"Windows {System.Globalization.CultureInfo.InstalledUICulture.Name}, here {Words.Code}");
        foreach (var name in Programs) Say(name, () => Describe(Path.Combine(AppContext.BaseDirectory, name)));
        // The one the taskbar is in: on Windows 10 explorer.exe.
        var system = Environment.GetFolderPath(Environment.SpecialFolder.System);
        foreach (var path in new[] { Windows10 ? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Windows), "explorer.exe") : Path.Combine(system, "Taskbar.dll"),
                                     Path.Combine(system, "windows.internal.shell.broker.dll") })
            Say(Path.GetFileName(path), () => DescribeWindows(path));
        Say("antivirus", () => string.Join(", ", Guards()) is { Length: > 0 } guards ? guards : "none registered with Windows");
        Say("policies on pins", () => TaskbarSync.Policy() ?? "none");
        foreach (var explorer in Process.GetProcessesByName("explorer"))
            using (explorer) Say($"explorer {explorer.Id}", () => Inside(explorer));
        Say("folders", () => string.Concat(config.Folders.Select(folder =>
            $"\n    {folder.Id}: {folder.Name}, {folder.Items?.Count ?? 0} items, {(folder.Off ? "not to be pinned" : "to be pinned")}, " +
            $"pinned files: {Pins.PinnedCopies(folder).Count}")));
        Say("pins in all", () => store.OnTaskbar ? (PinnedList.Pins()?.Count.ToString() ?? "the list cannot be had") : "not looked at, these are test folders");
        said.Append("----");
        Write(said.ToString());
    }

    // What has to be beside this program.
    public static readonly string[] Programs = { "TbfShell.dll", "TbfLoader.exe", "TbfOpen.exe" };

    static bool Windows10 => Environment.OSVersion.Version.Build < 22000;

    static string Windows()
    {
        using var key = Registry.LocalMachine.OpenSubKey(@"SOFTWARE\Microsoft\Windows NT\CurrentVersion");
        return $"{key?.GetValue("EditionID")} {key?.GetValue("DisplayVersion")}, build {key?.GetValue("CurrentBuild")}.{key?.GetValue("UBR")}, " +
               $"{RuntimeInformation.OSArchitecture}";
    }

    static string Describe(string path)
    {
        if (!File.Exists(path)) return "MISSING";
        var file = new FileInfo(path);
        var version = FileVersionInfo.GetVersionInfo(path).FileVersion;
        using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
        return $"{version ?? "no version"}, {file.Length} bytes, of {file.LastWriteTimeUtc:yyyy-MM-dd HH:mm}, sha256 {Convert.ToHexString(SHA256.HashData(stream))[..16].ToLowerInvariant()}";
    }

    // One of Windows' own, with the two numbers its places go by (src\common\taskbar.h): what Windows says of its version can
    // be older than the file.
    static string DescribeWindows(string path)
    {
        if (!File.Exists(path)) return "MISSING";
        using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
        using var image = new System.Reflection.PortableExecutable.PEReader(stream, System.Reflection.PortableExecutable.PEStreamOptions.LeaveOpen);
        var headers = image.PEHeaders;
        return $"{(uint)headers.CoffHeader.TimeDateStamp:X} {headers.PEHeader?.SizeOfImage:X}, {Describe(path)}";
    }

    // The programs against viruses that Windows' own Security Center knows of.
    static List<string> Guards()
    {
        var found = new List<string>();
        dynamic locator = Activator.CreateInstance(Type.GetTypeFromProgID("WbemScripting.SWbemLocator", true)!)!;
        dynamic service = locator.ConnectServer(".", @"root\SecurityCenter2");
        foreach (dynamic product in service.ExecQuery("SELECT displayName, productState FROM AntiVirusProduct"))
            found.Add($"{product.displayName} (state {(int)product.productState:X})");
        return found;
    }

    // Our DLL in an Explorer, and what others have in there: another program that changes the taskbar is a likely reason
    // for trouble.
    static string Inside(Process explorer)
    {
        var windows = Environment.GetFolderPath(Environment.SpecialFolder.Windows);
        string? own = null;
        var taskbar = new List<string>();  // Windows' own; with another program's taskbar they may not be there
        var others = new List<string>();
        foreach (ProcessModule module in explorer.Modules)
            using (module)
            {
                var path = module.FileName ?? "";
                // More than one if an old one is still mapped after an update (src\common\spare.h).
                if (Path.GetFileName(path).StartsWith("TbfShell", StringComparison.OrdinalIgnoreCase)) own = own == null ? path : $"{own} and {path}";
                else if (!path.StartsWith(windows, StringComparison.OrdinalIgnoreCase)) others.Add(Path.GetFileName(path));
                else if (Path.GetFileName(path).StartsWith("Taskbar.", StringComparison.OrdinalIgnoreCase)) taskbar.Add(Path.GetFileName(path));
            }
        return (own != null ? $"has {own}" : "has no TbfShell.dll") + $"; the taskbar: {(taskbar.Count > 0 ? string.Join(", ", taskbar) : "NONE")}" + (others.Count > 0 ? $"; from elsewhere: {string.Join(", ", others)}" : "");
    }
}
