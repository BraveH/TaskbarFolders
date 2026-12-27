// The configuration as the panel reads it (src\shell\config.cpp): folders, what is in them, settings.
using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Globalization;
using System.IO;
using System.Runtime.CompilerServices;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Serialization;
using System.Windows.Data;
using System.Windows.Media;
using static TbfSettings.Words;

namespace TbfSettings;

public sealed class Node : INotifyPropertyChanged
{
    string _name = "";
    ImageSource? _image;
    string? _problem;
    string? _dropMark;
    ICollectionView? _subfolders;
    bool? _disabled;

    [JsonPropertyName("id")] public string? Id { get; set; }          // root folders only
    [JsonPropertyName("appId")] public string? AppId { get; set; }    // only to claim another pin's identity
    [JsonPropertyName("kind")] public string Kind { get; set; } = "app";
    [JsonPropertyName("name")] public string Name { get => _name; set { _name = value; Changed(); } }
    [JsonPropertyName("target")] public string Target { get; set; } = "";
    [JsonPropertyName("args")] public string Args { get; set; } = "";
    [JsonPropertyName("workingDir")] public string WorkingDir { get; set; } = "";
    [JsonPropertyName("icon")] public string Icon { get; set; } = "";
    [JsonPropertyName("runAsAdmin")] public bool RunAsAdmin { get; set; }
    // Within the screen's share. 0: chosen by the panel, as it is unless a version before 1.8 was told a number.
    [JsonPropertyName("columns")] public int Columns { get; set; }
    // Root folders, for them and every folder opened from them.
    [JsonPropertyName("view")] public string? View { get; set; }      // "pages"; null scrolls
    // Any folder: "grid", or "screen" for the screen's share. Null: as the folder it is in, and at the top the screen's share.
    [JsonPropertyName("sizing")] public string? Sizing { get; set; }
    [JsonPropertyName("maxColumns")] public int? MaxColumns { get; set; }  // with "grid"
    [JsonPropertyName("maxRows")] public int? MaxRows { get; set; }
    [JsonPropertyName("exactSize")] public bool? ExactSize { get; set; }  // no fewer, either
    [JsonPropertyName("fill")] public string? Fill { get; set; }  // one of Fills; null: as the folder it is in, or as one reads
    // A live folder shows what is in this directory at the moment (src\shell\live.h): a path, or
    // shell:Downloads and the like. What was in it before stays in Items, unseen.
    [JsonPropertyName("live")] public string? Live { get; set; }
    [JsonPropertyName("liveCount")] public int? LiveCount { get; set; }
    [JsonPropertyName("liveOrder")] public string? LiveOrder { get; set; }  // "name"; null: the newest first
    // Everything in it opens at once without the question whether it should.
    [JsonPropertyName("openAllUnasked")] public bool? OpenAllUnasked { get; set; }
    // The bar under it is for open programs right in it only, not for those in folders inside.
    [JsonPropertyName("markDirect")] public bool? MarkDirect { get; set; }
    // Folders: what their picture is (FolderArt); null is the usual one, made from what is inside.
    [JsonPropertyName("iconStyle")] public string? IconStyle { get; set; }
    [JsonPropertyName("picture")] public string? Picture { get; set; }  // the user's own, a file in icons\
    // What that has on it, so that it is not taken for an app's: one of FolderArt's, or "none". Null: what Settings says.
    [JsonPropertyName("overlay")] public string? Overlay { get; set; }
    [JsonPropertyName("overlayColor")] public string? OverlayColor { get; set; }  // "#RRGGBB"; null: the one it comes in
    [JsonPropertyName("overlayWidth")] public int? OverlayWidth { get; set; }     // of its line
    [JsonIgnore] public OverlayLook? OwnOverlay
    {
        get => Overlay == null ? null : new(Overlay, OverlayColor, OverlayWidth);
        set => (Overlay, OverlayColor, OverlayWidth) = (value?.Kind, value?.Color, value?.Width);
    }
    // Root folders. Switched off, a folder is kept but has no pin; unpinning it switches it off.
    [JsonPropertyName("disabled")] public bool? Disabled
    {
        get => _disabled;
        set { _disabled = value; Changed(); Changed(nameof(Off)); }
    }
    // The pin was there when last looked at: gone since, it has been unpinned on the taskbar.
    [JsonPropertyName("pinned")] public bool? Pinned { get; set; }
    [JsonPropertyName("items")] public ObservableCollection<Node>? Items { get; set; }

