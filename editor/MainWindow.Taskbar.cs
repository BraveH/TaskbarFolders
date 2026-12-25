// The folders on the taskbar: kept as the configuration says while the window is open, and noticed
// when the user pins or unpins one there (TaskbarSync does the work).
using System;
using System.IO;
using System.Linq;
using System.Threading.Tasks;
using System.Windows.Threading;
using static TbfSettings.Words;

namespace TbfSettings;

public partial class MainWindow
{
    // A pause in the changes before the taskbar follows: a name being typed is not pinned letter by letter.
    readonly DispatcherTimer syncTimer = new() { Interval = TimeSpan.FromMilliseconds(900) };
    FileSystemWatcher? pinWatcher;
    bool syncing, syncAgain;
    bool looked;  // every pin of ours has been read again since this window came up

    bool ManagesTaskbar => store.OnTaskbar && !Unattended;

    // Windows keeps a file for each pin: one coming or going means the taskbar was changed.
    void WatchPins()
    {
        syncTimer.Tick += async (_, _) =>
        {
            syncTimer.Stop();
            await SyncTaskbar();
        };
        if (!ManagesTaskbar || !Directory.Exists(Pins.Pinned)) return;
        pinWatcher = new FileSystemWatcher(Pins.Pinned, "*.lnk");
        FileSystemEventHandler changed = (_, _) => Dispatcher.BeginInvoke(ScheduleSync);
        pinWatcher.Created += changed;
        pinWatcher.Deleted += changed;
        pinWatcher.Renamed += (_, _) => Dispatcher.BeginInvoke(ScheduleSync);
        pinWatcher.EnableRaisingEvents = true;
    }

    void ScheduleSync()
    {
        if (!ManagesTaskbar) return;
        syncTimer.Stop();
        syncTimer.Start();
    }

    // `now`: a pin was asked for with a click, which does not wait for anything.
    async Task SyncTaskbar(bool now = false)
    {
        if (!ManagesTaskbar) return;
        // Not while a name is being typed: it is done with Enter, or on leaving the box.
        if (!now && FolderName.IsKeyboardFocused) return;
        if (syncing)
        {
            syncAgain = true;
            return;
        }
        syncing = true;
        try
        {
            do
            {
                syncAgain = false;
                Save();
                if (PinnedList.Pins() is not { } pins) break;
                if (TaskbarSync.Notice(config, pins.Select(pin => pin.AppId))) store.Save(config);
                var (awaited, unasked) = TaskbarSync.Apply(store, config, pins);
                RustyDock.Sync(store, config);
                UpdatePin();
                if (await TaskbarSync.Confirm(config, awaited)) store.Save(config);
                if (await TakeOver(awaited))
                {
                    syncAgain = true;
                    continue;
                }
                UpdatePin();
                var all = !looked;
                looked = true;
                if (await TaskbarSync.Settle(config, all))
                {
                    syncAgain = true;
                    continue;
                }
                UpdatePin();
                SayUnpinned(awaited.Concat(unasked).ToList());
            } while (syncAgain);
        }
        finally
        {
            syncing = false;
            UpdatePin();
        }
    }

    bool tookOver;

    // The DLL in Explorer may be that of another copy of this program, which only makes pins that open by that one. Then
    // this copy's goes in its place, once. True if the pins are to be asked for again.
    async Task<bool> TakeOver(List<Node> awaited)
    {
        var others = awaited.Where(folder => TaskbarSync.WhyNot(folder).What == TaskbarSync.Outcome.OtherProgram).ToList();
        if (others.Count == 0 || tookOver || !File.Exists(LoaderPath)) return false;
        tookOver = true;
        var (code, _) = await Task.Run(() => Loader("--reload"));
        if (code != 0) return false;
        foreach (var folder in others) TaskbarSync.Forget(folder);
        return true;
    }

    // Folders whose pin did not come. Each is told of once, until it is asked for again: not at every change that
    // is made to something else afterwards.
    readonly HashSet<string> toldUnpinned = new();

    void SayUnpinned(List<Node> folders)
    {
        TaskbarSync.Unwanted(config, folders);  // removed while it was being waited for
        folders.RemoveAll(folder => !toldUnpinned.Add(folder.Id ?? ""));
        if (folders.FirstOrDefault(folder => folder == current) is not { } folder && (folder = folders.FirstOrDefault()) == null) return;
        if (!TaskbarSync.Running)
        {
            ShowToast("Folders are not running in the taskbar, so nothing could be pinned.", "Try again", () => PinAgain(folder));
            return;
        }
        var (why, blocked) = WhyNotPinned(folder);
        ShowToast(T("“{0}” could not be pinned to the taskbar.", folder.Name) + " " + why, T("What to do"), () =>
        {
            var help = new NotPinned(folder.Name, why, blocked ? new[] { AppContext.BaseDirectory, store.Directory } : null,
                Pins.ShortcutOf(store, folder)) { Owner = this };
            if (help.ShowDialog() == true) PinAgain(folder);
        });
    }

