// The configuration as the panel reads it (src\shell\config.cpp): folders, what is in them, settings.
using System.Collections.ObjectModel;
using System.ComponentModel;
using System.IO;
using System.Runtime.CompilerServices;
using System.Text.Json;
using System.Text.Json.Serialization;
using System.Windows.Data;
using System.Windows.Media;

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
    [JsonPropertyName("columns")] public int Columns { get; set; }    // 0: chosen by the panel
    // Root folders, for them and every folder opened from them. Left out of the file unless chosen.
    [JsonPropertyName("view")] public string? View { get; set; }      // "pages"; null scrolls
    [JsonPropertyName("sizing")] public string? Sizing { get; set; }  // "grid"; null: the screen's share
    [JsonPropertyName("maxColumns")] public int? MaxColumns { get; set; }  // with "grid"
    [JsonPropertyName("maxRows")] public int? MaxRows { get; set; }
    // Folders: what their picture is (FolderArt); null is the usual one, made from what is inside.
    [JsonPropertyName("iconStyle")] public string? IconStyle { get; set; }
    [JsonPropertyName("picture")] public string? Picture { get; set; }  // the user's own, a file in icons\
    // Root folders. Switched off, a folder is kept but has no pin; unpinning it switches it off.
    [JsonPropertyName("disabled")] public bool? Disabled
    {
        get => _disabled;
        set { _disabled = value; Changed(); Changed(nameof(Off)); }
    }
    // The pin was there when last looked at: gone since, it has been unpinned on the taskbar.
    [JsonPropertyName("pinned")] public bool? Pinned { get; set; }
    [JsonPropertyName("items")] public ObservableCollection<Node>? Items { get; set; }

    [JsonIgnore] public bool IsFolder => Kind == "folder";
    [JsonIgnore] public bool Off => Disabled == true;
    [JsonIgnore] public ImageSource? Image { get => _image; set { _image = value; Changed(); } }
    [JsonIgnore] public string? Problem { get => _problem; set { _problem = value; Changed(); Changed(nameof(Broken)); } }
    [JsonIgnore] public bool Broken => _problem != null;
    [JsonIgnore] public bool Expanded { get; set; }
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

public sealed class Settings
{
    [JsonPropertyName("maxWidthPercent")] public int MaxWidthPercent { get; set; } = 40;
    [JsonPropertyName("maxHeightPercent")] public int MaxHeightPercent { get; set; } = 50;
    [JsonPropertyName("keepTaskbarShown")] public bool KeepTaskbarShown { get; set; } = true;
    [JsonPropertyName("checkForUpdates")] public bool CheckForUpdates { get; set; } = true;  // the editor's
}

public sealed class Config
{
    [JsonPropertyName("version")] public int Version { get; set; } = 1;
    [JsonPropertyName("settings")] public Settings Settings { get; set; } = new();
    [JsonPropertyName("folders")] public ObservableCollection<Node> Folders { get; set; } = new();

    public const string AppIdPrefix = "TaskbarFolders.Folder.";

    public static string NewId() => Guid.NewGuid().ToString("N")[..12];
    public static string AppIdOf(Node folder) => string.IsNullOrEmpty(folder.AppId) ? AppIdPrefix + folder.Id : folder.AppId;
    public IEnumerable<Node> Everything() => Folders.SelectMany(f => new[] { f }.Concat(f.Descendants()));
}

// config.json and icons\ in the data directory.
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

    // Throws if the file is there but cannot be understood: it must never be overwritten then.
    public Config Load()
    {
        if (!File.Exists(ConfigPath)) return new Config();
        var config = JsonSerializer.Deserialize<Config>(File.ReadAllText(ConfigPath), Options)
                     ?? throw new InvalidDataException("config.json is empty");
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

    // Written beside and swapped in, so the panel never reads half a file.
    public void Save(Config config)
    {
        System.IO.Directory.CreateDirectory(Directory);
        var temporary = ConfigPath + ".new";
        File.WriteAllText(temporary, JsonSerializer.Serialize(config, Options));
        if (File.Exists(ConfigPath)) File.Replace(temporary, ConfigPath, BackupPath);
        else File.Move(temporary, ConfigPath);
    }
}
