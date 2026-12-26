// The programs that can show directories in File Explorer's place, and how each is started for it. What is chosen goes into
// config.json with all that starting it takes, and TbfOpen.exe goes by that (open\manager.h): %1 stands for the path, and
// %j for the path as JSON has it. A known one is here as its own documentation or source has it.
using System.Diagnostics;
using System.IO;
using System.Text.RegularExpressions;
using Microsoft.Win32;

namespace TbfSettings;

public static class FileManagers
{
    // `Program`: its file's name, as an expression. `Show`: for a file in its directory; null if it has no way of being told
    // that, and its directory is opened then. `Places`: where it usually is.
    sealed record Known(string Name, string Program, string Open, string? Show, params string[] Places);

    static readonly Known[] All =
    [
        // docs/integration.md: a file's path opens its folder with the file selected.
        new("Arke", @"arke(-[\w.-]+)?", "\"%1\"", "--api \"{\\\"v\\\":1,\\\"cmd\\\":\\\"open\\\",\\\"path\\\":\\\"%j\\\",\\\"new_tab\\\":true}\"",
            @"%LOCALAPPDATA%\Programs\Arke\arke.exe", @"%ProgramFiles%\Arke\arke.exe", @"%USERPROFILE%\scoop\apps\arke\current\arke.exe"),
        new("RustyFiles", "rustyfiles", "\"%1\"", "\"/select,%1\""),
        // src/Files.App/Utils/CommandLine
        new("Files", @"files(-stable|-preview)?", "-Directory \"%1\"", "-Select \"%1\"",
            @"%LOCALAPPDATA%\Microsoft\WindowsApps\files-stable.exe", @"%LOCALAPPDATA%\Microsoft\WindowsApps\files-preview.exe"),
        new("Directory Opus", "dopusrt", "/acmd Go \"%1\" NEWTAB TOFRONT", null, @"%ProgramFiles%\GPSoftware\Directory Opus\dopusrt.exe"),
        new("Total Commander", "totalcmd(64)?", "/O /T /S /L=\"%1\"", null, @"%ProgramFiles%\totalcmd\TOTALCMD64.EXE", @"%SystemDrive%\totalcmd\TOTALCMD64.EXE",
            @"%ProgramFiles(x86)%\totalcmd\TOTALCMD.EXE", @"%SystemDrive%\totalcmd\TOTALCMD.EXE"),
        new("Double Commander", "doublecmd", "-C -T \"%1\"", "-C -T \"%1\"", @"%ProgramFiles%\Double Commander\doublecmd.exe"),
        new("XYplorer", "xyplorer", "\"%1\"", "/select=\"%1\"", @"%ProgramFiles(x86)%\XYplorer\XYplorer.exe", @"%ProgramFiles%\XYplorer\XYplorer.exe"),
        new("Explorer++", @"explorer\+\+", "\"%1\"", "--select \"%1\"", @"%ProgramFiles%\Explorer++\Explorer++.exe"),
    ];

    const string Plain = "\"%1\"";

    public static FileManager Explorer => new()
    {
        Program = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Windows), "explorer.exe"), Open = Plain, Show = "/select,\"%1\"",
    };

    static Known? KnownAs(string program) =>
        All.FirstOrDefault(known => Regex.IsMatch(Path.GetFileNameWithoutExtension(program), $"^({known.Program})$", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant));

    // Whether how it is started is known here, and not up to the user.
    public static bool IsKnown(FileManager manager) => manager.Name == null || KnownAs(manager.Program) != null;

    // What to write down for a program: one that is not known is given the path, as Windows does it.
    public static FileManager For(string program)
    {
        // Directory Opus is told what to do by a small program beside it.
        if (Path.GetFileName(program).Equals("dopus.exe", StringComparison.OrdinalIgnoreCase) &&
            Path.Combine(Path.GetDirectoryName(program) ?? "", "dopusrt.exe") is var beside && File.Exists(beside)) program = beside;
        if (program.Equals(Explorer.Program, StringComparison.OrdinalIgnoreCase)) return Explorer;
        if (KnownAs(program) is { } known) return new() { Name = known.Name, Program = program, Open = known.Open, Show = known.Show };
        string? said = null;
        try { said = FileVersionInfo.GetVersionInfo(program).FileDescription?.Trim(); }
        catch (Exception e) when (Files.IsTrouble(e)) { }
        return new() { Name = string.IsNullOrEmpty(said) ? Path.GetFileNameWithoutExtension(program) : said, Program = program, Open = Plain };
    }

    // Those of the known ones that are on this computer, each once. Reads the Start menu's shortcuts, so not for the window's
    // own thread; its thread has to be a single-threaded apartment's.
    public static List<FileManager> Installed()
    {
        var programs = new List<string>();
        foreach (var place in All.SelectMany(known => known.Places)) programs.Add(Environment.ExpandEnvironmentVariables(place));
        foreach (var root in new[] { Registry.CurrentUser, Registry.LocalMachine })
            try
            {
                using var paths = root.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\App Paths");
                foreach (var name in paths?.GetSubKeyNames() ?? [])
                    if (KnownAs(name) != null)
                    {
                        using var path = paths!.OpenSubKey(name);
                        if (path?.GetValue(null) is string there) programs.Add(Environment.ExpandEnvironmentVariables(there.Trim('"')));
                    }
            }
            catch (Exception e) when (e is System.Security.SecurityException || Files.IsTrouble(e)) { }
        foreach (var menu in new[] { Environment.SpecialFolder.Programs, Environment.SpecialFolder.CommonPrograms })
            try
            {
                var all = new EnumerationOptions { RecurseSubdirectories = true, IgnoreInaccessible = true };
                foreach (var shortcut in Directory.EnumerateFiles(Environment.GetFolderPath(menu), "*.lnk", all))
                    if (ShellInterop.ReadShortcut(shortcut)?.Target is { Length: > 0 } target &&
                        (KnownAs(target) != null || Path.GetFileName(target).Equals("dopus.exe", StringComparison.OrdinalIgnoreCase)))
                        programs.Add(target);
            }
            catch (Exception e) when (Files.IsTrouble(e)) { }
        return Offered(programs.Where(File.Exists));
    }

    // One of each name, in the order in which they are known; the first that was found.
    internal static List<FileManager> Offered(IEnumerable<string> programs) =>
        programs.Select(For).Where(manager => KnownAs(manager.Program) != null).DistinctBy(manager => manager.Name)
            .OrderBy(manager => Array.FindIndex(All, known => known.Name == manager.Name)).ToList();
}
