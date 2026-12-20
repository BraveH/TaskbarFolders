// Brings the groups of the App Group app over as folders. Reads App Group's data; never writes it.
using System.IO;
using System.Text.Json;

namespace TbfSettings;

public static class AppGroupImport
{
    public sealed record Entry(string Path, string Name, string Arguments, string Icon);
    public sealed record Group(string Name, List<Entry> Entries);

    public static string DataFile =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), @"AppGroup\appgroups.json");

    public static List<Group> Read(string? file = null)
    {
        file ??= DataFile;
        var groups = new List<Group>();
        if (!File.Exists(file)) return groups;
        using var document = JsonDocument.Parse(File.ReadAllText(file));
        foreach (var numbered in document.RootElement.EnumerateObject().OrderBy(p => int.TryParse(p.Name, out var n) ? n : int.MaxValue))
        {
            var group = numbered.Value;
            if (group.ValueKind != JsonValueKind.Object) continue;
            var name = Text(group, "groupName");
            var entries = new List<Entry>();
            if (group.TryGetProperty("path", out var paths) && paths.ValueKind == JsonValueKind.Object)
                foreach (var path in paths.EnumerateObject())
                    entries.Add(new Entry(path.Name, Text(path.Value, "tooltip"), Text(path.Value, "args"), Text(path.Value, "icon")));
            if (name.Length > 0) groups.Add(new Group(name, entries));
        }
        return groups;
    }

    static string Text(JsonElement element, string name) =>
        element.ValueKind == JsonValueKind.Object && element.TryGetProperty(name, out var value) && value.ValueKind == JsonValueKind.String
            ? value.GetString() ?? "" : "";

    // Adds the groups to the configuration: as folders of their own (parent null), or inside one.
    // Returns one line for everything that needs the user's attention.
    public static List<string> Import(Store store, Config config, IEnumerable<Group> groups, Node? parent)
    {
        var notes = new List<string>();
        List<ShellInterop.InstalledApp>? installed = null;
        foreach (var group in groups)
        {
            // App Group's column count is not carried over: the panel chooses its own grid from the number
            // of items and the screen, and the editor can fix a count afterwards.
            var folder = Node.NewFolder(group.Name);
            foreach (var entry in group.Entries)
            {
                var name = entry.Name.Length > 0 ? entry.Name : Path.GetFileNameWithoutExtension(entry.Path);
                var node = new Node { Name = name, Target = entry.Path, Args = entry.Arguments };
                var moved = Library.ProblemWith(node) != null;
                if (moved)
                {
                    installed ??= ShellInterop.InstalledApps();
                    var found = Replacement(entry, installed);
                    if (found != null)
                    {
                        notes.Add($"{group.Name} / {name}: {entry.Path} is gone; now opens the installed app \"{found.Name}\".");
                        node.Target = found.Target;
                    }
                    else notes.Add($"{group.Name} / {name}: {entry.Path} does not exist. Kept; fix or remove it in the editor.");
                }
                // For something that has moved, the picture App Group took while it was there is the better one.
                if (moved && File.Exists(entry.Icon)) Library.Refresh(store, node, entry.Icon);
                if (node.Icon.Length == 0) Library.Refresh(store, node);
                if (node.Icon.Length == 0 && File.Exists(entry.Icon)) Library.Refresh(store, node, entry.Icon);
                node.Problem = Library.ProblemWith(node);
                folder.Items!.Add(node);
            }
            if (parent == null)
            {
                folder.Id = Config.NewId();
                folder.Name = Unique(folder.Name, config.Folders);
                config.Folders.Add(folder);
            }
            else
            {
                folder.Name = Unique(folder.Name, parent.Items!);
                parent.Items!.Add(folder);
            }
        }
        return notes;
    }

    public static string Unique(string name, IEnumerable<Node> among)
    {
        var taken = new HashSet<string>(among.Select(n => n.Name), StringComparer.CurrentCultureIgnoreCase);
        var candidate = name;
        for (int i = 2; taken.Contains(candidate); i++) candidate = $"{name} {i}";
        return candidate;
    }

    // Store apps live in a folder named for their version, so an update moves them: find the app
    // by its package family, or failing that by exactly its name.
    static ShellInterop.InstalledApp? Replacement(Entry entry, List<ShellInterop.InstalledApp> installed)
    {
        const string Packages = @"\WindowsApps\";
        var at = entry.Path.IndexOf(Packages, StringComparison.OrdinalIgnoreCase);
        if (at >= 0)
        {
            var parts = entry.Path[(at + Packages.Length)..].Split('\\')[0].Split('_');
            if (parts.Length >= 2)
            {
                var family = parts[0] + "_" + parts[^1] + "!";
                var app = installed.FirstOrDefault(a => a.AppId.StartsWith(family, StringComparison.OrdinalIgnoreCase));
                if (app != null) return app;
            }
        }
        // By name, only among Store packages: other entries can be shortcuts to something uninstalled.
        var wanted = new[] { entry.Name, Path.GetFileNameWithoutExtension(entry.Path) };
        return installed.FirstOrDefault(a => a.AppId.Contains('!') &&
            wanted.Any(w => w.Length > 0 && a.Name.Equals(w, StringComparison.CurrentCultureIgnoreCase)));
    }
}
