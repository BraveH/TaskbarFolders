// The folders' pins. A folder at the top is on the taskbar unless it is switched off, and unpinning it
// there switches it off. Explorer is asked to do the pinning (src\shell\pins.h), so that Windows does
// not prompt for each one; reading the list and unpinning need nothing of it.
// Since version 24H2 Windows 11 says yes to a new pin made that way and does not make it. Where that is seen, Windows is
// asked to ask the user (src\open\pinask.h). A pin that is there can still be replaced without a question.
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading.Tasks;

namespace TbfSettings;

public static class TaskbarSync
{
    // What came of a pin that was asked for: src\common\product.h has the same list, and says what each means. The two at
    // the end are found out here.
    public enum Outcome
    {
        Unknown, Waiting, Done, NoConfiguration, NoFolder, NoShortcut, OtherIdentity, OtherProgram, OtherArguments, NotItsPin,
        NoList, NoItem, Refused,
        NoAnswer = 100,  // Explorer did not take the request
        NotThere,        // it said that it was done, and there is no pin
        Unanswered,      // nobody answered Windows' question
    }

    // What came of asking Windows: src\common\run.h has the same list.
    public enum Answer { Unknown, Yes = 10, No, Unsupported, NotAllowed, NotInStart, Failed, None }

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
    // reads it before it pins. Returns the folders whose new pin is on its way, and those whose pin could
    // not be asked for.
    public static (List<Node> awaited, List<Node> unasked) Apply(Store store, Config config,
        IEnumerable<(string AppId, string Path)> pins)
    {
        var here = pins.ToList();
        var awaited = new List<Node>();
        var unasked = new List<Node>();
        foreach (var orphan in Pins.Orphans(config)) PinnedList.Unpin(orphan);
        foreach (var folder in config.Folders)
        {
            var key = folder.Id ?? "";  // a folder at the top always has one
            if (folder.Off)
            {
                Forget(folder);
                continue;
            }
            if (asking.Contains(key)) continue;  // Windows is asking the user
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
            failures.Remove(key);
            hollow.Remove(key);
            var taken = Ask(identity, present ? Pins.Source(store, shortcut, old) : shortcut, old);
            Logbook.Write($"pins: asked Explorer for {identity} with {shortcut}{(old.Length > 0 ? $" in the place of {old}" : "")}: " +
                          (taken ? "taken" : Running ? "NOT taken" : "folders are not running"));
            if (!taken)
            {
                failures[key] = (Outcome.NoAnswer, 0);
                if (!present) unasked.Add(folder);
                continue;
            }
            asked[key] = wanted;
            unsettled[key] = (DateTime.UtcNow, unsettled.TryGetValue(key, out var before) ? before.Times + 1 : 1);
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

    // Whether a new pin of this folder has been asked for and is still being waited for.
    public static bool Awaits(Node folder) => folder.Pinned != true && !folder.Off &&
        (unsettled.ContainsKey(folder.Id ?? "") || asking.Contains(folder.Id ?? ""));

    // What was asked for this folder counts no more: its pin may be asked for again, as often as at first.
    public static void Forget(Node folder)
    {
        failures.Remove(folder.Id ?? "");
        asked.Remove(folder.Id ?? "");
        unsettled.Remove(folder.Id ?? "");
        hollow.Remove(folder.Id ?? "");
        answers.Remove(folder.Id ?? "");
    }

    // ---- asking Windows, which asks the user ----------------------------------------------

    // By folder, since when Explorer says that its pin is made while there is none. A moment passes on every Windows.
    static readonly Dictionary<string, DateTime> hollow = new(StringComparer.OrdinalIgnoreCase);
    static readonly TimeSpan Moment = TimeSpan.FromSeconds(1.5);
    // The folders the user is being asked about, and what came of it for those where that was not a pin.
    static readonly HashSet<string> asking = new(StringComparer.OrdinalIgnoreCase);
    static readonly Dictionary<string, Answer> answers = new(StringComparer.OrdinalIgnoreCase);

    static bool IsHollow(Node folder)
    {
        var key = folder.Id ?? "";
        if (Told(Config.AppIdPrefix + key).What != Outcome.Done) return false;
        if (hollow.TryAdd(key, DateTime.UtcNow)) return false;
        return DateTime.UtcNow - hollow[key] >= Moment;
    }

    // Whether Windows is to be asked for this pin: said to be made, not there, and Windows not asked yet.
    public static bool WantsQuestion(Node folder) => folder.Pinned != true && !folder.Off && !asking.Contains(folder.Id ?? "") &&
        !answers.ContainsKey(folder.Id ?? "") && (WhyNot(folder).What == Outcome.NotThere || IsHollow(folder));

    // What Windows said when it was asked and there came no pin of it.
    public static Answer Said(Node folder) => answers.GetValueOrDefault(folder.Id ?? "");

    // Has the user asked by Windows, and says what came of it. The folder's shortcut stays as it is until then. `turn`: one
    // question at a time. `begin` is called before it is put: it says which window to go back to, or null if the pin is no
    // longer wanted, and may take its time.
    public static async Task<Answer> AskUser(Store store, Node folder, System.Threading.SemaphoreSlim turn, Func<Task<IntPtr?>> begin)
    {
        var key = folder.Id ?? "";
        var (_, identity) = Pins.Write(store, folder);
        asking.Add(key);
        Pins.Held.Add(key);
        unsettled.Remove(key, out var before);  // nothing to look for until there is an answer
        failures.Remove(key);
        try
        {
            var answer = Answer.Unknown;
            await turn.WaitAsync();
            try
            {
                if (await begin() is { } settings) answer = await AskWindows(identity, settings);
            }
            finally { turn.Release(); }
            Logbook.Write($"pins: Windows was asked for {identity}: {answer}");
            if (answer == Answer.Unknown)
            {
                Forget(folder);
                return answer;
            }
            // The answer comes a moment before the pin does.
            for (var i = 0; answer == Answer.Yes && i < 50 && !IsThere(folder); i++) await Task.Delay(100);
            if (answer == Answer.Yes && IsThere(folder))
            {
                asked.Remove(key);  // what changed meanwhile is asked for
                return answer;
            }
            answers[key] = answer;
            // An earlier Windows that has no such question: there the pin does come of itself, if at the next try.
            if (answer >= Answer.Unsupported && answer != Answer.None && !PinsNeedAnswer)
            {
                asked.Remove(key);
                unsettled[key] = (DateTime.UtcNow, Math.Max(1, before.Times));
            }
            else
            {
                failures[key] = (answer == Answer.None ? Outcome.Unanswered : Outcome.NotThere, 0);
            }
            return answer;
        }
        finally
        {
            asking.Remove(key);
            Pins.Held.Remove(key);
        }
    }

    // Tests set it. From version 24H2 on, asking Explorer once more is of no use.
    internal static bool PinsNeedAnswer { get; set; } = Environment.OSVersion.Version.Build >= 26100;

    static bool IsThere(Node folder) => PinnedList.AppIds()?.Any(identity => Pins.Belongs(identity, folder)) == true;

    // Tests answer themselves.
    internal static Func<string, IntPtr, Task<Answer>> AskWindows { get; set; } = AskByStub;

    static async Task<Answer> AskByStub(string appId, IntPtr settings)
    {
        try
        {
            using var stub = System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(Pins.StubPath)
            {
                UseShellExecute = false, ArgumentList = { "--pin", appId, settings.ToInt64().ToString(System.Globalization.CultureInfo.InvariantCulture) },
            });
            if (stub == null) return Answer.Failed;
            AllowSetForegroundWindow(stub.Id);  // Windows only listens to the program in front
            await stub.WaitForExitAsync();
            return Enum.IsDefined((Answer)stub.ExitCode) ? (Answer)stub.ExitCode : Answer.Failed;
        }
        catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException)
        {
            Logbook.Write($"pins: could not ask Windows: {e.Message}");
            return Answer.Failed;
        }
    }

