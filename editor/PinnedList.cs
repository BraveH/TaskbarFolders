// Explorer's own list of what is pinned to the taskbar, the one its "Pin to taskbar" writes to. It is
// not published: where the order of its methods is from, and since when, is in src\common\pinned.h. Only reading and unpinning are done here: a pin made by any program but
// Explorer waits for the user to answer a prompt (TaskbarSync asks Explorer). Call from a
// single-threaded apartment.
using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;

namespace TbfSettings;

public static class PinnedList
{
    // What is pinned, by identity, in the order of the taskbar. Null if the list cannot be had.
    public static List<string>? AppIds() => Pins()?.Select(pin => pin.AppId).ToList();

    // The same with the pinned shortcut of each, empty where a pin is not a file.
    public static List<(string AppId, string Path)>? Pins()
    {
        var found = new List<(string, string)>();
        return With(list =>
        {
            Marshal.FreeCoTaskMem(Find(list, (appId, item) =>
            {
                var path = new StringBuilder(260);
                found.Add((appId, SHGetPathFromIDList(item, path) ? path.ToString() : ""));
                return false;
            }));
            return true;
        })
            ? found
            : null;
    }

    // Takes a pin off the taskbar. True if there was one and it went.
    public static bool Unpin(string appId) => With(list =>
    {
        var item = Find(list, (found, _) => found.Equals(appId, StringComparison.OrdinalIgnoreCase));
        try { return item != IntPtr.Zero && list.Modify(item, IntPtr.Zero) == 0; }
        finally { Marshal.FreeCoTaskMem(item); }
    });

    // The list by whichever of its two interfaces this Windows has.
    sealed record List(IPinnedList3? Newer, IFlexibleTaskbarPinnedList? Older)
    {
        public int EnumObjects(out IEnumFullIDList items) => Newer != null ? Newer.EnumObjects(out items) : Older!.EnumObjects(out items);

        public int GetAppIDForPinnedItem(IntPtr item, out string? appId) =>
            Newer != null ? Newer.GetAppIDForPinnedItem(item, out appId) : Older!.GetAppIDForPinnedItem(item, out appId);

        public int Modify(IntPtr from, IntPtr to) => Newer != null ? Newer.Modify(from, to, AsExplorer) : Older!.Modify(from, to);
    }

    static bool With(Func<List, bool> act)
    {
        object? made = null;
        try
        {
            made = Activator.CreateInstance(Type.GetTypeFromCLSID(ClassId, true)!);
            return act(made is IPinnedList3 newer ? new List(newer, null) : new List(null, (IFlexibleTaskbarPinnedList)made!));
        }
        catch (Exception error) when (error is COMException or InvalidCastException) { return false; }
        finally
        {
            if (made != null) Marshal.ReleaseComObject(made);
        }
    }

    // The first pin the caller wants, to be freed by it; zero if none is.
    static IntPtr Find(List list, Func<string, IntPtr, bool> wanted)
    {
        Marshal.ThrowExceptionForHR(list.EnumObjects(out var items));
        try
        {
            while (items.Next(1, out var item, out var fetched) == 0 && fetched == 1)
            {
                if (list.GetAppIDForPinnedItem(item, out var appId) >= 0 && appId != null && wanted(appId, item))
                    return item;
                Marshal.FreeCoTaskMem(item);
            }
            return IntPtr.Zero;
        }
        finally { Marshal.ReleaseComObject(items); }
    }

    [DllImport("shell32.dll", CharSet = CharSet.Unicode, EntryPoint = "SHGetPathFromIDListW")]
    static extern bool SHGetPathFromIDList(IntPtr item, StringBuilder path);

    const int AsExplorer = 4;  // who is asking (PLMC_EXPLORER)
    static readonly Guid ClassId = new("90aa3a4e-1cba-4233-b8bb-535773d48449");

    // Only the methods used are spelled out; the others hold their places.
    [ComImport, Guid("0dd79ae2-d156-45d4-9eeb-3b549769e940"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IPinnedList3
    {
        [PreserveSig] int EnumObjects(out IEnumFullIDList items);
        void GetPinnableInfo();
        void IsPinnable();
        void Resolve();
        void LegacyModify();
        void GetChangeCount();
        void IsPinned();
        void GetPinnedItem();
        [PreserveSig] int GetAppIDForPinnedItem(IntPtr item, [MarshalAs(UnmanagedType.LPWStr)] out string? appId);
        void ItemChangeNotify();
        void UpdateForRemovedItemsAsNecessary();
        void PinShellLink();
        void GetPinnedItemForAppID();
        [PreserveSig] int Modify(IntPtr from, IntPtr to, int caller);
    }

    // Before Windows 10 1809.
    [ComImport, Guid("60274fa2-611f-4b8a-a293-f27bf103d148"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IFlexibleTaskbarPinnedList
    {
        [PreserveSig] int EnumObjects(out IEnumFullIDList items);
        void GetPinnableInfo();
        void IsPinnable();
        void Resolve();
        [PreserveSig] int Modify(IntPtr from, IntPtr to);
        void GetChangeCount();
        void IsPinned();
        void GetPinnedItem();
        [PreserveSig] int GetAppIDForPinnedItem(IntPtr item, [MarshalAs(UnmanagedType.LPWStr)] out string? appId);
    }

    [ComImport, Guid("d0191542-7954-4908-bc06-b2360bbe45ba"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IEnumFullIDList
    {
        [PreserveSig] int Next(uint count, out IntPtr item, out uint fetched);
    }
}