    string? _pinState, _pinNote;
    [JsonIgnore] public bool IsFolder => Kind == "folder";
    [JsonIgnore] public bool IsLive => IsFolder && !string.IsNullOrEmpty(Live);
    [JsonIgnore] public bool TakesItems => IsFolder && !IsLive;
    [JsonIgnore] public bool Off => Disabled == true;
    [JsonIgnore] public ImageSource? Image { get => _image; set { _image = value; Changed(); } }
    [JsonIgnore] public string? Problem { get => _problem; set { _problem = value; Changed(); Changed(nameof(Broken)); } }
    [JsonIgnore] public bool Broken => _problem != null;
    [JsonIgnore] public bool Expanded { get; set; }
    // Folders at the top: "pinned", "pinning" or "unpinned", and that in words. Kept by MainWindow.UpdatePin.
    [JsonIgnore] public string? PinState { get => _pinState; set { if (_pinState != value) { _pinState = value; Changed(); } } }
    [JsonIgnore] public string? PinNote { get => _pinNote; set { if (_pinNote != value) { _pinNote = value; Changed(); } } }
    // While something is dragged over it: "before", "after", "into" or nothing.
    [JsonIgnore] public string? DropMark { get => _dropMark; set { if (_dropMark != value) { _dropMark = value; Changed(); } } }
    // The folders among the items, for the sidebar.
    [JsonIgnore] public ICollectionView? Subfolders =>
        Items == null ? null : _subfolders ??= new ListCollectionView(Items) { Filter = item => ((Node)item).IsFolder };

    public event PropertyChangedEventHandler? PropertyChanged;
    void Changed([CallerMemberName] string? name = null) => PropertyChanged?.Invoke(this, new(name));

    public static Node NewFolder(string name) => new() { Kind = "folder", Name = name, Items = new() };

    public override string ToString() => Name;  // what screen readers say

    public IEnumerable<Node> Descendants()
    {
        foreach (var child in Items ?? Enumerable.Empty<Node>())
        {
            yield return child;
            foreach (var below in child.Descendants()) yield return below;
        }
    }
}

// The program that is to show directories: FileManagers.cs knows some, and TbfOpen.exe starts it.
public sealed class FileManager
{
    [JsonPropertyName("name")] public string? Name { get; set; }  // null: File Explorer
    [JsonPropertyName("program")] public string Program { get; set; } = "";
    [JsonPropertyName("open")] public string? Open { get; set; }  // its arguments for a directory
    [JsonPropertyName("show")] public string? Show { get; set; }  // and for a file in its directory; null: the directory is opened
}

// What there is on a folder's picture (FolderArt), in which colour and with how wide a line. Null: as it comes.
public sealed record OverlayLook(string Kind, string? Color = null, int? Width = null);

public sealed class Settings
{
    [JsonPropertyName("maxWidthPercent")] public int MaxWidthPercent { get; set; } = 40;
    [JsonPropertyName("maxHeightPercent")] public int MaxHeightPercent { get; set; } = 50;
    [JsonPropertyName("keepTaskbarShown")] public bool KeepTaskbarShown { get; set; } = true;
    [JsonPropertyName("markFolders")] public bool MarkFolders { get; set; } = true;
    // On the pictures of folders that do not say; null: nothing.
    [JsonPropertyName("folderOverlay")] public string? FolderOverlay { get; set; }
    [JsonPropertyName("folderOverlayColor")] public string? FolderOverlayColor { get; set; }
    [JsonPropertyName("folderOverlayWidth")] public int? FolderOverlayWidth { get; set; }
    [JsonIgnore] public OverlayLook UsualOverlay
    {
        get => new(FolderOverlay ?? FolderArt.Nothing, FolderOverlayColor, FolderOverlayWidth);
        set => (FolderOverlay, FolderOverlayColor, FolderOverlayWidth) = (value.Kind == FolderArt.Nothing ? null : value.Kind, value.Color, value.Width);
    }
    [JsonPropertyName("rustyFilesDock")] public bool RustyFilesDock { get; set; } = true;  // the editor's: RustyDock.cs
    [JsonPropertyName("fileManager")] public FileManager? FileManager { get; set; }  // null: as Windows opens them
    [JsonPropertyName("language")] public string? Language { get; set; }  // null: as Windows
    [JsonPropertyName("checkForUpdates")] public bool CheckForUpdates { get; set; } = true;  // the editor's
}

public sealed class Config
{
    [JsonPropertyName("version")] public int Version { get; set; } = 1;
    [JsonPropertyName("settings")] public Settings Settings { get; set; } = new();
    // Takes over what another reading of the file has found, in the same lists the window shows.
    public void Become(Config other)
    {
        Settings = other.Settings;
        Folders.Clear();
        foreach (var folder in other.Folders) Folders.Add(folder);
    }
    [JsonPropertyName("folders")] public ObservableCollection<Node> Folders { get; set; } = new();