    [DllImport("user32.dll")] static extern bool AllowSetForegroundWindow(int process);

    // Whether this program may come to the front again: Windows leaves an unseen window of Explorer's there once its question
    // is answered, and no other place is ever taken. As in src\common\product.h.
    public static bool MayComeBack()
    {
        const int GiveFront = 0x8000 + 21;
        var window = Panel();
        return window != IntPtr.Zero && SendMessageTimeout(window, GiveFront, Environment.ProcessId, IntPtr.Zero, 2, 500, out var given) != IntPtr.Zero &&
            given != IntPtr.Zero;
    }

    // By folder, why its pin did not come, with Windows' own error if there was one.
    static readonly Dictionary<string, (Outcome What, int Error)> failures = new(StringComparer.OrdinalIgnoreCase);
    public static (Outcome What, int Error) WhyNot(Node folder) => failures.GetValueOrDefault(folder.Id ?? "");

    // Whether Explorer has said that it cannot be done, and why. It tries for three seconds itself where a moment's wait
    // may help, so asking again would come to the same.
    static bool HasFailed(Node folder)
    {
        var key = folder.Id ?? "";
        if (failures.ContainsKey(key)) return true;
        var (what, error) = Told(Config.AppIdPrefix + key);
        if (what is Outcome.Unknown or Outcome.Waiting or Outcome.Done) return false;
        failures[key] = (what, error);
        Logbook.Write($"pins: Explorer says {what}, 0x{error:X8}, for {key}");
        return true;
    }