    void PinAgain(Node folder)
    {
        if (config.Folders.Contains(folder)) SetShown(folder, true);
    }

    // Why Windows has no pin of this folder, in words, and whether a program against viruses is a likely reason.
    static (string Why, bool Blocked) WhyNotPinned(Node folder)
    {
        var (what, error) = TaskbarSync.WhyNot(folder);
        if (Logbook.Programs.FirstOrDefault(name => !File.Exists(Path.Combine(AppContext.BaseDirectory, name))) is { } missing)
            return (T("{0} is missing. An antivirus program may have taken it away.", missing), true);
        if (TaskbarSync.Policy() is { } policy) return (T("A rule of this PC does not allow it ({0}).", policy), false);
        return what switch
        {
            TaskbarSync.Outcome.NoConfiguration or TaskbarSync.Outcome.NoShortcut or TaskbarSync.Outcome.NoItem or TaskbarSync.Outcome.NotItsPin
                => (T("Windows Explorer could not read the folder's files. An antivirus program may be holding them."), true),
            TaskbarSync.Outcome.OtherProgram => (T("The taskbar is running another copy of Taskbar Folders."), false),
            TaskbarSync.Outcome.Refused or TaskbarSync.Outcome.NoList => (T("Windows did not make the pin (error {0}).", $"0x{error:X8}"), true),
            TaskbarSync.Outcome.NotThere => (T("Windows took it and then did not show it."), true),
            TaskbarSync.Outcome.NoAnswer => (T("Windows Explorer did not answer."), false),
            _ => (T("The reason is not known ({0}).", what), false),
        };
    }

    // As the window goes: what is asked for now is still done after it has gone, and a copy without a window
    // sees to how it comes out.
    void LeaveTaskbar()
    {
        syncTimer.Stop();
        pinWatcher?.Dispose();
        if (!ManagesTaskbar || PinnedList.Pins() is not { } pins) return;
        // Not while one asked for is still to be seen to: a pin that is not there yet is no pin taken off.
        if (!TaskbarSync.Unsettled && TaskbarSync.Notice(config, pins.Select(pin => pin.AppId))) store.Save(config);
        TaskbarSync.Apply(store, config, pins);
        RustyDock.Sync(store, config);
        if (!TaskbarSync.Unsettled || Environment.ProcessPath is not { } self) return;
        try { System.Diagnostics.Process.Start(self, "--sync-taskbar --later")?.Dispose(); }
        catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException) { }  // as it was before
    }

    // Switched on, a folder is pinned; switched off, it stays here without a pin.
    async void SetShown(Node folder, bool shown)
    {
        HideToast();  // what it says may be of the time before
        if (!shown && ManagesTaskbar)
        {
            foreach (var identity in OwnPins(folder)) PinnedList.Unpin(identity);
            if (OwnPins(folder).Count > 0)  // it is still there: then that is what is shown
            {
                ShowToast(T("“{0}” could not be unpinned from the taskbar.", folder.Name));
                UpdatePin();
                return;
            }
        }
        folder.Disabled = shown ? null : true;
        folder.Pinned = null;
        toldUnpinned.Remove(folder.Id ?? "");
        TaskbarSync.Forget(folder);
        pinning = shown && ManagesTaskbar ? folder : null;
        Changed();
        Save();
        UpdatePin();
        await SyncTaskbar(now: true);
    }

    static List<string> OwnPins(Node folder) =>
        PinnedList.AppIds()?.Where(identity => Pins.Belongs(identity, folder)).ToList() ?? new();

    // The folder whose pin was asked for with the last click, until that has come out one way or the other.
    Node? pinning;

    // On its way to the taskbar: neither there nor not there.
    bool Pinning(Node folder) => ManagesTaskbar && !folder.Off && (TaskbarSync.Awaits(folder) || syncing && folder == pinning) && !Shown(folder);

    // On the taskbar now.
    bool Shown(Node folder) => !folder.Off && (!ManagesTaskbar || Pins.PinnedCopies(folder).Count > 0);
}
