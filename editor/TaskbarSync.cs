// The folders' pins. A folder at the top is on the taskbar unless it is switched off, and unpinning it
// there switches it off. Explorer is asked to do the pinning (src\shell\pins.h), so that Windows does
// not prompt for each one; reading the list and unpinning need nothing of it.
using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading.Tasks;

namespace TbfSettings;

public static class TaskbarSync
{
    // Whether folders are running in the taskbar, so that a pin can be asked for.
    public static bool Running => Panel() != IntPtr.Zero;

    // Notes what has been done on the taskbar since we last looked. True if a folder changed.
    public static bool Notice(Config config, IEnumerable<string> pinned)
    {
        var here = pinned.ToList();
        var changed = false;
        foreach (var below in config.Folders.SelectMany(folder => folder.Descendants()).Where(node => node.Pinned != null))
        {
            below.Pinned = null;  // no longer at the top
            changed = true;
        }
        foreach (var folder in config.Folders)
        {
            if (here.Any(identity => Pins.Belongs(identity, folder)))
            {
                if (folder.Pinned == true && !folder.Off) continue;
                folder.Pinned = true;
                folder.Disabled = null;  // pinned by hand
            }
            else if (folder.Pinned == true)
            {
                folder.Pinned = null;
                folder.Disabled = true;  // unpinned on the taskbar
            }
            else continue;
            changed = true;
        }
        return changed;
    }

    // Brings the taskbar to what the folders say: asks for the pins that are missing or out of date, and
    // takes away those of folders that are gone. The configuration must be saved first, since Explorer
    // reads it before it pins. Returns the folders whose new pin is on its way, and whether something
    // could not be asked because folders are not running.
    public static (List<Node> awaited, bool unasked) Apply(Store store, Config config,
        IEnumerable<(string AppId, string Path)> pins)
    {
        var here = pins.ToList();
        var awaited = new List<Node>();
        var unasked = false;
        foreach (var orphan in Pins.Orphans(config)) PinnedList.Unpin(orphan);
        foreach (var folder in config.Folders)
        {
            var key = folder.Id ?? "";  // a folder at the top always has one
            if (folder.Off)
            {
                asked.Remove(key);
                continue;
            }
            var (shortcut, identity) = Pins.Write(store, folder);
            // The pin that already has the identity wanted is kept, else one of an earlier identity is
            // replaced; a folder has no use for a second.
            var mine = here.Where(pin => Pins.Belongs(pin.AppId, folder)).ToList();
            var keep = Math.Max(0, mine.FindIndex(pin => pin.AppId.Equals(identity, StringComparison.OrdinalIgnoreCase)));
            foreach (var extra in mine.Where(pin => !pin.AppId.Equals(mine[keep].AppId, StringComparison.OrdinalIgnoreCase)))
                PinnedList.Unpin(extra.AppId);
            var present = mine.Count > 0;
            var old = present ? mine[keep].Path : "";
            // A name being typed is empty for a moment: the pin keeps the one it has.
            if (present && (folder.Name.Trim().Length == 0 || UpToDate(mine[keep], identity, shortcut)))
            {
                asked.Remove(key);
                continue;
            }
            if (present && old.Length == 0) continue;  // asking without it would pin a second
            // Every change of a pin costs Explorer a few KB it does not get back, so the same one is not
            // asked for again while nothing about it differs: a pin that will not change stays.
            var wanted = $"{identity}|{old}";
            if (asked.TryGetValue(key, out var last) && last == wanted) continue;
            if (!Ask(identity, present ? Pins.Source(store, shortcut, old) : shortcut, old))
            {
                unasked = true;
                continue;
            }
            asked[key] = wanted;
            if (!present) awaited.Add(folder);
        }
        return (awaited, unasked);
    }

    // Whether a pin has this identity, which stands for the name and picture, and starts this copy's stub.
    static bool UpToDate((string AppId, string Path) pin, string identity, string shortcut) =>
        pin.AppId.Equals(identity, StringComparison.OrdinalIgnoreCase) &&
        (pin.Path.Length == 0 || string.Equals(ShellInterop.ReadShortcut(pin.Path)?.Target,
            ShellInterop.ReadShortcut(shortcut)?.Target, StringComparison.OrdinalIgnoreCase));

    // By folder, what has been asked of Explorer and not yet seen to be so.
    static readonly Dictionary<string, string> asked = new(StringComparer.OrdinalIgnoreCase);

    // Waits a few seconds for the new pins to appear, and notes those that did; they are taken out of
    // the list, so what is left was not pinned. True if any was.
    public static async Task<bool> Confirm(List<Node> awaited)
    {
        var any = false;
        for (var i = 0; i < 40 && awaited.Count > 0; i++)
        {
            await Task.Delay(100);
            if (PinnedList.AppIds() is not { } pinned) break;
            foreach (var folder in awaited.Where(folder => pinned.Any(identity => Pins.Belongs(identity, folder))).ToList())
            {
                folder.Pinned = true;
                awaited.Remove(folder);
                any = true;
            }
        }
        return any;
    }

    // ---- asking Explorer ------------------------------------------------------------------

    // As in src\common\product.h.
    const int PinRequestKind = 0x54424602;

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct PinRequest
    {
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 96)] public string AppId;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)] public string Shortcut;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)] public string Replaces;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct CopyData
    {
        public IntPtr Kind;
        public int Size;
        public IntPtr Data;
    }

    // Through the panel's window. False if folders are not running in the taskbar.
    static bool Ask(string appId, string shortcut, string replaces)
    {
        var window = Panel();
        if (window == IntPtr.Zero) return false;
        var size = Marshal.SizeOf<PinRequest>();
        var memory = Marshal.AllocCoTaskMem(size);
        try
        {
            var request = new PinRequest { AppId = appId, Shortcut = shortcut, Replaces = replaces };
            Marshal.StructureToPtr(request, memory, false);
            var data = new CopyData { Kind = PinRequestKind, Size = size, Data = memory };
            return SendMessageTimeout(window, 0x004A /* WM_COPYDATA */, IntPtr.Zero, ref data, 2 /* abort if hung */,
                       5000, out var taken) != IntPtr.Zero && taken != IntPtr.Zero;
        }
        finally { Marshal.FreeCoTaskMem(memory); }
    }

    // The panel's window in the Explorer that has the taskbar (tests have windows of that class too).
    static IntPtr Panel()
    {
        GetWindowThreadProcessId(FindWindow("Shell_TrayWnd", null), out var explorer);
        var window = IntPtr.Zero;
        while ((window = FindWindowEx(IntPtr.Zero, window, "TaskbarFolders.Panel", "TaskbarFolders panel")) != IntPtr.Zero)
        {
            GetWindowThreadProcessId(window, out var owner);
            if (owner == explorer) return window;
        }
        return IntPtr.Zero;
    }

    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr FindWindow(string type, string? title);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string type, string title);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr SendMessageTimeout(IntPtr window, uint message, IntPtr wParam, ref CopyData data, uint flags,
        uint wait, out IntPtr answer);
}