    // Whether there is a window whose user can be asked. Without one, a pin is only asked of Explorer.
    public static bool CanAsk { get; set; }

    // Waits a few seconds for the new pins to appear, and notes those that did; they are taken out of
    // the list, so what is left was not pinned. So are folders that are removed or switched off meanwhile:
    // nobody waits for those. True if any was pinned.
    public static async Task<bool> Confirm(Config config, List<Node> awaited)
    {
        var any = false;
        // Less long when one is asked for once more: Settle looks again after this, and somebody is waiting to be told.
        var tries = awaited.Any(folder => unsettled.TryGetValue(folder.Id ?? "", out var pin) && pin.Times == 1) ? 40 : 10;
        for (var i = 0; i < tries && awaited.Count > 0; i++)
        {
            await Task.Delay(100);
            Unwanted(config, awaited);
            if (PinnedList.AppIds() is not { } pinned) break;
            foreach (var folder in awaited.Where(folder => pinned.Any(identity => Pins.Belongs(identity, folder))).ToList())
            {
                folder.Pinned = true;
                awaited.Remove(folder);
                any = true;
                Logbook.Write($"pins: {folder.Id} is on the taskbar");
            }
            if (awaited.Count(folder => HasFailed(folder) || CanAsk && WantsQuestion(folder)) == awaited.Count) break;
        }
        return any;
    }

    // Takes out the folders that are to have no pin any more.
    public static void Unwanted(Config config, List<Node> folders) =>
        folders.RemoveAll(folder => folder.Off || !config.Folders.Contains(folder));

    // By folder, the pins asked for that have not been looked at since: when, and how often each was asked for.
    static readonly Dictionary<string, (DateTime When, int Times)> unsettled = new(StringComparer.OrdinalIgnoreCase);
    const int MostTimes = 3;

    // Whether a pin has been asked for whose outcome is still to be seen to.
    public static bool Unsettled => unsettled.Count > 0;

