// What a drag brings in: files and folders by their paths, apps and other shell items that have no
// path (dragged from shell:AppsFolder), and web addresses (dragged from a browser).
using System.IO;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;
using System.Text;
using System.Windows;
using IDataObject = System.Windows.IDataObject;

namespace TbfSettings;

public static class Incoming
{
    public sealed record Thing(string Target, string? Name);

    const string IdList = "Shell IDList Array", Url = "UniformResourceLocatorW", Descriptor = "FileGroupDescriptorW";
    const string AppsFolder = @"::{4234d49b-0245-4df3-b780-3893943456e1}\";

    [DllImport("shell32.dll")] static extern IntPtr ILCombine(IntPtr folder, IntPtr item);
    [DllImport("shell32.dll")] static extern void ILFree(IntPtr list);
    [DllImport("shell32.dll")] static extern int SHGetNameFromIDList(IntPtr list, uint form, out IntPtr name);

    [ComImport, Guid("43826d1e-e718-42ee-bc55-a1e261c37bfe"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IShellItem
    {
        [PreserveSig] int BindToHandler(IntPtr context, [In] ref Guid handler, [In] ref Guid iid,
            [MarshalAs(UnmanagedType.Interface)] out System.Runtime.InteropServices.ComTypes.IDataObject result);
    }

    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    static extern int SHCreateItemFromParsingName(string path, IntPtr context, [In] ref Guid iid,
        [MarshalAs(UnmanagedType.Interface)] out IShellItem item);

    public static bool Offers(IDataObject data) =>
        data.GetDataPresent(DataFormats.FileDrop) || data.GetDataPresent(IdList) || data.GetDataPresent(Url) ||
        (data.GetDataPresent(DataFormats.UnicodeText) && data.GetData(DataFormats.UnicodeText) is string text && IsWeb(text));

    public static List<Thing> Read(IDataObject data)
    {
        // An app from the Start menu comes with its identity there, where paths belong.
        if (data.GetData(DataFormats.FileDrop) is string[] files && files.Where(Path.IsPathFullyQualified).ToList() is { Count: > 0 } paths)
            return paths.Select(file => new Thing(file, null)).ToList();
        var items = ShellItems(data);
        if (items.Count > 0) return items;
        return Address(data) is { } address ? new() { address } : new();
    }

    // What the shell itself would put on a drag of this item: how the drop is tried without a mouse.
    public static IDataObject? DataFor(string parsingName)
    {
        var item = typeof(IShellItem).GUID;
        if (SHCreateItemFromParsingName(parsingName, IntPtr.Zero, ref item, out var shellItem) != 0) return null;
        var handler = new Guid("B8C0BD9F-ED24-455c-83E6-D5390C4FE8C4");  // BHID_DataObject
        var iid = typeof(System.Runtime.InteropServices.ComTypes.IDataObject).GUID;
        return shellItem.BindToHandler(IntPtr.Zero, ref handler, ref iid, out var data) == 0 ? new DataObject(data) : null;
    }

    // "Shell IDList Array": a count, then an offset for the folder and one for each item in it.
    static List<Thing> ShellItems(IDataObject data)
    {
        var found = new List<Thing>();
        if (!data.GetDataPresent(IdList) || data.GetData(IdList) is not MemoryStream stream) return found;
        var bytes = stream.ToArray();
        if (bytes.Length < 8) return found;
        var count = BitConverter.ToUInt32(bytes, 0);
        if (count > 4096 || 8 + 4L * count > bytes.Length) return found;
        var pinned = GCHandle.Alloc(bytes, GCHandleType.Pinned);
        try
        {
            var start = pinned.AddrOfPinnedObject();
            IntPtr At(uint i)
            {
                var offset = BitConverter.ToUInt32(bytes, 4 + 4 * (int)i);
                return Whole(bytes, offset) ? start + (int)offset : IntPtr.Zero;
            }
            var folder = At(0);
            for (uint i = 1; i <= count && folder != IntPtr.Zero; i++)
            {
                var child = At(i);
                if (child == IntPtr.Zero) continue;
                var full = ILCombine(folder, child);
                if (full == IntPtr.Zero) continue;
                var parsing = Name(full, 0x80028000 /* SIGDN_DESKTOPABSOLUTEPARSING */);
                var shown = Name(full, 0 /* SIGDN_NORMALDISPLAY */);
                ILFree(full);
                if (parsing != null) found.Add(new Thing(TargetOf(parsing), shown));
            }
        }
        finally { pinned.Free(); }
        return found;
    }

    // Whether the ID list at `offset` ends within what was handed over: one size after another, to a zero.
    // The shell follows them wherever they lead.
    public static bool Whole(byte[] bytes, uint offset)
    {
        for (long at = offset; at + 2 <= bytes.Length;)
        {
            int size = BitConverter.ToUInt16(bytes, (int)at);
            if (size == 0) return true;
            if (size < 2) return false;
            at += size;
        }
        return false;
    }

    // An installed app is named by its identity alone, so whether it is one has to be asked.
    static string TargetOf(string parsing)
    {
        if (parsing.StartsWith(AppsFolder, StringComparison.OrdinalIgnoreCase)) parsing = parsing[AppsFolder.Length..];
        else if (parsing.StartsWith("::", StringComparison.Ordinal)) return "shell:" + parsing;
        else if (Path.IsPathRooted(parsing) || parsing.Contains("://")) return parsing;
        var app = @"shell:AppsFolder\" + parsing;
        var iid = typeof(IShellItem).GUID;
        return SHCreateItemFromParsingName(app, IntPtr.Zero, ref iid, out _) == 0 ? app : parsing;
    }

    static string? Name(IntPtr list, uint form)
    {
        if (SHGetNameFromIDList(list, form, out var name) != 0) return null;
        var text = Marshal.PtrToStringUni(name);
        Marshal.FreeCoTaskMem(name);
        return text;
    }

    static bool IsWeb(string text) =>
        (text.StartsWith("http://", StringComparison.OrdinalIgnoreCase) || text.StartsWith("https://", StringComparison.OrdinalIgnoreCase))
        && text.Length < 2048 && !text.Any(char.IsWhiteSpace);

    static Thing? Address(IDataObject data)
    {
        string? address = null;
        if (data.GetDataPresent(Url) && data.GetData(Url) is MemoryStream url)
            address = Encoding.Unicode.GetString(url.ToArray()).Split('\0')[0];
        if (address == null && data.GetData(DataFormats.UnicodeText) is string text) address = text.Trim();
        if (address == null || !IsWeb(address)) return null;
        return new Thing(address, TitleOf(data) ?? (Uri.TryCreate(address, UriKind.Absolute, out var uri) ? uri.Host : address));
    }

    // A browser offers the link as a file too, named after the page.
    static string? TitleOf(IDataObject data)
    {
        if (!data.GetDataPresent(Descriptor) || data.GetData(Descriptor) is not MemoryStream stream) return null;
        var bytes = stream.ToArray();
        const int NameAt = 4 + 72, NameBytes = 520;  // past the count and the first descriptor's fields
        if (bytes.Length < NameAt + NameBytes) return null;
        var name = Encoding.Unicode.GetString(bytes, NameAt, NameBytes).Split('\0')[0];
        name = Path.GetFileNameWithoutExtension(name).Trim();
        return name.Length > 0 ? name : null;
    }
}
