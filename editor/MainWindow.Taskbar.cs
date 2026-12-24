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

    // Folders whose pin did not come. Each is told of once, until it is asked for again: not at every change that
    // is made to something else afterwards.
    readonly HashSet<string> toldUnpinned = new();

    void SayUnpinned(List<Node> folders)
    {
        TaskbarSync.Unwanted(config, folders);  // removed while it was being waited for
        folders.RemoveAll(folder => !toldUnpinned.Add(folder.Id ?? ""));
        if (folders.FirstOrDefault(folder => folder == current) is not { } folder && (folder = folders.FirstOrDefault()) == null) return;
        ShowToast(TaskbarSync.Running ? T("“{0}” could not be pinned to the taskbar.", folder.Name)
            : T("Folders are not running in the taskbar, so nothing could be pinned."), "Try again", () =>
        {
            if (!folder.Off && config.Folders.Contains(folder)) SetShown(folder, true);
        });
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