    public const string AppIdPrefix = "TaskbarFolders.Folder.";

    public static string NewId() => Guid.NewGuid().ToString("N")[..12];
    public static string AppIdOf(Node folder) => string.IsNullOrEmpty(folder.AppId) ? AppIdPrefix + folder.Id : folder.AppId;
    public IEnumerable<Node> Everything() => Folders.SelectMany(f => new[] { f }.Concat(f.Descendants()));
}

// config.json and icons\ in the data directory, and copies of config.json: the one before
// (config.bak.json), and in backups\ the first of each day and any that another program had changed.
public sealed class Store
{
    static readonly JsonSerializerOptions Options = new()
    {
        WriteIndented = true,
        DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull,
        Encoder = System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping,
    };

    public string Directory { get; }
    public string ConfigPath => Path.Combine(Directory, "config.json");
    public string BackupPath => Path.Combine(Directory, "config.bak.json");
    public string IconDirectory => Path.Combine(Directory, "icons");
    public string CopyDirectory => Path.Combine(Directory, "backups");
    string Unfinished => ConfigPath + ".new";
    const int MostCopies = 20;

    // What the pictures of folders have on them where a folder does not say, by the configuration last read or written here.
    public OverlayLook UsualOverlay { get; set; } = new(FolderArt.Nothing);

    // Of config.json as this program last read or wrote it: anything else there is someone else's.
    byte[]? known;

    // What to tell the user when the folders had to be read from a copy; null when they did not.
    public string? Recovered { get; private set; }

    // Only the user's own configuration touches the Start menu; another one (--data) keeps its
    // shortcuts to itself.
    public bool IsDefault { get; }

    // Whether its folders are pinned and unpinned: the user's own configuration's are.
    public bool OnTaskbar => IsDefault;

