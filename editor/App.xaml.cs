// TbfSettings.exe                                opens the editor
//   --data <dir>                                 use another data directory (tests)
//   --import-appgroup [--into <name>] [--report <file>]
//                                                imports App Group's groups without the window
//   --sync-taskbar                               writes each folder's shortcut and picture, and brings
//                                                the taskbar to what the folders say (the installer
//                                                runs it)
//   --unpin-all                                  takes every folder off the taskbar and out of the
//                                                Start menu (uninstalling)
//   --screenshot <png> [--select <folder>] [--item <name>] [--settings] [--menu <title>] [--fault]
//                                                draws the window into a picture and leaves
//   --theme light|dark                           instead of what Windows is set to
//   --drop <path or shell:AppsFolder\id> [--drop ...] [--into <folder>] [--report <file>]
//                                                takes these as if dragged in, and leaves
//   --check-updates [--report <file>]            asks whether there is a newer release, and leaves
using System.IO;
using System.Windows;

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
        if (arguments.Contains("--check-updates"))
        {
            var result = Task.Run(() => Updates.Check(store.Directory)).GetAwaiter().GetResult();
            if (Value("--report") is { } report)
                File.WriteAllText(report, $"{result.Kind} {result.Tag} | {Updates.Describe(result)} | {result.Page}");
            Shutdown(result.Kind == Updates.Kind.Newer ? 10 : 0);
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
            try { Shutdown(arguments.Contains("--unpin-all") ? UnpinAll(store) : await SyncTaskbar(store)); }
            catch (Exception error)
            {
                Console.Error.WriteLine(error);
                Shutdown(1);
            }
            return;
        }
        DispatcherUnhandledException += (_, error) =>
        {
            MessageBox.Show(error.Exception.Message, "Taskbar Folders", MessageBoxButton.OK, MessageBoxImage.Error);
            error.Handled = true;
        };
        Config config;
        try { config = store.Load(); }
        catch (Exception error)
        {
            MessageBox.Show($"{store.ConfigPath} could not be read, and will not be overwritten.\n\n{error.Message}",
                "Taskbar Folders", MessageBoxButton.OK, MessageBoxImage.Error);
            Shutdown(1);
            return;
        }
        var window = new MainWindow(store, config) { Unattended = Value("--screenshot") != null };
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
                Value("--menu"), arguments.Contains("--fault"));
        }
        else window.Show();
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
        var code = 0;
        if (store.OnTaskbar && PinnedList.Pins() is { } pins)
        {
            if (TaskbarSync.Notice(config, pins.Select(pin => pin.AppId))) store.Save(config);
            // The installer has only just loaded folders into the taskbar: give their window a moment.
            for (var i = 0; i < 100 && !TaskbarSync.Running; i++) await Task.Delay(100);
            var (awaited, unasked) = TaskbarSync.Apply(store, config, pins);
            if (await TaskbarSync.Confirm(awaited)) store.Save(config);
            if (awaited.Count > 0 || unasked) code = 1;
        }
        Library.Tidy(store, config);
        return code;
    }

    // Every folder off the taskbar, to be put back by another install.
    static int UnpinAll(Store store)
    {
        if (!store.OnTaskbar) return 0;
        // Every pin of ours, whether the configuration can be read or not.
        foreach (var identity in Pins.Orphans(new Config())) PinnedList.Unpin(identity);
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