    // The taskbar reads the shortcut of a new pin once, as it is made. If something else has the file to
    // itself at that moment (a virus scanner does, now and then), the pin comes out with a blank page for a
    // picture, or not at all. So a little later it is told to read it again, and a pin that is not there is
    // to be asked for once more. `all`: every pin of ours is read again, whether or not it was just made.
    // True if there is something to ask for again.
    public static async Task<bool> Settle(Config config, bool all)
    {
        foreach (var key in unsettled.Keys.Where(failures.ContainsKey).ToList()) unsettled.Remove(key);  // that is how it is
        var lately = unsettled.Keys.ToHashSet(StringComparer.OrdinalIgnoreCase);
        if (lately.Count == 0 && !all) return false;
        if (lately.Count > 0)
        {
            var wait = unsettled.Values.Max(pin => pin.When) + TimeSpan.FromSeconds(2) - DateTime.UtcNow;
            if (wait > TimeSpan.Zero) await Task.Delay(wait);
        }
        var lost = Lost(config, lately);
        for (var i = 0; i < 10 && lost.Count > 0; i++)  // or it cannot be read just now
        {
            await Task.Delay(500);
            lost = Lost(config, lately);
            if (i > 0 && !Pins.AnyHeld()) break;
        }
        await Sweep(config);
        foreach (var folder in config.Folders)
            if (all || lately.Contains(folder.Id ?? ""))
                foreach (var pin in Pins.PinnedCopies(folder)) ShellInterop.Changed(pin);
        var again = false;
        foreach (var key in lately)
        {
            if (lost.FirstOrDefault(folder => key.Equals(folder.Id, StringComparison.OrdinalIgnoreCase)) is { } folder &&
                unsettled.TryGetValue(key, out var pin) && pin.Times < MostTimes)
            {
                folder.Pinned = null;  // it is not the user who took it off
                asked.Remove(key);
                again = true;
                Logbook.Write($"pins: {key} is not on the taskbar after {pin.Times} of {MostTimes} tries");
            }
            else
            {
                unsettled.Remove(key);
                if (lost.Any(folder => key.Equals(folder.Id, StringComparison.OrdinalIgnoreCase))) failures[key] = (Outcome.NotThere, 0);
            }
        }
        return again;
    }

    // Shortcuts of these folders among the pins' files that are no pins: the taskbar leaves one behind that it
    // could not read. The next pin of the folder would be called "Apps (2)" for it.
    static async Task Sweep(Config config)
    {
        var strays = Strays(config);
        if (strays.Count == 0) return;
        await Task.Delay(700);
        // Only what is one at both times. A pin whose file is held just now looks like no pin.
        foreach (var file in strays.Intersect(Strays(config), StringComparer.OrdinalIgnoreCase))
            try { File.Delete(file); }
            catch (Exception e) when (Files.IsTrouble(e)) { }  // the next time then
    }

    static List<string> Strays(Config config)
    {
        if (Pins.AnyHeld() || PinnedList.Pins() is not { } pins || Pins.AnyHeld() ||
            pins.Any(pin => pin.Path.Length == 0 && config.Folders.Any(folder => Pins.Belongs(pin.AppId, folder))))
            return new();
        return config.Folders.SelectMany(Pins.PinnedCopies)
            .Where(file => !pins.Any(pin => pin.Path.Equals(file, StringComparison.OrdinalIgnoreCase))).ToList();
    }

    // Of these, the folders that should have a pin and have none.
    static List<Node> Lost(Config config, HashSet<string> keys) => PinnedList.AppIds() is not { } pinned
        ? new()
        : config.Folders.Where(folder => keys.Contains(folder.Id ?? "") && !folder.Off &&
                                         !pinned.Any(identity => Pins.Belongs(identity, folder))).ToList();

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

    // Tests answer themselves.
    internal static Func<string, string, string, bool> Ask { get; set; } = AskExplorer;

    // Through the panel's window. False if folders are not running in the taskbar.
    static bool AskExplorer(string appId, string shortcut, string replaces)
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

    // What it has said since of the last pin asked for that folder. Tests answer themselves.
    internal static Func<string, (Outcome What, int Error)> Told { get; set; } = AskOutcome;

