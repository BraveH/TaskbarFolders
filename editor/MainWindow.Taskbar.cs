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

    async Task SyncTaskbar()
    {
        if (!ManagesTaskbar) return;
        // Not while a name is being typed: it is done with Enter, or on leaving the box.
        if (FolderName.IsKeyboardFocused) return;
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
                UpdatePin();
                if (await TaskbarSync.Confirm(awaited)) store.Save(config);
                UpdatePin();
                if (awaited.Count > 0 || unasked)
                    ShowToast(unasked ? T("Folders are not running in the taskbar, so nothing could be pinned.")
                        : T("“{0}” could not be pinned to the taskbar.", awaited.First().Name));
            } while (syncAgain);
        }
        finally { syncing = false; }
    }

    // As the window goes: what is asked for now is still done after it has gone.
    void LeaveTaskbar()
    {
        syncTimer.Stop();
        pinWatcher?.Dispose();
        if (!ManagesTaskbar || PinnedList.Pins() is not { } pins) return;
        if (TaskbarSync.Notice(config, pins.Select(pin => pin.AppId))) store.Save(config);
        TaskbarSync.Apply(store, config, pins);
    }

    // Switched on, a folder is pinned; switched off, it stays here without a pin.
    async void SetShown(Node folder, bool shown)
    {
        folder.Disabled = shown ? null : true;
        folder.Pinned = null;
        if (!shown && ManagesTaskbar)
            foreach (var identity in PinnedList.AppIds()?.Where(identity => Pins.Belongs(identity, folder)).ToList() ?? new())
                PinnedList.Unpin(identity);
        Changed();
        Save();
        UpdatePin();
        await SyncTaskbar();
    }

    // On the taskbar now, or about to be.
    bool Shown(Node folder) => !folder.Off && (!ManagesTaskbar || Pins.PinnedCopies(folder).Count > 0);
}
