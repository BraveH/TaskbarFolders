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
                var missing = awaited.Concat(unasked).Where(folder => !TaskbarSync.WantsQuestion(folder)).ToList();
                AskUser();
                UpdatePin();
                SayUnpinned(missing);
            } while (syncAgain);
        }
        finally
        {
            syncing = false;
            UpdatePin();
        }
    }

    // The folders that were there as this window opened, by id, until their pin is asked for in it. If one of these gets no
    // pin, Windows only asks about it after a click: nobody is met with a row of questions on opening this window.
    readonly HashSet<string> older;
    readonly System.Threading.SemaphoreSlim question = new(1);  // Windows shows one at a time

    // Where Explorer has made no pin Windows is to ask about it, or we say that it will.
    void AskUser()
    {
        var waiting = config.Folders.Where(TaskbarSync.WantsQuestion).ToList();
        foreach (var folder in waiting.Where(folder => !older.Contains(folder.Id ?? ""))) _ = AskUser(folder);
        waiting.RemoveAll(folder => !older.Contains(folder.Id ?? "") || !toldUnpinned.Add(folder.Id ?? ""));
        if (waiting.Count == 0) return;
        ShowToast(waiting.Count == 1
                ? T("“{0}” is not on the taskbar yet. Windows asks you before it pins a folder.", waiting[0].Name)
                : Count("{0} folder is not on the taskbar yet. Windows asks you before it pins one.|{0} folders are not on the taskbar yet. Windows asks you before it pins each.", waiting.Count),
            waiting.Count == 1 ? T("Pin it") : T("Pin them"), () => waiting.ForEach(PinAgain));
    }

    async Task AskUser(Node folder)
    {
        folder.Pinned = null;  // it is not the user who took it off
        var asked = TaskbarSync.AskUser(store, folder, question, async () =>
        {
            // Windows only listens to the program in front. If the user has gone elsewhere, the question waits for them.
            for (var i = 0; IsLoaded && !IsActive && Wanted(); i++)
            {
                if (i == 15) ShowToast(T("Click here, and Windows asks about “{0}”.", folder.Name));  // if it did not come back by itself
                await Task.Delay(200);
            }
            if (!IsLoaded || !Wanted()) return null;
            bool Wanted() => !folder.Off && config.Folders.Contains(folder);
            ShowToast(T("Windows is asking whether to pin “{0}”. Choose Yes there.", folder.Name));
            return new System.Windows.Interop.WindowInteropHelper(this).Handle;
        });
        UpdatePin();
        var answer = await asked;
        if (!IsLoaded) return;  // the window has gone meanwhile; the next one sees the pin
        for (var i = 0; i < 20 && !IsActive; i++)
            if (TaskbarSync.MayComeBack()) Activate();
            else await Task.Delay(100);
        try { Pins.RemoveStale(store, config); }  // the shortcut kept for the question, if the folder was renamed since
        catch (Exception e) when (Files.IsTrouble(e)) { }  // with the next change then
        HideToast();
        if (answer == TaskbarSync.Answer.No && config.Folders.Contains(folder) && !folder.Off && !Shown(folder))
        {
            folder.Disabled = true;  // as when it is unpinned
            Changed();
            Save();
            ShowToast(T("“{0}” was not pinned, as you chose.", folder.Name), T("Pin it"), () => PinAgain(folder));
        }
        else if (TaskbarSync.WhyNot(folder).What != TaskbarSync.Outcome.Unknown) SayUnpinned(new() { folder });
        UpdatePin();
        await SyncTaskbar(now: true);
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
            TaskbarSync.Outcome.Unanswered => (T("Windows asked whether to pin it, and got no answer."), false),
            // Not of the antivirus kind: such a Windows is known to say yes and make none.
            TaskbarSync.Outcome.NotThere when Environment.OSVersion.Version.Build >= 26100 =>
                (T("Windows said yes and made no pin. Pinning it by hand works."), false),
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
        if (question.CurrentCount > 0) HideToast();  // what it says may be of the time before; not that Windows is asking
        if (shown && TaskbarSync.WantsQuestion(folder))  // Explorer has tried before in this window
        {
            toldUnpinned.Remove(folder.Id ?? "");
            older.Remove(folder.Id ?? "");
            await AskUser(folder);
            return;
        }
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
        older.Remove(folder.Id ?? "");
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