    public Store(string? directory = null)
    {
        Directory = directory ?? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "TaskbarFolders");
        IsDefault = directory == null;
    }

    // Reads the newest copy that can be read if the file itself cannot be, or is gone while copies of it
    // are there. Throws if the file is there but neither it nor a copy can be understood: it must never
    // be overwritten then.
    public Config Load()
    {
        using var turn = new Turn();
        Recovered = null;
        Exception? problem = null;
        var there = File.Exists(ConfigPath);
        if (there)
        {
            var bytes = File.ReadAllBytes(ConfigPath);
            try
            {
                var config = Parse(bytes);
                known = SHA256.HashData(bytes);
                UsualOverlay = config.Settings.UsualOverlay;
                return config;
            }
            catch (Exception e) when (CannotRead(e)) { problem = e; }
        }
        foreach (var copy in Copies())
        {
            try
            {
                var bytes = File.ReadAllBytes(copy);
                var config = Parse(bytes);
                var when = File.GetLastWriteTime(copy);
                var aside = $"config.damaged-{Stamp(DateTime.Now)}.json";
                if (there) File.Move(ConfigPath, Path.Combine(Directory, aside), overwrite: true);
                Files.Write(ConfigPath, bytes);  // the panel reads it too
                known = SHA256.HashData(bytes);
                UsualOverlay = config.Settings.UsualOverlay;
                Recovered = there
                    ? T("Your folders were read from a copy of {0}, because config.json was damaged. It is kept as {1}.", when.ToString("g"), aside)
                    : T("Your folders were read from a copy of {0}, because config.json was missing.", when.ToString("g"));
                return config;
            }
            catch (Exception e) when (CannotRead(e) || Files.IsTrouble(e)) { problem ??= e; }
        }
        if (there) throw new InvalidDataException(problem!.Message, problem);
        UsualOverlay = new(FolderArt.Nothing);
        return new Config();
    }

    // The panel's changes are written by TbfOpen.exe (src\open\change.cpp): one at a time, and not in the
    // middle of one of ours. Should the other never let go, it is done all the same.
    sealed class Turn : IDisposable
    {
        readonly Mutex mutex = new(false, @"Local\TaskbarFolders.Config");
        readonly bool mine;
        public Turn()
        {
            try { mine = mutex.WaitOne(5000); }
            catch (AbandonedMutexException) { mine = true; }
        }
        public void Dispose()
        {
            if (mine) mutex.ReleaseMutex();
            mutex.Dispose();
        }
    }

    // What the user has chosen, without reading the folders. Null if nothing has been, or it cannot be told.
    public string? Language()
    {
        try
        {
            using var json = JsonDocument.Parse(File.ReadAllBytes(ConfigPath), new JsonDocumentOptions { AllowTrailingCommas = true });
            return json.RootElement.TryGetProperty("settings", out var settings) && settings.TryGetProperty("language", out var language)
                ? language.GetString() : null;
        }
        catch (Exception e) when (CannotRead(e) || Files.IsTrouble(e)) { return null; }
    }

    // Whether the file is another than this program last read or wrote: the panel has changed something.
    public bool ChangedElsewhere()
    {
        try { return known != null && File.Exists(ConfigPath) && !SHA256.HashData(File.ReadAllBytes(ConfigPath)).AsSpan().SequenceEqual(known); }
        catch (Exception e) when (Files.IsTrouble(e)) { return false; }
    }

    static bool CannotRead(Exception e) => e is JsonException or InvalidDataException or NotSupportedException or InvalidOperationException;

    static string Stamp(DateTime when) => when.ToString("yyyyMMdd-HHmmss", CultureInfo.InvariantCulture);

    // The newest first.
    IEnumerable<string> Copies() => new[] { Unfinished, BackupPath }.Where(File.Exists)
        .Concat(System.IO.Directory.Exists(CopyDirectory) ? System.IO.Directory.GetFiles(CopyDirectory, "config-*.json") : [])
        .OrderByDescending(File.GetLastWriteTimeUtc).ToList();

    static Config Parse(byte[] bytes)
    {
        ReadOnlySpan<byte> text = bytes;
        if (text.StartsWith("\uFEFF"u8)) text = text[3..];
        var config = JsonSerializer.Deserialize<Config>(text, Options) ?? throw new InvalidDataException("config.json is empty");
        foreach (var node in config.Everything())
        {
            if (node.Items != null) node.Kind = "folder";
            if (node.IsFolder) node.Items ??= new();
        }
        foreach (var folder in config.Folders)
        {
            folder.Kind = "folder";
            folder.Items ??= new();
            if (string.IsNullOrEmpty(folder.Id)) folder.Id = Config.NewId();
        }
        return config;
    }

    // Written beside, onto the disk, and swapped in: the panel never reads half a file, and a power cut
    // leaves the one or the other.
    public void Save(Config config)
    {
        using var turn = new Turn();
        System.IO.Directory.CreateDirectory(Directory);
        var bytes = JsonSerializer.SerializeToUtf8Bytes(config, Options);
        var there = File.Exists(ConfigPath) ? File.ReadAllBytes(ConfigPath) : null;
        if (there != null) KeepCopy(there);
        Files.WriteThrough(Unfinished, bytes);
        if (there == null) File.Move(Unfinished, ConfigPath, overwrite: true);
        else
        {
            try { File.Replace(Unfinished, ConfigPath, BackupPath, ignoreMetadataErrors: true); }
            // It can stop halfway (an antivirus holding the new file), with the old one already moved away.
            catch (IOException) when (!File.Exists(ConfigPath) && File.Exists(Unfinished)) { File.Move(Unfinished, ConfigPath); }
        }
        known = SHA256.HashData(bytes);
        UsualOverlay = config.Settings.UsualOverlay;
    }

    // The first save of a day keeps what was there before it, and so does one over a file that something
    // else has changed since. A copy that cannot be made does not stop the saving.
    void KeepCopy(byte[] there)
    {
        try
        {
            var others = known == null || !SHA256.HashData(there).AsSpan().SequenceEqual(known);
            var now = DateTime.Now;
            var copy = Path.Combine(CopyDirectory, $"config-{(others ? Stamp(now) : Stamp(now)[..8])}.json");
            for (var again = 2; others && File.Exists(copy); again++)
                copy = Path.Combine(CopyDirectory, $"config-{Stamp(now)}-{again}.json");
            if (File.Exists(copy)) return;
            Files.Write(copy, there);
            foreach (var old in System.IO.Directory.GetFiles(CopyDirectory, "config-*.json").OrderByDescending(File.GetLastWriteTimeUtc).Skip(MostCopies))
                File.Delete(old);
        }
        catch (Exception e) when (Files.IsTrouble(e)) { }
    }

    // The names of the pictures that copies of the configuration still use.
    // and what was last removed in the panel, which can be put back.
    public string InCopies() => string.Join('\n', Copies().Append(Path.Combine(Directory, "undo.json")).Where(File.Exists).Select(copy =>
    {
        try { return File.ReadAllText(copy); }
        catch (Exception e) when (Files.IsTrouble(e)) { return ""; }
    }));
}
