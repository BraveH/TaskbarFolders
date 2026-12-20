// Building items: their names, their targets and their pictures.
using System.IO;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace TbfSettings;

public static class Library
{
    static readonly Dictionary<string, ImageSource?> Cache = new(StringComparer.OrdinalIgnoreCase);

    public static bool IsAppsFolder(string target) => target.StartsWith("shell:", StringComparison.OrdinalIgnoreCase);
    public static bool IsAddress(string target) => target.Contains("://") || target.StartsWith("mailto:", StringComparison.OrdinalIgnoreCase);

    // Null when the target looks fine.
    public static string? ProblemWith(Node node)
    {
        if (node.IsFolder) return null;
        if (node.Target.Length == 0) return "no target";
        if (IsAppsFolder(node.Target) || IsAddress(node.Target)) return null;
        var path = Environment.ExpandEnvironmentVariables(node.Target);
        if (!Path.IsPathRooted(path)) return null;  // found on the search path
        return File.Exists(path) || Directory.Exists(path) ? null : "not found";
    }

    // An item for something dropped that says its own name: an app without a file, a web address.
    public static Node FromThing(Store store, Incoming.Thing thing)
    {
        if (string.IsNullOrEmpty(thing.Name) || File.Exists(thing.Target) || Directory.Exists(thing.Target))
            return FromPath(store, thing.Target);
        var node = new Node { Name = thing.Name, Target = thing.Target };
        Refresh(store, node);
        return node;
    }

    // A name, target and picture for a dropped or chosen file or folder.
    public static Node FromPath(Store store, string path)
    {
        var name = Directory.Exists(path) ? Path.GetFileName(path.TrimEnd('\\')) : Path.GetFileNameWithoutExtension(path);
        var node = new Node { Name = name.Length > 0 ? name : path, Target = path };
        Refresh(store, node);
        return node;
    }

    // Takes the picture of the item's target and keeps it beside the configuration.
    public static void Refresh(Store store, Node node, string? pictureFrom = null)
    {
        node.Problem = ProblemWith(node);
        var source = pictureFrom ?? Environment.ExpandEnvironmentVariables(node.Target);
        BitmapSource? picture = null;
        if (pictureFrom == null && IsAddress(source)) picture = ShellInterop.BrowserIcon();
        else if (source.Length > 0 && !IsAddress(source))
        {
            if (pictureFrom != null && pictureFrom.EndsWith(".png", StringComparison.OrdinalIgnoreCase) && File.Exists(pictureFrom))
                picture = LoadPicture(pictureFrom);
            else
                picture = ShellInterop.Picture(source);
        }
        if (picture == null) return;
        var file = Guid.NewGuid().ToString("N") + ".png";
        ShellInterop.SavePng(picture, Path.Combine(store.IconDirectory, file));
        node.Icon = file;
        node.Image = picture;
    }

    public static BitmapSource? LoadPicture(string path)
    {
        try
        {
            var picture = new BitmapImage();
            picture.BeginInit();
            picture.CacheOption = BitmapCacheOption.OnLoad;
            picture.UriSource = new Uri(path);
            picture.EndInit();
            picture.Freeze();
            return picture;
        }
        catch (Exception e) when (e is IOException or NotSupportedException or UriFormatException or ArgumentException)
        {
            return null;
        }
    }

    // What the tree shows for a node.
    public static void Show(Store store, Node node)
    {
        if (node.IsFolder)
        {
            foreach (var child in node.Items!) Show(store, child);
            node.Image = FolderArt.Draw(store, node, 64);
            return;
        }
        node.Problem = ProblemWith(node);
        if (node.Icon.Length == 0) return;
        var path = Path.Combine(store.IconDirectory, node.Icon);
        if (!Cache.TryGetValue(path, out var image)) Cache[path] = image = LoadPicture(path);
        node.Image = image;
    }

    // Removes pictures nothing refers to any more.
    public static void Tidy(Store store, Config config)
    {
        if (!Directory.Exists(store.IconDirectory)) return;
        var used = new HashSet<string>(config.Everything().SelectMany(n => new[] { n.Icon, n.Picture ?? "" }),
            StringComparer.OrdinalIgnoreCase);
        if (File.Exists(store.BackupPath))
        {
            var backup = File.ReadAllText(store.BackupPath);
            foreach (var file in Directory.GetFiles(store.IconDirectory, "*.png"))
                if (backup.Contains(Path.GetFileName(file), StringComparison.OrdinalIgnoreCase)) used.Add(Path.GetFileName(file));
        }
        foreach (var file in Directory.GetFiles(store.IconDirectory, "*.png"))
            if (!used.Contains(Path.GetFileName(file))) File.Delete(file);
    }
}
