// The Windows shell: pictures of files and apps, shortcuts, the list of installed apps.
using System.IO;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;
using System.Text;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace TbfSettings;

public static class ShellInterop
{
    public const int IconSize = 96;  // enough for 400 % scaling of a 24 px icon

    [ComImport, Guid("bcc18b79-ba16-442f-80c4-8a59c30c463b"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IShellItemImageFactory
    {
        [PreserveSig] int GetImage(NativeSize size, int flags, out IntPtr bitmap);
    }

    [StructLayout(LayoutKind.Sequential)]
    struct NativeSize { public int Width, Height; }

    [StructLayout(LayoutKind.Sequential)]
    struct Bitmap
    {
        public int Type, Width, Height, WidthBytes;
        public ushort Planes, BitsPixel;
        public IntPtr Bits;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct BitmapInfoHeader
    {
        public int Size, Width, Height;
        public short Planes, BitCount;
        public int Compression, SizeImage, XPelsPerMeter, YPelsPerMeter, ClrUsed, ClrImportant;
    }

    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    static extern int SHCreateItemFromParsingName(string path, IntPtr bindContext, [In] ref Guid riid,
        [MarshalAs(UnmanagedType.Interface)] out IShellItemImageFactory item);

    [DllImport("gdi32.dll")] static extern int GetObject(IntPtr handle, int size, out Bitmap bitmap);
    [DllImport("gdi32.dll")] static extern bool DeleteObject(IntPtr handle);
    [DllImport("gdi32.dll")] static extern IntPtr CreateCompatibleDC(IntPtr dc);
    [DllImport("gdi32.dll")] static extern bool DeleteDC(IntPtr dc);
    [DllImport("gdi32.dll")]
    static extern int GetDIBits(IntPtr dc, IntPtr bitmap, uint start, uint lines, byte[] bits, ref BitmapInfoHeader info, uint usage);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern uint PrivateExtractIcons(string file, int index, int width, int height, [Out] IntPtr[] icons, [Out] uint[] ids, uint count, uint flags);

    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    static extern uint ExtractIconEx(string file, int index, IntPtr large, IntPtr small, uint count);

    [DllImport("user32.dll")] static extern bool DestroyIcon(IntPtr icon);

    // The icon inside a program or icon file, scaled to the size asked for. The shell's own image
    // factory puts a program without a large icon as a small one in the middle of a frame.
    static BitmapSource? Extracted(string file, int index, int size)
    {
        var extension = Path.GetExtension(file).ToLowerInvariant();
        return extension is ".exe" or ".ico" or ".dll" && File.Exists(file) ? IconIn(file, index, size) : null;
    }

    // What programs and libraries of icons are called. Each can hold any number.
    static readonly string[] Libraries = { ".exe", ".dll", ".icl", ".cpl", ".ocx", ".scr", ".mun" };

    // How many icons there are in it; null for a file of another kind.
    public static int? IconsIn(string file) =>
        !Libraries.Contains(Path.GetExtension(file).ToLowerInvariant()) || !File.Exists(file) ? null
        : Math.Max(0, (int)ExtractIconEx(file, -1, IntPtr.Zero, IntPtr.Zero, 0));

    // One of them, the first being 0; null if there is none there.
    public static BitmapSource? IconIn(string file, int index, int size) => IconsIn(file, index, 1, size)[0];

    // So many of them in a row, which takes the file in hand once and not for each.
    public static BitmapSource?[] IconsIn(string file, int index, int count, int size)
    {
        var icons = new IntPtr[count];
        var pictures = new BitmapSource?[count];
        if (PrivateExtractIcons(file, index, size, size, icons, new uint[count], (uint)count, 0) is 0 or uint.MaxValue) return pictures;
        for (var i = 0; i < count; i++)
            if (icons[i] != IntPtr.Zero) pictures[i] = Pictured(icons[i]);
        return pictures;
    }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern IntPtr LoadLibraryEx(string file, IntPtr reserved, uint flags);
    [DllImport("kernel32.dll")] static extern bool FreeLibrary(IntPtr module);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern IntPtr FindResource(IntPtr module, IntPtr name, IntPtr type);
    [DllImport("kernel32.dll")] static extern IntPtr LoadResource(IntPtr module, IntPtr resource);
    [DllImport("kernel32.dll")] static extern IntPtr LockResource(IntPtr loaded);
    [DllImport("kernel32.dll")] static extern int SizeofResource(IntPtr module, IntPtr resource);

    // The images one icon is made of, as they are. The small ones are drawn for their size, often simpler and larger in their
    // square, and no shrinking of the large one comes near them. Empty if there is no such icon.
    public static List<BitmapSource> ImagesOf(string file, int index)
    {
        if (!File.Exists(file)) return new();
        var sides = Path.GetExtension(file).Equals(".ico", StringComparison.OrdinalIgnoreCase) ? SidesIn(file) : SidesIn(file, index);
        return sides.Select(side => IconIn(file, index, side)).OfType<BitmapSource>().ToList();
    }

    // How large they are in an icon file: its list says so, with 0 for 256.
    static List<int> SidesIn(string file)
    {
        var bytes = Files.Read(file);
        if (bytes == null || bytes.Length < 6) return new();
        return Enumerable.Range(0, BitConverter.ToUInt16(bytes, 4)).Select(i => 6 + 16 * i).TakeWhile(at => at + 16 <= bytes.Length)
            .Select(at => bytes[at] == 0 ? 256 : bytes[at]).Distinct().Order().ToList();
    }

    // And in a program: Windows says which of them it takes for a size, and each begins with how large it is.
    static List<int> SidesIn(string file, int index)
    {
        var sides = new SortedSet<int>();
        const uint AsDataFile = 0x2, AsImageResource = 0x20;
        var module = LoadLibraryEx(file, IntPtr.Zero, AsDataFile | AsImageResource);
        try
        {
            foreach (var asked in new[] { 16, 20, 24, 30, 32, 36, 40, 48, 60, 64, 72, 80, 96, 128, 256 })
            {
                var icons = new IntPtr[1];
                var ids = new uint[1];
                if (PrivateExtractIcons(file, index, asked, asked, icons, ids, 1, 0) is 0 or uint.MaxValue || icons[0] == IntPtr.Zero) continue;
                DestroyIcon(icons[0]);
                sides.Add(SideOf(module, ids[0]) ?? asked);
            }
        }
        finally { if (module != IntPtr.Zero) FreeLibrary(module); }
        return sides.ToList();
    }

    // Null if it cannot be told.
    static int? SideOf(IntPtr module, uint id)
    {
        const int Icon = 3;
        var resource = module == IntPtr.Zero ? IntPtr.Zero : FindResource(module, (IntPtr)id, (IntPtr)Icon);
        if (resource == IntPtr.Zero || SizeofResource(module, resource) < 24) return null;
        var data = LockResource(LoadResource(module, resource));
        if (data == IntPtr.Zero) return null;
        var side = Marshal.ReadInt32(data) == 0x474E5089  // a PNG file; else a bitmap's header
            ? System.Net.IPAddress.NetworkToHostOrder(Marshal.ReadInt32(data, 16)) : Marshal.ReadInt32(data, 4);
        return side is >= 8 and <= 256 ? side : null;
    }

    // Where a program, an icon file or a shortcut has its icon; null for another kind of file.
    public static (string File, int Index)? IconPlace(string file)
    {
        var index = 0;
        if (file.EndsWith(".lnk", StringComparison.OrdinalIgnoreCase) && File.Exists(file) && ReadShortcut(file) is { } link)
            (file, index) = link.IconPath.Length > 0 ? (Environment.ExpandEnvironmentVariables(link.IconPath), link.IconIndex) : (link.Target, 0);
        return Path.GetExtension(file).ToLowerInvariant() is ".exe" or ".ico" or ".dll" && File.Exists(file) ? (file, index) : null;
    }

    // The icon is let go of with this.
    static BitmapSource Pictured(IntPtr icon)
    {
        try
        {
            var source = System.Windows.Interop.Imaging.CreateBitmapSourceFromHIcon(icon, System.Windows.Int32Rect.Empty,
                BitmapSizeOptions.FromEmptyOptions());
            var converted = new FormatConvertedBitmap(source, PixelFormats.Pbgra32, null, 0);
            var pixels = new byte[converted.PixelWidth * converted.PixelHeight * 4];
            converted.CopyPixels(pixels, converted.PixelWidth * 4, 0);
            var picture = BitmapSource.Create(converted.PixelWidth, converted.PixelHeight, 96, 96, PixelFormats.Pbgra32, null,
                pixels, converted.PixelWidth * 4);
            picture.Freeze();
            return picture;
        }
        finally { DestroyIcon(icon); }
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct StockIconInfo
    {
        public int Size;
        public IntPtr Icon;
        public int SystemImage, Index;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)] public string Path;
    }

    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    static extern int SHGetStockIconInfo(int id, uint flags, ref StockIconInfo info);

    // Windows' own picture of a folder.
    public static BitmapSource? FolderIcon(int size)
    {
        var info = new StockIconInfo { Size = Marshal.SizeOf<StockIconInfo>() };
        // SIID_FOLDER; no flags: say where the icon is, not load it at one fixed size.
        return SHGetStockIconInfo(3, 0, ref info) == 0 ? Extracted(info.Path, info.Index, size) : null;
    }

    // The picture of whatever opens web addresses, for items that are one.
    public static BitmapSource? BrowserIcon(int size = IconSize)
    {
        var program = Microsoft.Win32.Registry.GetValue(
            @"HKEY_CURRENT_USER\Software\Microsoft\Windows\Shell\Associations\UrlAssociations\https\UserChoice", "ProgId",
            null) as string;
        if (program == null) return null;
        var icon = Microsoft.Win32.Registry.GetValue($@"HKEY_CLASSES_ROOT\{program}\DefaultIcon", "", null) as string;
        if (icon == null) return null;
        var comma = icon.LastIndexOf(',');
        var index = comma > 0 && int.TryParse(icon.AsSpan(comma + 1), out var n) ? n : 0;
        var file = (comma > 0 ? icon[..comma] : icon).Trim('"');
        return Extracted(Environment.ExpandEnvironmentVariables(file), index, size);
    }

    // The icon of a file, a shortcut or a "shell:AppsFolder\..." app; null if there is none.
    public static BitmapSource? Picture(string parsingName, int size = IconSize)
    {
        if (parsingName.EndsWith(".lnk", StringComparison.OrdinalIgnoreCase) && File.Exists(parsingName))
        {
            var link = ReadShortcut(parsingName);
            var from = Environment.ExpandEnvironmentVariables(link?.IconPath ?? "");
            var own = from.Length > 0 ? Extracted(from, link!.IconIndex, size)
                : link is { Target.Length: 0 } ? PointedAt(parsingName, size)
                : link != null ? Extracted(link.Target, 0, size) : null;
            if (own != null) return own;
        }
        else if (Extracted(parsingName, 0, size) is { } inside) return inside;
        else if (Unplated(parsingName, size) is { } plain) return plain;

        var iid = typeof(IShellItemImageFactory).GUID;
        if (SHCreateItemFromParsingName(parsingName, IntPtr.Zero, ref iid, out var factory) != 0) return null;
        return FromFactory(factory, size);
    }

    [ComImport, Guid("7e9fb0d3-919f-4307-ab2e-9b1860310c93"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IShellItem2
    {
        void BindToHandler(); void GetParent(); void GetDisplayName(); void GetAttributes(); void Compare();
        void GetPropertyStore(); void GetPropertyStoreWithCreateObject(); void GetPropertyStoreForKeys(); void GetPropertyDescriptionList();
        void Update(); void GetProperty(); void GetCLSID(); void GetFileTime(); void GetInt32();
        [PreserveSig] int GetString([In] ref PropertyKey key, [MarshalAs(UnmanagedType.LPWStr)] out string? value);
    }

    [DllImport("shell32.dll", CharSet = CharSet.Unicode, EntryPoint = "SHCreateItemFromParsingName")]
    static extern int ItemNamed(string path, IntPtr context, [In] ref Guid iid, [MarshalAs(UnmanagedType.Interface)] out IShellItem2 item);

    // An app from the Store as the taskbar shows it. The shell gives it on a plate of colour, made for the tiles of Windows 8;
    // the picture without is beside it in the app's package, named after its size: AppList.targetsize-96_altform-unplated.png.
    // TbfOpen.exe does the same for what is dropped on a panel (open\drop.cpp).
    static BitmapSource? Unplated(string parsingName, int size)
    {
        if (!parsingName.StartsWith(@"shell:AppsFolder\", StringComparison.OrdinalIgnoreCase)) return null;
        var iid = typeof(IShellItem2).GUID;
        if (ItemNamed(parsingName, IntPtr.Zero, ref iid, out var item) != 0) return null;
        try
        {
            var installed = new PropertyKey { Format = new Guid("9F4C2855-9F79-4B39-A8D0-E1D42DE1D5F3"), Id = 15 };
            var smallLogo = new PropertyKey { Format = new Guid("86D40B4D-9069-443C-819A-2A54090DCCEC"), Id = 2 };
            if (item.GetString(ref installed, out var package) != 0 || item.GetString(ref smallLogo, out var logo) != 0 ||
                string.IsNullOrEmpty(package) || string.IsNullOrEmpty(logo))
                return null;
            var file = Path.Combine(package, logo);
            var light = Microsoft.Win32.Registry.GetValue(@"HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize",
                "SystemUsesLightTheme", 0) is 1;
            var best = Directory.EnumerateFiles(Path.GetDirectoryName(file)!, Path.GetFileNameWithoutExtension(file) + "*unplated*.png")
                .Where(one => !Path.GetFileName(one).Contains("contrast", StringComparison.OrdinalIgnoreCase))
                .Select(one => (File: one, Side: SideOf(one), Light: one.Contains("lightunplated", StringComparison.OrdinalIgnoreCase)))
                .Where(one => one.Side is > 0 and <= 256)
                // The one for this theme, if there are two; then the smallest that is large enough, or else the largest.
                .OrderByDescending(one => one.Light == light).ThenBy(one => one.Side >= size ? one.Side : 1000 - one.Side)
                .FirstOrDefault();
            if (best.File == null) return null;
            var picture = new FormatConvertedBitmap(BitmapFrame.Create(new Uri(best.File), BitmapCreateOptions.None, BitmapCacheOption.OnLoad),
                PixelFormats.Pbgra32, null, 0);
            picture.Freeze();
            return picture;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or NotSupportedException or ArgumentException or
                                  FormatException or COMException)
        {
            return null;  // the shell's, then
        }
        finally { Marshal.ReleaseComObject(item); }
    }

    static int SideOf(string file)
    {
        const string Before = "targetsize-";
        var at = file.LastIndexOf(Before, StringComparison.OrdinalIgnoreCase);
        return at >= 0 && int.TryParse(new string(file.Skip(at + Before.Length).TakeWhile(char.IsAsciiDigit).ToArray()), out var side) ? side : 0;
    }

    // A shortcut to a Store app has no target file, and as a file it shows a blank page: its picture
    // is that of the app it names.
    static BitmapSource? PointedAt(string shortcut, int size)
    {
        var type = Type.GetTypeFromProgID("Shell.Application");
        if (type == null) return null;
        dynamic shell = Activator.CreateInstance(type)!;
        dynamic folder = shell.NameSpace(Path.GetDirectoryName(shortcut));
        dynamic item = folder?.ParseName(Path.GetFileName(shortcut))!;
        if (item == null) return null;
        var target = item.ExtendedProperty("System.Link.TargetParsingPath") as string;
        return target != null && target.Contains('!') ? Picture(@"shell:AppsFolder\" + target, size) : null;
    }

    static BitmapSource? FromFactory(IShellItemImageFactory factory, int size)
    {
        var bitmap = IntPtr.Zero;
        try
        {
            const int BiggerSizeOk = 0x1, IconOnly = 0x4;
            if (factory.GetImage(new NativeSize { Width = size, Height = size }, BiggerSizeOk | IconOnly, out bitmap) != 0)
                return null;
            return Convert(bitmap);
        }
        finally
        {
            if (bitmap != IntPtr.Zero) DeleteObject(bitmap);
            Marshal.ReleaseComObject(factory);
        }
    }

    static BitmapSource? Convert(IntPtr handle)
    {
        if (GetObject(handle, Marshal.SizeOf<Bitmap>(), out var bitmap) == 0 || bitmap.Width <= 0 || bitmap.Height == 0)
            return null;
        int width = bitmap.Width, height = Math.Abs(bitmap.Height);
        var header = new BitmapInfoHeader
        {
            Size = Marshal.SizeOf<BitmapInfoHeader>(), Width = width, Height = -height,  // top row first
            Planes = 1, BitCount = 32,
        };
        var pixels = new byte[width * height * 4];
        var dc = CreateCompatibleDC(IntPtr.Zero);
        try
        {
            if (GetDIBits(dc, handle, 0, (uint)height, pixels, ref header, 0) != height) return null;
        }
        finally { DeleteDC(dc); }
        bool anyAlpha = false;
        for (int i = 3; i < pixels.Length && !anyAlpha; i += 4) anyAlpha = pixels[i] != 0;
        if (!anyAlpha)
            for (int i = 3; i < pixels.Length; i += 4) pixels[i] = 255;
        var source = BitmapSource.Create(width, height, 96, 96, PixelFormats.Pbgra32, null, pixels, width * 4);
        source.Freeze();
        return source;
    }

    public static void SavePng(BitmapSource picture, string path)
    {
        var encoder = new PngBitmapEncoder();
        encoder.Frames.Add(BitmapFrame.Create(picture));
        using var memory = new MemoryStream();
        encoder.Save(memory);
        Files.Write(path, memory.ToArray());
    }

    // ---- shortcuts ------------------------------------------------------------------------

    [ComImport, Guid("00021401-0000-0000-C000-000000000046")]
    class ShellLink { }

    [ComImport, Guid("000214F9-0000-0000-C000-000000000046"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IShellLinkW
    {
        void GetPath([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder file, int max, IntPtr findData, uint flags);
        void GetIDList(out IntPtr list);
        void SetIDList(IntPtr list);
        void GetDescription([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder name, int max);
        void SetDescription([MarshalAs(UnmanagedType.LPWStr)] string name);
        void GetWorkingDirectory([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder directory, int max);
        void SetWorkingDirectory([MarshalAs(UnmanagedType.LPWStr)] string directory);
        void GetArguments([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder arguments, int max);
        void SetArguments([MarshalAs(UnmanagedType.LPWStr)] string arguments);
        void GetHotkey(out short hotkey);
        void SetHotkey(short hotkey);
        void GetShowCmd(out int show);
        void SetShowCmd(int show);
        void GetIconLocation([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder path, int max, out int index);
        void SetIconLocation([MarshalAs(UnmanagedType.LPWStr)] string path, int index);
        void SetRelativePath([MarshalAs(UnmanagedType.LPWStr)] string path, uint reserved);
        void Resolve(IntPtr window, uint flags);
        void SetPath([MarshalAs(UnmanagedType.LPWStr)] string file);
    }

    [StructLayout(LayoutKind.Sequential, Pack = 4)]
    struct PropertyKey { public Guid Format; public uint Id; }

    [StructLayout(LayoutKind.Explicit, Size = 24)]
    struct PropVariant
    {
        [FieldOffset(0)] public ushort Type;
        [FieldOffset(8)] public IntPtr Pointer;
    }

    [ComImport, Guid("886D8EEB-8CF2-4446-8D02-CDBA1DBDCF99"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IPropertyStore
    {
        void GetCount(out uint count);
        void GetAt(uint index, out PropertyKey key);
        void GetValue(ref PropertyKey key, out PropVariant value);
        void SetValue(ref PropertyKey key, ref PropVariant value);
        void Commit();
    }

    [DllImport("ole32.dll")] static extern int PropVariantClear(ref PropVariant value);

    public sealed record Shortcut(string Target, string Arguments, string WorkingDirectory, string Description,
        string IconPath, int IconIndex);

    public static Shortcut? ReadShortcut(string path)
    {
        var link = (IShellLinkW)new ShellLink();
        try
        {
            ((IPersistFile)link).Load(path, 0);
            var target = new StringBuilder(1024);
            var arguments = new StringBuilder(2048);
            var directory = new StringBuilder(1024);
            var description = new StringBuilder(1024);
            link.GetPath(target, target.Capacity, IntPtr.Zero, 0);
            link.GetArguments(arguments, arguments.Capacity);
            link.GetWorkingDirectory(directory, directory.Capacity);
            link.GetDescription(description, description.Capacity);
            var icon = new StringBuilder(1024);
            link.GetIconLocation(icon, icon.Capacity, out var index);
            return new Shortcut(target.ToString(), arguments.ToString(), directory.ToString(), description.ToString(),
                icon.ToString(), index);
        }
        catch (COMException) { return null; }
        catch (IOException) { return null; }
        finally { Marshal.ReleaseComObject(link); }
    }

    // A shortcut with an AppUserModelID: what the taskbar identifies a pin by.
    public static void WriteShortcut(string path, string target, string arguments, string icon, string appId, string description)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        var link = (IShellLinkW)new ShellLink();
        try
        {
            link.SetPath(target);
            link.SetArguments(arguments);
            link.SetWorkingDirectory(Path.GetDirectoryName(target)!);
            link.SetDescription(description);
            if (icon.Length > 0) link.SetIconLocation(icon, 0);
            var store = (IPropertyStore)link;
            var key = new PropertyKey { Format = new Guid("9F4C2855-9F79-4B39-A8D0-E1D42DE1D5F3"), Id = 5 };
            var value = new PropVariant { Type = 31 /* VT_LPWSTR */, Pointer = Marshal.StringToCoTaskMemUni(appId) };
            try
            {
                store.SetValue(ref key, ref value);
                store.Commit();
            }
            finally { PropVariantClear(ref value); }
            ((IPersistFile)link).Save(path, true);
        }
        finally { Marshal.ReleaseComObject(link); }
    }

    // ---- the list of a pin ------------------------------------------------------------------

    [ComImport, Guid("77F10CF0-3DB5-4966-B520-B7C54FD35ED6")]
    class DestinationList { }

    [ComImport, Guid("2D3468C1-36A7-43B6-AC24-D3F02FD9607A")]
    class ObjectCollection { }

    [ComImport, Guid("6332DEBF-87B5-4670-90C0-5E57B408A49E"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface ICustomDestinationList
    {
        void SetAppID([MarshalAs(UnmanagedType.LPWStr)] string appId);
        [return: MarshalAs(UnmanagedType.IUnknown)] object BeginList(out uint slots, ref Guid wanted);
        void AppendCategory([MarshalAs(UnmanagedType.LPWStr)] string name, [MarshalAs(UnmanagedType.IUnknown)] object items);
        void AppendKnownCategory(int category);
        void AddUserTasks([MarshalAs(UnmanagedType.Interface)] IObjectCollection tasks);
        void CommitList();
        [return: MarshalAs(UnmanagedType.IUnknown)] object GetRemovedDestinations(ref Guid wanted);
        void DeleteList([MarshalAs(UnmanagedType.LPWStr)] string appId);
        void AbortList();
    }

    [ComImport, Guid("5632B1A4-E38A-400A-928A-D4CD63230295"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IObjectCollection
    {
        void GetCount(out uint count);  // the first two are IObjectArray's
        void GetAt(uint index, ref Guid wanted, [MarshalAs(UnmanagedType.IUnknown)] out object item);
        void AddObject([MarshalAs(UnmanagedType.IUnknown)] object item);
        void AddFromArray([MarshalAs(UnmanagedType.IUnknown)] object items);
        void RemoveObjectAt(uint index);
        void Clear();
    }

    // Gives the pins of this identity these tasks in the list Windows shows for a right click. The programs are ours, in `directory`.
    public static void WritePinMenu(string appId, IEnumerable<PinMenus.Entry> entries, string directory)
    {
        var list = (ICustomDestinationList)new DestinationList();
        var tasks = (IObjectCollection)new ObjectCollection();
        var links = new List<object>();
        try
        {
            foreach (var entry in entries)
            {
                var link = (IShellLinkW)new ShellLink();
                links.Add(link);
                link.SetPath(Path.Combine(directory, entry.Program));
                link.SetArguments(entry.Arguments);
                link.SetWorkingDirectory(directory.TrimEnd('\\'));
                link.SetIconLocation(Path.Combine(directory, "TbfSettings.exe"), 0);
                var store = (IPropertyStore)link;
                var key = new PropertyKey { Format = new Guid("F29F85E0-4FF9-1068-AB91-08002B27B3D9"), Id = 2 };  // its title
                var value = new PropVariant { Type = 31 /* VT_LPWSTR */, Pointer = Marshal.StringToCoTaskMemUni(entry.Title) };
                try
                {
                    store.SetValue(ref key, ref value);
                    store.Commit();
                }
                finally { PropVariantClear(ref value); }
                tasks.AddObject(link);
            }
            list.SetAppID(appId);
            var array = new Guid("92CA9DCD-5622-4BBA-A805-5E9F541BD8C9");
            Marshal.ReleaseComObject(list.BeginList(out _, ref array));
            list.AddUserTasks(tasks);
            list.CommitList();
        }
        finally
        {
            foreach (var link in links) Marshal.ReleaseComObject(link);
            Marshal.ReleaseComObject(tasks);
            Marshal.ReleaseComObject(list);
        }
    }

    public static void RemovePinMenu(string appId)
    {
        var list = (ICustomDestinationList)new DestinationList();
        try { list.DeleteList(appId); }
        finally { Marshal.ReleaseComObject(list); }
    }

    [DllImport("shell32.dll")] static extern void SHChangeNotify(int eventId, uint flags, IntPtr item1, IntPtr item2);
    [DllImport("shell32.dll", CharSet = CharSet.Unicode)] static extern void SHChangeNotify(int eventId, uint flags, string item1, IntPtr item2);

    // Tells the shell a file changed, so that it forgets the old icon. Done when this returns.
    public static void Changed(string path) => SHChangeNotify(0x00002000 /* UPDATEITEM */, 0x1005 /* PATHW, FLUSH */, path, IntPtr.Zero);

    // Opens the directory the file is in, with the file marked.
    public static void ShowInExplorer(string path)
    {
        if (SHParseDisplayName(path, IntPtr.Zero, out var item, 0, out _) != 0) return;
        try { _ = SHOpenFolderAndSelectItems(item, 0, IntPtr.Zero, 0); }
        finally { Marshal.FreeCoTaskMem(item); }
    }

    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    static extern int SHParseDisplayName(string name, IntPtr bind, out IntPtr item, uint wanted, out uint found);
    [DllImport("shell32.dll")] static extern int SHOpenFolderAndSelectItems(IntPtr folder, uint count, IntPtr items, uint flags);

    // ---- installed apps -------------------------------------------------------------------

    public sealed record InstalledApp(string Name, string AppId)
    {
        public string Target => @"shell:AppsFolder\" + AppId;
        public override string ToString() => Name;  // what screen readers say
    }

    // Everything the Start menu lists, Store apps included.
    public static List<InstalledApp> InstalledApps()
    {
        var apps = new List<InstalledApp>();
        var type = Type.GetTypeFromProgID("Shell.Application");
        if (type == null) return apps;
        dynamic shell = Activator.CreateInstance(type)!;
        dynamic folder = shell.NameSpace("shell:AppsFolder");
        if (folder == null) return apps;
        foreach (dynamic item in folder.Items())
            apps.Add(new InstalledApp((string)item.Name, (string)item.Path));
        return apps.OrderBy(a => a.Name, StringComparer.CurrentCultureIgnoreCase).ToList();
    }
}