    static (Outcome What, int Error) AskOutcome(string appId)
    {
        const int PinOutcome = 0x8000 + 20;
        var window = Panel();
        return window != IntPtr.Zero && SendMessageTimeout(window, PinOutcome, IntPtr.Zero, NumberOf(appId), 2, 1000, out var answer) != IntPtr.Zero
            ? ((Outcome)(int)((ulong)answer.ToInt64() >> 32), (int)answer.ToInt64())
            : default;
    }

    // As in src\common\product.h.
    internal static IntPtr NumberOf(string appId)
    {
        var id = appId.StartsWith(Config.AppIdPrefix, StringComparison.OrdinalIgnoreCase) ? appId[Config.AppIdPrefix.Length..].Split('.')[0] : appId;
        var number = 14695981039346656037ul;
        foreach (var letter in id) number = unchecked((number ^ (char.IsAsciiLetterUpper(letter) ? (char)(letter + 32) : letter)) * 1099511628211ul);
        return unchecked((IntPtr)(long)(number == 0 ? 1 : number));
    }

    // A rule of this computer against pins, by the name Windows has for it, or null.
    public static string? Policy()
    {
        foreach (var root in new[] { Microsoft.Win32.Registry.CurrentUser, Microsoft.Win32.Registry.LocalMachine })
            foreach (var place in new[] { @"Software\Policies\Microsoft\Windows\Explorer", @"Software\Microsoft\Windows\CurrentVersion\Policies\Explorer" })
            {
                using var key = root.OpenSubKey(place);
                foreach (var name in new[] { "NoPinningToTaskbar", "TaskbarNoPinnedList" })
                    if (key?.GetValue(name) is int and not 0) return name;
            }
        return null;
    }

    // The process with the taskbar, only if it is Windows' own explorer.exe: as src\common\inject.h finds it. Any program
    // can make a window of the taskbar's class, and some that stand in for the taskbar do.
    static uint Explorer()
    {
        var own = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Windows), "explorer.exe");
        for (var tray = IntPtr.Zero; (tray = FindWindowEx(IntPtr.Zero, tray, "Shell_TrayWnd", null)) != IntPtr.Zero;)
        {
            GetWindowThreadProcessId(tray, out var process);
            var handle = OpenProcess(0x1000 /* query limited information */, false, process);
            if (handle == IntPtr.Zero) continue;
            var image = new System.Text.StringBuilder(260);
            var length = image.Capacity;
            var known = QueryFullProcessImageName(handle, 0, image, ref length);
            CloseHandle(handle);
            if (known && own.Equals(image.ToString(), StringComparison.OrdinalIgnoreCase)) return process;
        }
        return 0;
    }

    // The panel's window in the Explorer that has the taskbar (tests have windows of that class too).
    static IntPtr Panel()
    {
        var explorer = Explorer();
        if (explorer == 0) return IntPtr.Zero;
        var window = IntPtr.Zero;
        while ((window = FindWindowEx(IntPtr.Zero, window, "TaskbarFolders.Panel", "TaskbarFolders panel")) != IntPtr.Zero)
        {
            GetWindowThreadProcessId(window, out var owner);
            if (owner == explorer) return window;
        }
        return IntPtr.Zero;
    }

    [DllImport("kernel32.dll")] static extern IntPtr OpenProcess(uint access, bool inherit, uint process);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, EntryPoint = "QueryFullProcessImageNameW")]
    static extern bool QueryFullProcessImageName(IntPtr process, uint flags, System.Text.StringBuilder image, ref int length);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string type, string? title);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr SendMessageTimeout(IntPtr window, uint message, IntPtr wParam, ref CopyData data, uint flags,
        uint wait, out IntPtr answer);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr SendMessageTimeout(IntPtr window, uint message, IntPtr wParam, IntPtr lParam, uint flags,
        uint wait, out IntPtr answer);
}
