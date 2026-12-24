// The Dock of RustyFiles (github.com/gelenmedya/rustyfiles), a taskbar some use in place of Windows' own. It shows
// the pins of Windows' taskbar, our folders among them, until its user first changes something on it. From then on it
// goes by a list of its own, dock-pins.json, and the folders are kept in that: each once, under the name and picture it
// has now. What is not ours in the list stays as it is, and a list that is not there, or not begun, is not made here:
// the Dock would take ours for all there is.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.Encodings.Web;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace TbfSettings;

public static class RustyDock
{
    // A folder as the Dock is to have it. Its icon starts what the folder's shortcut does, and not the shortcut itself,
    // which takes the Dock a second longer.
    public record Entry(string Id, string Name, string Identity, string Program, string Arguments, string Icon);

    // Where RustyFiles keeps its settings, or null if it is not on this computer.
    public static string? Home { get; } = FindHome();
    public static bool Found => Home != null;
    static string? ListPath => Home is { } home ? Path.Combine(home, "dock-pins.json") : null;

    static string? FindHome()
    {
        // A copy with a folder of its own, one that carries its settings along, and the usual place.
        var places = new List<string?> { Environment.GetEnvironmentVariable("RUSTYFILES_CONFIG_DIR") };
        foreach (var process in Process.GetProcessesByName("rustyfiles"))
            using (process)
                try
                {
                    var root = Path.GetDirectoryName(Path.GetDirectoryName(process.MainModule?.FileName));
                    if (root != null && File.Exists(Path.Combine(root, ".portable"))) places.Add(Path.Combine(root, "data"));
                }
                catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException) { }  // ended, or not ours to look at
        places.Add(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "rustyfiles"));
        return places.FirstOrDefault(place => !string.IsNullOrEmpty(place) && File.Exists(Path.Combine(place, "settings.toml")));
    }

    // Brings the Dock's list to what the folders say. The folders' shortcuts must have been written.
    public static void Sync(Store store, Config config)
    {
        if (!store.OnTaskbar || ListPath is not { } list) return;
        Sync(list, Path.Combine(store.Directory, "dock.json"), config.Settings.RustyFilesDock ? config : new Config(),
            folder => Pins.Made(store, folder));
    }

    // Every folder off it, to be put back by another install.
    public static void Clear(Store store)
    {
        if (!store.OnTaskbar || ListPath is not { } list) return;
        Sync(list, Path.Combine(store.Directory, "dock.json"), new Config(), _ => null);
    }

    // `memory` holds which folders have been on the Dock: one of those that is no longer there was taken off by the user,
    // and is not put back. True if the list was changed.
    public static bool Sync(string list, string memory, Config config, Func<Node, Entry?> made)
    {
        try
        {
            var known = Remembered(memory, list);
            var before = known.ToHashSet();
            var bytes = File.Exists(list) ? File.ReadAllBytes(list) : null;
            var root = bytes == null ? null : Read(bytes);
            var changed = false;
            if (root != null && Begun(root))
            {
                changed = Update(root, config, made, known);
                if (changed)
                {
                    var beside = list + ".folders.tmp";
                    Files.WriteThrough(beside, Encoding.UTF8.GetBytes(root.ToJsonString(Options)));
                    // The Dock may have written its own in the meantime: that one counts, and ours waits for the next time.
                    if (!File.Exists(list) || !File.ReadAllBytes(list).AsSpan().SequenceEqual(bytes))
                    {
                        File.Delete(beside);
                        return false;
                    }
                    File.Move(beside, list, overwrite: true);
                }
            }
            else if (bytes == null || root != null)
            {
                // It shows what is on Windows' taskbar. One of those that is not in its own list later was taken off.
                known.Clear();
                known.UnionWith(config.Folders.Where(folder => folder.Pinned == true && !folder.Off && folder.Id != null).Select(folder => folder.Id!));
            }
            if (!known.SetEquals(before) || !File.Exists(memory)) Remember(memory, list, known);
            return changed;
        }
        catch (Exception e) when (Files.IsTrouble(e)) { return false; }  // the next time then
    }

    static readonly JsonSerializerOptions Options = new() { WriteIndented = true, Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping };

    static JsonObject? Read(byte[] bytes)
    {
        try { return JsonNode.Parse(bytes.AsSpan().StartsWith(Encoding.UTF8.Preamble) ? bytes.AsSpan(3) : bytes) as JsonObject; }
        catch (JsonException) { return null; }  // the Dock sets such a file aside itself
    }

    // Of a layout we know, and in use.
    static bool Begun(JsonObject root) =>
        root["version"] is JsonValue version && version.TryGetValue<int>(out var number) && number == 1 &&
        root["seeded"] is JsonValue seeded && seeded.TryGetValue<bool>(out var begun) && begun && root["pins"] is JsonArray;

    static string? TextOf(JsonNode? pin, string name) =>
        pin is JsonObject o && o[name] is JsonValue value && value.TryGetValue<string>(out var text) ? text : null;

    static bool Update(JsonObject root, Config config, Func<Node, Entry?> made, HashSet<string> known)
    {
        var before = root.ToJsonString();
        var lists = new[] { root["pins"] as JsonArray, root["left"] as JsonArray }.OfType<JsonArray>().ToList();
        List<JsonObject> Of(Node folder) => lists.SelectMany(list => list).OfType<JsonObject>()
            .Where(pin => TextOf(pin, "aumid") is { } identity && Pins.Belongs(identity, folder)).ToList();

        foreach (var list in lists)  // folders that are gone, or switched off
            for (var i = list.Count - 1; i >= 0; i--)
                if (TextOf(list[i], "aumid") is { } identity && identity.StartsWith(Config.AppIdPrefix, StringComparison.OrdinalIgnoreCase) &&
                    config.Folders.FirstOrDefault(folder => Pins.Belongs(identity, folder)) is not { Off: false })
                    list.RemoveAt(i);
        known.IntersectWith(config.Folders.Where(folder => !folder.Off && folder.Id != null).Select(folder => folder.Id!));

        foreach (var folder in config.Folders.Where(folder => !folder.Off && folder.Id != null))
        {
            var there = Of(folder);
            if (made(folder) is not { } entry) continue;  // no shortcut just now: as it is
            foreach (var second in there.Skip(1)) (second.Parent as JsonArray)?.Remove(second);
            if (there.Count == 0)
            {
                if (!known.Add(folder.Id!)) continue;
                there.Add(new JsonObject());
                ((JsonArray)root["pins"]!).Add(there[0]);
            }
            known.Add(folder.Id!);
            var pin = there[0];
            if (entry.Name.Trim().Length > 0) pin["name"] = entry.Name;  // while it is being typed, the one it has
            else if (TextOf(pin, "name") == null) pin["name"] = "Folder";
            pin["aumid"] = entry.Identity.ToLowerInvariant();
            // Every folder starts the same program, and by this the Dock would take its windows for any of them.
            pin.Remove("exe");
            pin["launch"] = new JsonObject { ["kind"] = "exe", ["path"] = entry.Program, ["args"] = entry.Arguments };
            pin["icon"] = new JsonObject { ["kind"] = "file", ["path"] = entry.Icon };
        }
        return root.ToJsonString() != before;
    }

    static HashSet<string> Remembered(string memory, string list)
    {
        var known = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        if (!File.Exists(memory) || Read(File.ReadAllBytes(memory)) is not { } root ||
            !list.Equals(TextOf(root, "list"), StringComparison.OrdinalIgnoreCase) || root["known"] is not JsonArray ids) return known;
        foreach (var id in ids) if (id is JsonValue value && value.TryGetValue<string>(out var text)) known.Add(text);
        return known;
    }

    static void Remember(string memory, string list, HashSet<string> known) =>
        Files.Write(memory, Encoding.UTF8.GetBytes(new JsonObject
        {
            ["list"] = list,
            ["known"] = new JsonArray(known.Order().Select(id => (JsonNode)id).ToArray()),
        }.ToJsonString(Options)));

    // The pictures the Dock shows, which are not to be cleared away under it.
    public static IEnumerable<string> Pictures()
    {
        try
        {
            if (ListPath is not { } list || !File.Exists(list) || Read(File.ReadAllBytes(list)) is not { } root) return [];
            return new[] { root["pins"] as JsonArray, root["left"] as JsonArray }.OfType<JsonArray>().SelectMany(pins => pins)
                .Select(pin => TextOf((pin as JsonObject)?["icon"], "path")).OfType<string>().ToList();
        }
        catch (Exception e) when (Files.IsTrouble(e)) { return []; }
    }
}
