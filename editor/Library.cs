// Building items: their names, their targets and their pictures.
using System.IO;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using static TbfSettings.Words;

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
        if (node.Target.Length == 0) return T("has none");
        if (IsAppsFolder(node.Target) || IsAddress(node.Target)) return null;
        var path = Environment.ExpandEnvironmentVariables(node.Target);
        if (!Path.IsPathRooted(path)) return null;  // found on the search path
        if (IsRemote(path))
        {
            LookLater(node, path);
            return null;
        }
        return File.Exists(path) || Directory.Exists(path) ? null : T("not found");
    }

    // On another computer, which can take a long time not to answer.
    static bool IsRemote(string path)
    {
        if (path.StartsWith(@"\\?\UNC\", StringComparison.OrdinalIgnoreCase)) return true;
        if (path.StartsWith(@"\\", StringComparison.Ordinal)) return path.Length > 2 && path[2] is not ('?' or '.');
        try { return Path.GetPathRoot(path) is { Length: > 0 } root && new DriveInfo(root).DriveType == DriveType.Network; }
        catch (Exception e) when (e is ArgumentException or IOException) { return false; }
    }

    static readonly SemaphoreSlim Looking = new(4);

    // Asked for behind the window, a few at a time, and only once the target has stood for a moment: not
    // at every letter of a server's name as it is typed.
    static async void LookLater(Node node, string path)
    {
        var target = node.Target;
        await Task.Delay(700);
        if (node.Target != target) return;
        await Looking.WaitAsync();
        bool found;
        try { found = await Task.Run(() => File.Exists(path) || Directory.Exists(path)); }
        finally { Looking.Release(); }
        if (node.Target == target) node.Problem = found ? null : T("cannot be reached now");
    }

    // What was typed as a web address, made whole: "example.com" is one too. Null if it is none.
    public static string? AddressFrom(string typed)
    {
        typed = typed.Trim();
        if (typed.Length == 0 || typed.Any(char.IsWhiteSpace)) return null;
        // A colon can be a scheme's (mailto:someone) or a port's (localhost:3000).
        var colon = typed.IndexOf(':');
        var scheme = colon > 1 && typed[..colon].All(c => char.IsAsciiLetterOrDigit(c) || c is '+' or '-' or '.') &&
                     char.IsAsciiLetter(typed[0]) && !(colon + 1 < typed.Length && char.IsAsciiDigit(typed[colon + 1]));
        if (!scheme)
            typed = (typed.StartsWith("localhost", StringComparison.OrdinalIgnoreCase) || typed.StartsWith("127.0.0.1") ? "http://" : "https://") + typed;
        if (!Uri.TryCreate(typed, UriKind.Absolute, out var uri)) return null;
        return uri.Scheme is "http" or "https" && uri.Host.Length == 0 ? null : typed;
    }

    static readonly string[] PictureTypes = { ".png", ".jpg", ".jpeg", ".bmp", ".gif", ".tif", ".tiff" };
    public static bool IsPicture(string file) => PictureTypes.Contains(Path.GetExtension(file).ToLowerInvariant());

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

    // Takes the picture of the item's target, or of another file, and keeps it beside the configuration. `icon`: which of
    // those in that file. False if there is none to be had, and the item keeps the one it has.
    public static bool Refresh(Store store, Node node, string? pictureFrom = null, int? icon = null)
    {
        node.Problem = ProblemWith(node);
        var source = pictureFrom ?? Environment.ExpandEnvironmentVariables(node.Target);
        BitmapSource? picture = null;
        if (pictureFrom == null && IsAddress(source)) picture = ShellInterop.BrowserIcon();
        else if (source.Length > 0 && !IsAddress(source))
        {
            // A picture of one's own is shown itself (the shell would give its file type's icon), whole and
            // no larger than the panel takes.
            if (icon is { } one) picture = ShellInterop.IconIn(source, one, ShellInterop.IconSize);
            else if (pictureFrom != null && IsPicture(pictureFrom))
                picture = LoadPicture(pictureFrom, users: true) is { } own ? FolderArt.Taken(own) : null;
            else
                picture = ShellInterop.Picture(source);
        }
        if (picture == null) return false;
        var file = Guid.NewGuid().ToString("N") + ".png";
        ShellInterop.SavePng(picture, Path.Combine(store.IconDirectory, file));
        node.Icon = file;
        node.Image = picture;
        return true;
    }

    // `users`: a file of the user's, which may be another by now under the name it had. Those kept here go by their content.
    public static BitmapSource? LoadPicture(string path, bool users = false)
    {
        try
        {
            var picture = new BitmapImage();
            picture.BeginInit();
            picture.CacheOption = BitmapCacheOption.OnLoad;
            if (users) picture.CreateOptions = BitmapCreateOptions.IgnoreImageCache;  // Windows' own, which goes by the name
            picture.UriSource = new Uri(path);
            picture.EndInit();
            picture.Freeze();
            return picture;
        }
        catch (Exception e) when (e is IOException or NotSupportedException or FormatException or ArgumentException
                                      or UnauthorizedAccessException or OverflowException or COMException)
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
        var copies = store.InCopies();
        foreach (var file in Directory.GetFiles(store.IconDirectory).Where(file => Path.GetExtension(file).ToLowerInvariant() is ".png" or ".ico"))
        {
            var name = Path.GetFileName(file);
            if (used.Contains(name) || copies.Contains(name, StringComparison.OrdinalIgnoreCase)) continue;
            try { File.Delete(file); }
            catch (Exception e) when (Files.IsTrouble(e)) { }  // another time
        }
    }
}
