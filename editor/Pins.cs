// The taskbar pin of a folder: a shortcut with the folder's identity, and its icon.
using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Windows.Media.Imaging;

namespace TbfSettings;

public static class Pins
{
    static readonly int[] IconSizes = { 16, 20, 24, 32, 40, 48, 64, 256 };

    public static string Programs(Store store) => store.IsDefault
        ? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Programs), "Taskbar Folders")
        : Path.Combine(store.Directory, "programs");

    // Where Windows keeps the files of its pins. Tests have a directory of their own.
    public static string Pinned { get; internal set; } =
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),
                     @"Microsoft\Internet Explorer\Quick Launch\User Pinned\TaskBar");

    public static string StubPath => Path.Combine(AppContext.BaseDirectory, "TbfOpen.exe");

    static string FileName(Node folder)
    {
        var name = string.Concat(folder.Name.Select(c => Path.GetInvalidFileNameChars().Contains(c) ? '-' : c)).Trim().TrimEnd('.');
        return (name.Length > 0 ? name : "Folder") + ".lnk";
    }

    // The identity a folder's pin is given. Windows holds a button's name by its identity for as long as
    // Explorer runs, so a folder that is renamed or repainted takes another one: its own, then a few
    // characters that stand for the name and picture it has now (the icon file is named after its content).
    // So does one that opens by a copy of this program that is not the installed one.
    static string Identity(Node folder, string icon) =>
        Config.AppIdPrefix + folder.Id + "." + Convert.ToHexString(SHA256.HashData(
            Encoding.UTF8.GetBytes(folder.Name + "\n" + Path.GetFileName(icon) + (Installed ? "" : "\n" + StubPath))))[..8].ToLowerInvariant();

    public static bool Installed => StubPath.StartsWith(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
        "Programs", "TaskbarFolders") + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase);

    // Whether a pin of this identity is this folder's: the one it goes by in the configuration, or one
    // given to it here.
    public static bool Belongs(string identity, Node folder)
    {
        if (identity.Equals(Config.AppIdOf(folder), StringComparison.OrdinalIgnoreCase)) return true;
        var own = Config.AppIdPrefix + folder.Id;
        return folder.Id is { Length: > 0 } && (identity.Equals(own, StringComparison.OrdinalIgnoreCase) ||
                                        identity.StartsWith(own + ".", StringComparison.OrdinalIgnoreCase));
    }

    // The identity a shortcut of ours was made with, told by what it starts the stub with. Null if the
    // shortcut is not ours.
    static string? IdentityOf(ShellInterop.Shortcut? link)
    {
        if (link == null || !link.Target.EndsWith("TbfOpen.exe", StringComparison.OrdinalIgnoreCase)) return null;
        var words = link.Arguments.Split(' ', 2);
        if (words.Length != 2) return null;
        return words[0] == "--appid" ? words[1] : words[0] == "--open" ? Config.AppIdPrefix + words[1] : null;
    }

    static bool IsFor(string file, Node folder) =>
        IdentityOf(ShellInterop.ReadShortcut(file)) is { } identity && Belongs(identity, folder);

    // Two folders may share a name, and each needs a shortcut of its own: the second gets "(2)".
    static string ShortcutPath(Store store, Node folder)
    {
        // The one it has, if that is still named for it; only then a free name.
        var had = Directory.Exists(Programs(store))
            ? Directory.GetFiles(Programs(store), "*.lnk").FirstOrDefault(file =>
                NamedFor(file, folder) && IsFor(file, folder))
            : null;
        if (had != null) return had;
        var stem = Path.GetFileNameWithoutExtension(FileName(folder));
        for (var n = 1; ; n++)
        {
            var path = Path.Combine(Programs(store), n == 1 ? stem + ".lnk" : $"{stem} ({n}).lnk");
            var link = File.Exists(path) ? ShellInterop.ReadShortcut(path) : null;
            if (link == null) return path;
        }
    }

    // Whether a shortcut's file name is still one this folder would be given.
    static bool NamedFor(string file, Node folder)
    {
        string name = Path.GetFileNameWithoutExtension(file), stem = Path.GetFileNameWithoutExtension(FileName(folder));
        return name.Equals(stem, StringComparison.OrdinalIgnoreCase)
               || name.StartsWith(stem + " (", StringComparison.OrdinalIgnoreCase) && name.EndsWith(')');
    }

    static byte[] IconFile(Store store, Node folder)
    {
        var images = new List<byte[]>();
        foreach (var size in IconSizes)
        {
            var encoder = new PngBitmapEncoder();
            encoder.Frames.Add(BitmapFrame.Create(FolderArt.Draw(store, folder, size)));
            using var memory = new MemoryStream();
            encoder.Save(memory);
            images.Add(memory.ToArray());
        }
        using var file = new MemoryStream();
        var writer = new BinaryWriter(file);
        writer.Write((ushort)0);
        writer.Write((ushort)1);  // an icon
        writer.Write((ushort)images.Count);
        int offset = 6 + 16 * images.Count;
        for (int i = 0; i < images.Count; i++)
        {
            writer.Write((byte)(IconSizes[i] >= 256 ? 0 : IconSizes[i]));
            writer.Write((byte)(IconSizes[i] >= 256 ? 0 : IconSizes[i]));
            writer.Write((byte)0);
            writer.Write((byte)0);
            writer.Write((ushort)1);
            writer.Write((ushort)32);
            writer.Write(images[i].Length);
            writer.Write(offset);
            offset += images[i].Length;
        }
        foreach (var image in images) writer.Write(image);
        writer.Flush();
        return file.ToArray();
    }

    // Whether two .ico files made above look the same in every size.
    static bool LookAlike(byte[] one, byte[] other)
    {
        static List<byte[]> Images(byte[] file)
        {
            var images = new List<byte[]>();
            for (int i = 0, at = 6; i < BitConverter.ToUInt16(file, 4); i++, at += 16)
                images.Add(file.AsSpan(BitConverter.ToInt32(file, at + 12), BitConverter.ToInt32(file, at + 8)).ToArray());
            return images;
        }
        try
        {
            List<byte[]> a = Images(one), b = Images(other);
            return a.Count > 0 && a.Count == b.Count && a.Zip(b).All(pair => FolderArt.LookAlike(pair.First, pair.Second));
        }
        catch (ArgumentException) { return false; }  // cut short
    }

    // The folder's .ico files: one, but for those of earlier pictures not yet cleared away.
    static string[] Icons(Store store, Node folder)
    {
        var directory = Path.Combine(store.Directory, "pins");
        return Directory.Exists(directory)
            ? Directory.GetFiles(directory, folder.Id + "*.ico")
            : Array.Empty<string>();
    }

    // Whether this folder was ever given a shortcut, which then has to follow it.
    public static bool Written(Store store, Node folder) => Icons(store, folder).Length > 0;

    // The pinned shortcuts of this folder, however they are named.
    public static List<string> PinnedCopies(Node folder) => Directory.Exists(Pinned)
        ? Directory.GetFiles(Pinned, "*.lnk").Where(file => IsFor(file, folder)).ToList()
        : new List<string>();

    // The identities of all our pins.
    public static List<string> PinnedIdentities() => Directory.Exists(Pinned)
        ? Directory.GetFiles(Pinned, "*.lnk").Select(file => IdentityOf(ShellInterop.ReadShortcut(file))).OfType<string>().ToList()
        : new List<string>();

    // Whether something else has a pin's file to itself at the moment.
    public static bool AnyHeld()
    {
        foreach (var file in Directory.Exists(Pinned) ? Directory.GetFiles(Pinned, "*.lnk") : Array.Empty<string>())
            try { File.Open(file, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete).Dispose(); }
            catch (FileNotFoundException) { }
            catch (Exception e) when (Files.IsTrouble(e)) { return true; }
        return false;
    }

    // Folders, by id, that Windows is asking the user about just now. It pins what is in the Start menu when the answer
    // comes, under the identity it was asked with: until then the shortcut and its picture stay as they are.
    public static readonly HashSet<string> Held = new(StringComparer.OrdinalIgnoreCase);

    // Writes the folder's icon and shortcut. Returns the shortcut, and the identity its pin should have.
    public static (string Shortcut, string Identity) Write(Store store, Node folder)
    {
        if (Held.Contains(folder.Id ?? "") && ShortcutOf(store, folder) is { } held && IdentityOf(ShellInterop.ReadShortcut(held)) is { } known)
            return (held, known);
        // Named after its content: the shell keeps what it has read of an icon file, so a picture that
        // changes has to arrive as another file to reach the taskbar.
        var bytes = IconFile(store, folder);
        var icon = Path.Combine(store.Directory, "pins",
            folder.Id + "-" + Convert.ToHexString(SHA256.HashData(bytes))[..12] + ".ico");
        var shortcut = ShortcutPath(store, folder);
        var there = File.Exists(shortcut) ? ShellInterop.ReadShortcut(shortcut) : null;
        // The picture it has stays if the new one looks the same: another file is another identity, and that another pin.
        if (there != null && !there.IconPath.Equals(icon, StringComparison.OrdinalIgnoreCase) &&
            Icons(store, folder).Contains(there.IconPath, StringComparer.OrdinalIgnoreCase) &&
            Files.Read(there.IconPath) is { } before && LookAlike(before, bytes))
            icon = there.IconPath;
        if (!File.Exists(icon)) Files.Write(icon, bytes);
        var identity = Identity(folder, icon);
        // One that is as it should be is left alone: the taskbar may be reading it at this moment.
        if (there == null || !there.Target.Equals(StubPath, StringComparison.OrdinalIgnoreCase) || there.Arguments != "--appid " + identity ||
            !there.IconPath.Equals(icon, StringComparison.OrdinalIgnoreCase) || there.Description != folder.Name)
            ShellInterop.WriteShortcut(shortcut, StubPath, "--appid " + identity, icon, identity, folder.Name);
        // Earlier pictures go, but for one that a pin still shows until it has been replaced.
        var shown = store.OnTaskbar
            ? PinnedCopies(folder).Select(copy => ShellInterop.ReadShortcut(copy)?.IconPath ?? "").Concat(RustyDock.Pictures()).ToList()
            : new List<string>();
        foreach (var old in Icons(store, folder))
            if (!old.Equals(icon, StringComparison.OrdinalIgnoreCase) && !shown.Contains(old, StringComparer.OrdinalIgnoreCase))
                File.Delete(old);
        return (shortcut, identity);
    }

    // Where that is, in the Start menu.
    public static string? ShortcutOf(Store store, Node folder) => Directory.Exists(Programs(store))
        ? Directory.GetFiles(Programs(store), "*.lnk").FirstOrDefault(file => IsFor(file, folder)) : null;

    // The folder's shortcut as Write has left it, for the Dock of RustyFiles.
    public static RustyDock.Entry? Made(Store store, Node folder)
    {
        if (!Directory.Exists(Programs(store))) return null;
        var shortcut = ShortcutPath(store, folder);
        return File.Exists(shortcut) && ShellInterop.ReadShortcut(shortcut) is { } link && IdentityOf(link) is { } identity
            ? new RustyDock.Entry(folder.Id ?? "", folder.Name, identity, link.Target, link.Arguments, link.IconPath)
            : null;
    }

    // Windows names a new pin after the shortcut it is made from, and adds "(2)" while the pin being
    // replaced still has that name. Where the two would meet, the pin is made from a copy whose name
    // differs by a character that does not show.
    public static string Source(Store store, string shortcut, string replaced)
    {
        if (!Path.GetFileName(shortcut).Equals(Path.GetFileName(replaced), StringComparison.OrdinalIgnoreCase))
            return shortcut;
        var copy = Path.Combine(store.Directory, "pins", "swap", Path.GetFileNameWithoutExtension(shortcut) + "\u200B.lnk");
        Directory.CreateDirectory(Path.GetDirectoryName(copy)!);
        File.Copy(shortcut, copy, true);
        return copy;
    }

    // Pins of ours that belong to no folder at the top any more: the identities to unpin.
    public static List<string> Orphans(Config config)
    {
        var found = new List<string>();
        if (!Directory.Exists(Pinned)) return found;
        foreach (var file in Directory.GetFiles(Pinned, "*.lnk"))
            if (IdentityOf(ShellInterop.ReadShortcut(file)) is { } identity &&
                !config.Folders.Any(folder => Belongs(identity, folder)))
                found.Add(identity);
        return found;
    }

    // The Start menu entry of a folder that was renamed or removed.
    public static void RemoveStale(Store store, Config config)
    {
        if (!Directory.Exists(Programs(store))) return;
        foreach (var file in Directory.GetFiles(Programs(store), "*.lnk"))
        {
            if (IdentityOf(ShellInterop.ReadShortcut(file)) is not { } identity) continue;
            var folder = config.Folders.FirstOrDefault(f => Belongs(identity, f));
            if (folder != null && Held.Contains(folder.Id ?? "")) continue;
            if (folder == null || !NamedFor(file, folder)) File.Delete(file);
        }
    }
}
