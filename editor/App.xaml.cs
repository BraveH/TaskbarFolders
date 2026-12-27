// TbfSettings.exe                                opens the editor
//   --data <dir>                                 use another data directory (tests)
//   --import-appgroup [--into <name>] [--report <file>]
//                                                imports App Group's groups without the window
//   --sync-taskbar                               writes each folder's shortcut and picture, and brings
//                                                the taskbar to what the folders say (the installer
//                                                runs it)
//   --unpin-all                                  takes every folder off the taskbar and out of the
//                                                Start menu (uninstalling)
//   --screenshot <png> [--select <folder>] [--item <name>] [--settings] [--menu <title>] [--fault] [--pane]
//                                                draws the window into a picture and leaves; --pane: all of what is on the right
//   --theme light|dark                           instead of what Windows is set to
//   --at-folder <identity> [--at-step <n|name> ...] [--at-item <n|name>]
//                                                opens at that folder, or subfolder, or item (Place.cs)
//   --at-folder <identity> --take <path> [...]   and puts these into it: what was dropped on its icon
//   --drop <path or shell:AppsFolder\id> [--drop ...] [--into <folder>] [--report <file>]
//                                                takes these as if dragged in, and leaves
//   --check-updates [--report <file>]            asks whether there is a newer release, and leaves
//   --update [--download-only] [--report <file>] what the Update button does, without the window: checks,
//                                                downloads and checks the installer, starts it and leaves
//                                                (TBF_UPDATE_API and TBF_UPDATE_WEB for a server of one's own)
//   --update-outcome [--report <file>]           says what came of the last update, as Settings does when
//                                                the update's waiter opens it
//   --after-edit                                 (the panel) what is in the folders has been changed there: draws
//                                                their pictures again, here or in the window that is open
//   --after-update                               (the update's waiter) open, and say what came of it
using System.IO;
using System.Windows;
using static TbfSettings.Words;

namespace TbfSettings;

public partial class App : Application
{
    protected override async void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);
        var arguments = e.Args.ToList();
        string? Value(string name)
        {
            var i = arguments.IndexOf(name);
            return i >= 0 && i + 1 < arguments.Count ? arguments[i + 1] : null;
        }

        var store = new Store(Value("--data"));
        Logbook.Use(store);
        Logbook.Write($"started: {Updates.Current} {string.Join(' ', e.Args)}");
        if (arguments.Contains("--check-updates"))
        {
            var result = Task.Run(() => Updates.Check(store.Directory)).GetAwaiter().GetResult();
            if (Value("--report") is { } report)
                File.WriteAllText(report, $"{result.Kind} {result.Tag} | {Updates.Describe(result)} | {result.Page}");
            Shutdown(result.Kind == Updates.Kind.Newer ? 10 : 0);
            return;
        }
        if (arguments.Contains("--update"))
        {
            var lines = new List<string>();
            var code = Task.Run(() => UpdateWithoutWindow(store, arguments.Contains("--download-only"), lines)).GetAwaiter().GetResult();
            if (Value("--report") is { } report) File.WriteAllLines(report, lines);
            Shutdown(code);
            return;
        }
        if (arguments.Contains("--update-outcome"))
        {
            var outcome = Updates.TakeOutcome(store.Directory, final: true);
            if (Value("--report") is { } report)
                File.WriteAllText(report, outcome == null ? "none" : $"{(outcome.Updated ? "updated" : "failed")} | {outcome.Text} | {outcome.Log}");
            Shutdown(outcome == null ? 0 : outcome.Updated ? 0 : 1);
            return;
        }
        if (Value("--theme") is { } theme) Theme.Forced = theme == "light";
        Theme.Start();
        if (arguments.Contains("--import-appgroup"))
        {
            Shutdown(Import(store, Value("--into"), Value("--report")));
            return;
        }
        if (arguments.Contains("--sync-taskbar") || arguments.Contains("--unpin-all"))
        {
            if (arguments.Contains("--later")) await Task.Delay(2000);  // after a window that has just asked for a pin
            Words.Use(store.Language());  // for what the pins' menus say
            try { Shutdown(arguments.Contains("--unpin-all") ? UnpinAll(store) : await SyncTaskbar(store)); }
            catch (Exception error)
            {
                Logbook.Write($"failed: {error}");
                Console.Error.WriteLine(error);
                Shutdown(1);
            }
            return;
        }
        // From here on there is something to look at, in the user's language. What most of the others above write
        // is for programs, and in English.
        Words.Use(Value("--language") ?? store.Language());
        DispatcherUnhandledException += (_, error) =>
        {
            Logbook.Write($"error: {error.Exception}");
            MessageBox.Show(error.Exception.Message, "Taskbar Folders", MessageBoxButton.OK, MessageBoxImage.Error);
            error.Handled = true;
            if (MainWindow is not { IsLoaded: true }) Shutdown(1);  // no window will come: not left running without
        };
        if (Value("--screenshot") == null && !arguments.Contains("--drop"))
        {
            var turn = OnlyOne.Take(store.Directory, e.Args,
                handed => Dispatcher.BeginInvoke(() =>
                {
                    if (handed.Contains("--after-edit")) (MainWindow as MainWindow)?.ReadAgain();
                    else (MainWindow as MainWindow)?.ComeForward(Place.From(handed));
                }));
            if (turn == OnlyOne.Turn.NoAnswer)
                MessageBox.Show(T("The settings window is open already, but does not answer. Close it, and try again."),
                    "Taskbar Folders", MessageBoxButton.OK, MessageBoxImage.Warning);
            if (turn != OnlyOne.Turn.First)
            {
                Shutdown(0);  // the window that is open already has come forward
                return;
            }
            if (arguments.Contains("--after-edit"))
            {
                try { await SyncTaskbar(store); }
                catch (Exception error) when (error is InvalidDataException || Files.IsTrouble(error)) { }  // the next time then
                Shutdown(0);
                return;
            }
        }
        Config config;
        try { config = store.Load(); }
        catch (Exception error)
        {
            Logbook.Write($"the folders could not be read: {error}");
            MessageBox.Show(T("{0} could not be read, nor could a copy of it, and it will not be overwritten.\n\n{1}", store.ConfigPath, error.Message),
                "Taskbar Folders", MessageBoxButton.OK, MessageBoxImage.Error);
            Shutdown(1);
            return;
        }
        var window = new MainWindow(store, config)
        {
            Unattended = Value("--screenshot") != null, AfterUpdate = arguments.Contains("--after-update"),
            StartAt = Place.From(arguments),
        };
        MainWindow = window;
        var dropped = arguments.Zip(arguments.Skip(1)).Where(pair => pair.First == "--drop").Select(pair => pair.Second).ToList();
        if (dropped.Count > 0)
        {
            var lines = window.DropNames(dropped, Value("--into"));
            if (Value("--report") is { } report) File.WriteAllLines(report, lines);
            Shutdown(0);
        }
        else if (Value("--screenshot") is { } picture)
        {
            window.ScreenshotAndClose(picture, Value("--select"), Value("--item"), arguments.Contains("--settings"),
                Value("--menu"), arguments.Contains("--fault"), arguments.Contains("--pane"));
        }
        else window.Show();
    }

    // The Update button's work, for tests: 0 nothing newer, 10 the installer started (or downloaded, with
    // --download-only), 1 it did not go ahead.
    static async Task<int> UpdateWithoutWindow(Store store, bool downloadOnly, List<string> lines)
    {
        var found = await Updates.Check(store.Directory);
        lines.Add($"check {found.Kind} {found.Tag} sha256={found.Sha256 ?? "none"}");
        if (found.Kind != Updates.Kind.Newer) return found.Kind == Updates.Kind.CouldNotCheck ? 1 : 0;
        if (!downloadOnly && !Updates.CanUpdateItself)
        {
            lines.Add($"not the installed copy: offers {found.Page}");
            return 1;
        }
        try
        {
            var installer = await Updates.Download(store.Directory, found, null, CancellationToken.None);
            lines.Add($"downloaded {installer}");
            if (downloadOnly) return 10;
            Updates.Install(store, installer, found);
            lines.Add("installing");
            return 10;
        }
        catch (Updates.Failed failure)
        {
            lines.Add($"failed: {failure.Message}");
            return 1;
        }
    }

    // Each folder's shortcut and picture written, and the taskbar brought to what the folders say.
    static async Task<int> SyncTaskbar(Store store)
    {
        var config = store.Load();
        foreach (var folder in config.Folders)
        {
            Library.Show(store, folder);
            FolderArt.Keep(store, folder);
        }
        store.Save(config);
        foreach (var folder in config.Folders) Pins.Write(store, folder);
        Pins.RemoveStale(store, config);
        RustyDock.Sync(store, config);
        var code = 0;
        if (store.OnTaskbar && PinnedList.Pins() is { } pins)
        {
            if (TaskbarSync.Notice(config, pins.Select(pin => pin.AppId))) store.Save(config);
            // The installer has only just loaded folders into the taskbar: give their window a moment.
            for (var i = 0; i < 100 && !TaskbarSync.Running; i++) await Task.Delay(100);
            for (List<(string, string)>? here = pins; here != null;)
            {
                var (awaited, unasked) = TaskbarSync.Apply(store, config, here);
                if (await TaskbarSync.Confirm(config, awaited)) store.Save(config);
                code = awaited.Count + unasked.Count > 0 ? 1 : 0;
                here = await TaskbarSync.Settle(config, all: true) ? PinnedList.Pins() : null;
            }
        }
        Library.Tidy(store, config);
        return code;
    }

    // Every folder off the taskbar, to be put back by another install.
    static int UnpinAll(Store store)
    {
        if (!store.OnTaskbar) return 0;
        RustyDock.Clear(store);
        // Every pin of ours, whether the configuration can be read or not.
        foreach (var identity in Pins.Orphans(new Config())) PinnedList.Unpin(identity);
        for (var i = 0; i < 20 && !PinMenus.Keep(store, []); i++) Thread.Sleep(150);
        Pins.RemoveStale(store, new Config());  // and every folder's shortcut in the Start menu
        var config = store.Load();
        foreach (var folder in config.Folders) folder.Pinned = null;  // else they would count as unpinned
        if (config.Folders.Count > 0) store.Save(config);
        return 0;
    }

    static int Import(Store store, string? into, string? report)
    {
        var lines = new List<string>();
        int code = 0;
        try
        {
            var config = store.Load();
            var groups = AppGroupImport.Read();
            Node? parent = null;
            if (into != null)
            {
                parent = config.Folders.FirstOrDefault(f => f.Name.Equals(into, StringComparison.CurrentCultureIgnoreCase));
                if (parent == null)
                {
                    parent = Node.NewFolder(into);
                    parent.Id = Config.NewId();
                    config.Folders.Add(parent);
                }
            }
            lines.AddRange(AppGroupImport.Import(store, config, groups, parent));
            store.Save(config);
            lines.Insert(0, $"Imported {groups.Count} groups ({groups.Sum(g => g.Entries.Count)} apps) into {store.ConfigPath}");
        }
        catch (Exception error)
        {
            lines.Add("Import failed: " + error);
            code = 1;
        }
        if (report != null) File.WriteAllLines(report, lines);
        foreach (var line in lines) Console.WriteLine(line);
        return code;
    }
}
