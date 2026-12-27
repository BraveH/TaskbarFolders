// The editor: the folders on the left, the one shown in the middle as the tiles the panel would
// show, and what is selected on the right. Every change is saved at once (the panel reads the file
// again the next time it opens). The inspector and settings are in MainWindow.Inspector.cs, the
// dragging in MainWindow.Drag.cs.
using System.Collections.Specialized;
using System.Diagnostics;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using Microsoft.Win32;
using static TbfSettings.Words;

namespace TbfSettings;

public partial class MainWindow : Window
{
    readonly Store store;
    readonly Config config;
    readonly DispatcherTimer saveTimer = new() { Interval = TimeSpan.FromMilliseconds(400) };
    readonly DispatcherTimer toastTimer = new();
    bool dirty;
    bool filling;        // fields are being filled in, not typed into
    bool settingsShown;
    Node? current;       // the folder shown; null when there is none
    INotifyCollectionChanged? watched;
    Action? toastAction;
    Action? undoRemove;  // puts back what was last removed
    public bool Unattended { get; set; }  // drawing a picture of the window: touch nothing outside it

    public MainWindow(Store store, Config config)
    {
        this.store = store;
        this.config = config;
        older = config.Folders.Select(folder => folder.Id ?? "").ToHashSet();
        InitializeComponent();
        FlowDirection = Direction;
        Language = System.Windows.Markup.XmlLanguage.GetLanguage(Words.Code);  // which fonts its signs come from
        // A sign is not turned round with the rest: the one for what is further in points the way that is read.
        Application.Current.Resources["Onward"] = Direction == FlowDirection.RightToLeft ? "\uE76B" : "\uE76C";
        // A laptop's screen can be smaller than the window likes to be: its title bar stays on it.
        var room = SystemParameters.WorkArea;
        MinWidth = Math.Min(MinWidth, room.Width);
        MinHeight = Math.Min(MinHeight, room.Height);
        Width = Math.Min(Width, room.Width);
        Height = Math.Min(Height, room.Height);
        foreach (var folder in config.Folders) Library.Show(store, folder);
        Tree.ItemsSource = config.Folders;
        saveTimer.Tick += (_, _) => Save();
        toastTimer.Tick += (_, _) => HideToast();
        SourceInitialized += (_, _) => Theme.TitleBar(this);
        Closing += (_, e) =>
        {
            for (var tries = 0; !Save() && tries < 3; tries++) System.Threading.Thread.Sleep(300);
            if (dirty && !Unattended && MessageBox.Show(this,
                    T("Your last changes could not be saved: {0}\n\nClose anyway, and lose them?", unsaved),
                    "Taskbar Folders", MessageBoxButton.YesNo, MessageBoxImage.Warning, MessageBoxResult.No) != MessageBoxResult.Yes)
            {
                e.Cancel = true;
                return;
            }
            closing.Cancel();  // a download under way stops
            fileWatcher?.Dispose();
            LeaveTaskbar();
            // Only now: a picture of something removed is wanted back if the removal is undone.
            Library.Tidy(store, config);
        };
        Loaded += async (_, _) =>
        {
            if (StartAt is { } place) GoTo(place);
            if (Unattended) return;
            WatchPins();
            WatchFile();
            if (store.Recovered is { } recovered) new Notice("Your folders", recovered) { Owner = this }.ShowDialog();
            async Task Start()
            {
                await KeepRunning(repair: false);
                await SyncTaskbar();
            }
            var started = Start();
            Logbook.ReportSoon(store, config);
            // What came of an update, if one was installing: said after the check, which would otherwise
            // cover it with its own news.
            var outcome = Updates.TakeOutcome(store.Directory, final: AfterUpdate);
            failedUpdate = outcome is { Updated: false } ? outcome : null;
            if (config.Settings.CheckForUpdates) await CheckForUpdates(announce: outcome == null);
            // One that can be pressed stays: "Pin them" is what many have come for with an update.
            if (outcome is { Updated: true }) { if (toastAction == null) ShowToast(outcome.Text); }
            else if (outcome != null) ShowToast(outcome.Text, "Try again", () => _ = UpdateNow());
            await started;
        };
        KeyDown += Window_KeyDown;
        // The taskbar may have been changed meanwhile: look again on coming back.
        Activated += (_, _) =>
        {
            UpdatePin();
            ScheduleSync();
        };
        if (config.Folders.Count > 0) config.Folders[0].Expanded = true;
        OpenFolder(config.Folders.FirstOrDefault());
    }

    Node? Selected => Items.SelectedItem as Node;

    // ---- saving ---------------------------------------------------------------------------

    static readonly TimeSpan Soon = TimeSpan.FromMilliseconds(400), Again = TimeSpan.FromSeconds(5);
    string? unsaved;  // why the last try to save did not work

    void Changed()
    {
        dirty = true;
        saveTimer.Stop();
        saveTimer.Interval = Soon;
        saveTimer.Start();
    }

    // False if the folders could not be written; they still count as changed then, and it is tried again.
    bool Save()
    {
        saveTimer.Stop();
        if (!dirty) return true;
        Exception? trouble = null;
        // The pictures can be drawn again; the folders cannot. One that fails does not stop the other.
        try { foreach (var folder in config.Folders) FolderArt.Keep(store, folder); }
        catch (Exception e) when (Files.IsTrouble(e)) { trouble = e; }
        var written = false;
        try
        {
            store.Save(config);
            written = true;
            // Each folder at the top has a shortcut, which follows its name and pictures; so does the pin.
            foreach (var folder in config.Folders)
                if (store.OnTaskbar || Pins.Written(store, folder)) Pins.Write(store, folder);
            Pins.RemoveStale(store, config);
        }
        catch (Exception e) when (Files.IsTrouble(e) || e is System.Runtime.InteropServices.COMException) { trouble ??= e; }
        if (trouble != null)
        {
            var first = unsaved == null;
            unsaved = trouble.Message;
            if (first)
                ShowToast(written ? T("Saved, but a picture or shortcut could not be written: {0} Trying again.", unsaved)
                                  : T("Not saved yet: {0} Trying again.", unsaved));
            saveTimer.Interval = Again;
            saveTimer.Start();
            return written;
        }
        dirty = false;
        if (unsaved != null)
        {
            unsaved = null;
            ShowToast("Saved.");
        }
        ScheduleSync();
        return true;
    }

    // ---- changes made in the panel ----------------------------------------------------------

    FileSystemWatcher? fileWatcher;
    readonly DispatcherTimer fileTimer = new() { Interval = TimeSpan.FromMilliseconds(150) };

    void WatchFile()
    {
        fileTimer.Tick += (_, _) =>
        {
            fileTimer.Stop();
            ReadAgain();
        };
        if (!Directory.Exists(store.Directory)) return;
        fileWatcher = new FileSystemWatcher(store.Directory, "config.json");
        FileSystemEventHandler changed = (_, _) => Dispatcher.BeginInvoke(() =>
        {
            fileTimer.Stop();
            fileTimer.Start();
        });
        fileWatcher.Changed += changed;
        fileWatcher.Created += changed;
        fileWatcher.Renamed += (sender, e) => changed(sender, e);
        fileWatcher.EnableRaisingEvents = true;
    }

    // What was moved, renamed or removed in the panel is shown here too, and the pictures made of what is in
    // the folders are drawn again. A change of one's own that is just being saved goes first.
    public void ReadAgain()
    {
        if (dirty || !store.ChangedElsewhere()) return;
        Config fresh;
        try { fresh = store.Load(); }
        catch (Exception e) when (e is InvalidDataException || Files.IsTrouble(e)) { return; }
        var way = current == null ? new() : PathTo(current).Select(step => step.Name).ToList();
        var root = current == null ? null : RootOf(current).Id;
        var picked = Selected?.Name;
        var open = config.Everything().Where(node => node.Expanded).Select(node => node.Name).ToHashSet();
        var settings = settingsShown;
        undoRemove = null;  // it would go back into a list that is no longer there
        foreach (var folder in fresh.Folders) Library.Show(store, folder);
        foreach (var node in fresh.Everything()) node.Expanded = open.Contains(node.Name);
        config.Become(fresh);
        var at = config.Folders.FirstOrDefault(folder => folder.Id == root) ?? config.Folders.FirstOrDefault();
        foreach (var name in way.Skip(1))
        {
            if (at?.Items!.FirstOrDefault(node => node.IsFolder && node.Name == name) is not { } next) break;
            at = next;
        }
        OpenFolder(at, at?.Items!.FirstOrDefault(node => node.Name == picked));
        if (settings) ShowSettings();
        Changed();
    }

    // In another language the window is another one: what it says is put in as it is made.
    void SpeakAnew()
    {
        Save();
        Words.Use(config.Settings.Language);
        var window = new MainWindow(store, config) { Left = Left, Top = Top, Width = Width, Height = Height, WindowStartupLocation = WindowStartupLocation.Manual };
        Application.Current.MainWindow = window;
        window.Loaded += (_, _) => window.ShowSettings();
        window.Show();
        Close();
    }

    public Place? StartAt { get; init; }

    // Started again while open: this window is the one. It stays where it is while a dialog is up, which
    // is about the folder shown.
    public void ComeForward(Place? place)
    {
        if (WindowState == WindowState.Minimized) WindowState = WindowState.Normal;
        Activate();
        if (place != null && !System.Windows.Interop.ComponentDispatcher.IsThreadModal) GoTo(place);
    }

    void GoTo(Place place)
    {
        if (place.In(config) is not { } at) return;
        OpenFolder(at.Folder, at.Item);
        if (at.Item != null) Items.ScrollIntoView(at.Item);
        Items.Focus();
        if (place.Files.Count > 0) Take(place.Files.Select(file => new Incoming.Thing(file, null)).ToList(), at.Folder, -1);
    }

    // ---- where things are -----------------------------------------------------------------

    // The list that holds a node, and the folder it belongs to (null at the top).
    (IList<Node> list, Node? owner) HolderOf(Node node)
    {
        if (config.Folders.Contains(node)) return (config.Folders, null);
        var owner = config.Everything().First(n => n.Items != null && n.Items.Contains(node));
        return (owner.Items!, owner);
    }

    // From the root folder down to the node itself.
    List<Node> PathTo(Node node)
    {
        var path = new List<Node> { node };
        for (var owner = HolderOf(node).owner; owner != null; owner = HolderOf(owner).owner) path.Insert(0, owner);
        return path;
    }

    Node RootOf(Node node) => PathTo(node)[0];
    bool IsRoot(Node node) => config.Folders.Contains(node);

    // ---- showing a folder -----------------------------------------------------------------

    void OpenFolder(Node? folder, Node? select = null)
    {
        current = folder;
        settingsShown = false;
        SettingsPage.Visibility = Visibility.Collapsed;
        FolderPage.Visibility = Visibility.Visible;
        InspectorPane.Visibility = folder == null ? Visibility.Collapsed : Visibility.Visible;
        InspectorColumn.Width = new GridLength(folder == null ? 0 : 320);
        Header.Visibility = folder == null ? Visibility.Collapsed : Visibility.Visible;
        DropZone.Margin = new Thickness(20, folder == null ? 20 : 0, 20, 20);

        if (watched != null) watched.CollectionChanged -= ItemsChanged;
        watched = folder?.Items;
        if (watched != null) watched.CollectionChanged += ItemsChanged;

        Items.ItemsSource = folder is { IsLive: true } ? null : folder?.Items;
        Items.SelectedItem = select;
        AddButton.IsEnabled = folder is not { IsLive: true };
        if (folder != null)
        {
            SelectInTree(folder);
            FillHeader(folder);
        }
        ShowInspector();
        UpdateEmpty();
    }

    void ItemsChanged(object? sender, NotifyCollectionChangedEventArgs e) => Dispatcher.BeginInvoke(() =>
    {
        UpdateCount();
        UpdateEmpty();
    });

    void SelectInTree(Node folder)
    {
        ItemsControl parent = Tree;
        foreach (var node in PathTo(folder))
        {
            Tree.UpdateLayout();
            if (parent.ItemContainerGenerator.ContainerFromItem(node) is not TreeViewItem container) return;
            if (node == folder)
            {
                container.IsSelected = true;
                container.BringIntoView();
                return;
            }
            container.IsExpanded = true;
            parent = container;
        }
    }

    void FillHeader(Node folder)
    {
        filling = true;
        FolderPicture.SetBinding(Image.SourceProperty, new Binding(nameof(Node.Image)) { Source = folder });
        FolderName.Text = folder.Name;
        filling = false;
        UpdateCrumbs();
        UpdateCount();
        UpdatePin();
    }

    void UpdateCrumbs()
    {
        Crumbs.Children.Clear();
        if (current == null) return;
        var path = PathTo(current);
        foreach (var step in path.Take(path.Count - 1))
        {
            var link = new Button
            {
                Content = step.Name, Style = (Style)FindResource("Quiet"), Padding = new Thickness(4, 0, 4, 0), MinHeight = 18,
                FontSize = 12, Margin = new Thickness(Crumbs.Children.Count == 0 ? -5 : 0, 0, 0, 0),
            };
            link.SetResourceReference(ForegroundProperty, "MutedBrush");
            link.Click += (_, _) => OpenFolder(step);
            Crumbs.Children.Add(link);
            var chevron = new TextBlock { Text = (string)Application.Current.Resources["Onward"], FontSize = 9, Style = (Style)FindResource("Glyph") };
            chevron.SetResourceReference(TextBlock.ForegroundProperty, "MutedBrush");
            Crumbs.Children.Add(chevron);
        }
    }

    void UpdateCount()
    {
        if (current == null) return;
        if (current.IsLive)
        {
            FolderCount.Text = T("Live: {0}", ShownPath(current.Live!));
            return;
        }
        int apps = current.Items!.Count(n => !n.IsFolder), folders = current.Items!.Count - apps;
        var parts = new List<string>();
        if (apps > 0) parts.Add(Count("{0} item|{0} items", apps));
        if (folders > 0) parts.Add(Count("{0} folder|{0} folders", folders));
        FolderCount.Text = parts.Count > 0 ? string.Join(" · ", parts) : T("Empty");
    }

    void UpdateEmpty()
    {
        var none = current == null;
        var live = current is { IsLive: true };
        Empty.Visibility = none || live || current!.Items!.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
        EmptyGlyph.Text = live ? "\uE838" : "\uE896";
        EmptyTitle.Text = none ? T("Make your first folder") : live ? T("This folder shows a directory") : T("Drag apps, files or folders here");
        EmptyNote.Text = none ? T("Choose “New folder”, drop apps here, or import your App Group groups.")
            : live ? T("What is in {0} is read each time the folder opens on the taskbar. Nothing of it is kept here.", ShownPath(current!.Live!))
            : T("From File Explorer, the desktop or a browser, or use Add.");
    }

    void FolderName_TextChanged(object sender, TextChangedEventArgs e)
    {
        if (filling || current == null) return;
        current.Name = FolderName.Text;
        UpdateCrumbs();
        Changed();
    }

    void Items_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (!settingsShown) ShowInspector();
    }

    void Items_DoubleClick(object sender, MouseButtonEventArgs e)
    {
        if (NodeAt(e.OriginalSource) is { IsFolder: true } folder) OpenFolder(folder);
    }

    void Items_KeyDown(object sender, KeyEventArgs e)
    {
        var control = Keyboard.Modifiers == ModifierKeys.Control;
        if (e.Key == Key.F2 && Selected is { IsFolder: true } renamed) Rename(renamed);
        else if (e.Key == Key.Back && current != null && HolderOf(current).owner is { } up) OpenFolder(up, current);
        else if (Selected is not { } node) return;
        else if (e.Key == Key.Delete) Remove(node);
        else if (e.Key == Key.Enter && node.IsFolder) OpenFolder(node);
        else if (e.Key == Key.Escape) Items.SelectedItem = null;
        else if (control && e.Key is Key.Left or Key.Up) Move(node, -1);
        else if (control && e.Key is Key.Right or Key.Down) Move(node, 1);
        else return;
        e.Handled = true;
    }

    void Tree_SelectedItemChanged(object sender, RoutedPropertyChangedEventArgs<object> e)
    {
        if (e.NewValue is Node folder && (folder != current || settingsShown)) OpenFolder(folder);
    }

    // The folder already selected, clicked while the settings are up: back to it.
    void Tree_MouseUp(object sender, MouseButtonEventArgs e)
    {
        if (settingsShown && NodeAt(e.OriginalSource) is { } folder) OpenFolder(folder);
    }

    void Tree_KeyDown(object sender, KeyEventArgs e)
    {
        if (Tree.SelectedItem is not Node folder) return;
        if (e.Key == Key.Delete) Remove(folder);
        else if (e.Key == Key.F2) Rename(folder);
        else if (e.Key == Key.Up && Keyboard.Modifiers == ModifierKeys.Control) MoveFolder(folder, -1);
        else if (e.Key == Key.Down && Keyboard.Modifiers == ModifierKeys.Control) MoveFolder(folder, 1);
        else return;
        e.Handled = true;
    }

    // ---- adding ---------------------------------------------------------------------------

    // Where new items go: the folder shown, or a first one.
    Node RequireFolder()
    {
        if (settingsShown && current != null) OpenFolder(current);  // so that what is added is seen
        if (current != null) return current;
        var folder = AddRootFolder(T("Apps"));
        OpenFolder(folder);
        return folder;
    }

    Node AddRootFolder(string name)
    {
        var folder = Node.NewFolder(AppGroupImport.Unique(name, config.Folders));
        folder.Id = Config.NewId();
        folder.Expanded = true;
        Library.Show(store, folder);
        config.Folders.Add(folder);
        Changed();
        return folder;
    }

    // A folder that shows a directory has nothing added to it: the directory decides.
    bool Refuses(Node folder)
    {
        if (!folder.IsLive) return false;
        ShowToast(T("“{0}” shows a directory, so nothing can be added to it here.", folder.Name));
        return true;
    }

    static string ShownPath(string live) => live switch
    {
        "shell:Downloads" => T("Downloads"),
        "shell:Screenshots" => T("Screenshots"),
        _ => live,
    };

    void Add(Node folder, IReadOnlyList<Node> nodes, int at = -1)
    {
        if (nodes.Count == 0 || Refuses(folder)) return;
        foreach (var node in nodes)
        {
            if (at < 0 || at > folder.Items!.Count) folder.Items!.Add(node);
            else folder.Items.Insert(at++, node);
        }
        folder.Expanded = true;
        Changed();
        if (folder != current) return;
        Items.SelectedItem = nodes[0];
        Items.ScrollIntoView(nodes[0]);
    }

    void NewFolder_Click(object sender, RoutedEventArgs e)
    {
        OpenFolder(AddRootFolder(T("New folder")));
        FolderName.Focus();
        FolderName.SelectAll();
    }

    // ---- the menu bar ---------------------------------------------------------------------

    // What Edit acts on: the item picked in the page, or else the folder shown.
    Node? Target => settingsShown ? null : Selected ?? current;

    void Menu_Opened(object sender, RoutedEventArgs e)
    {
        var node = Target;
        UndoMenu.IsEnabled = undoRemove != null;
        RemoveMenu.IsEnabled = node != null;
        RemoveMenu.Header = node == null ? T("Remove") : T(node.IsFolder ? "Remove folder “{0}”" : "Remove “{0}”", node.Name.Replace("_", "__"));
        var list = node == null ? null : HolderOf(node).list;
        EarlierMenu.IsEnabled = node != null && list!.IndexOf(node) > 0;
        LaterMenu.IsEnabled = node != null && list!.IndexOf(node) < list.Count - 1;
        PinMenu.IsEnabled = !settingsShown && current != null && IsRoot(current);
        PinMenu.Header = T(PinMenu.IsEnabled && Shown(current!) ? "Unpin from taskbar" : "Pin to taskbar");
    }

    void Window_KeyDown(object sender, KeyEventArgs e)
    {
        var control = Keyboard.Modifiers == ModifierKeys.Control;
        var shift = Keyboard.Modifiers == (ModifierKeys.Control | ModifierKeys.Shift);
        if (shift && e.Key == Key.N) AddSubfolder();
        else if (!control) return;
        else if (e.Key == Key.N) NewFolder_Click(this, e);
        else if (e.Key == Key.I) AddApp();
        else if (e.Key == Key.O) AddFiles();
        else if (e.Key == Key.D) AddDirectory();
        else if (e.Key == Key.L) AddAddress();
        else if (e.Key == Key.OemComma) Settings_Click(this, e);
        else if (e.Key == Key.Z && Keyboard.FocusedElement is not TextBox) Undo_Click(this, e);
        else return;
        e.Handled = true;
    }

    void NewSubfolder_Click(object sender, RoutedEventArgs e) => AddSubfolder();
    void AddApp_Click(object sender, RoutedEventArgs e) => AddApp();
    void AddFiles_Click(object sender, RoutedEventArgs e) => AddFiles();
    void AddDirectory_Click(object sender, RoutedEventArgs e) => AddDirectory();
    void AddAddress_Click(object sender, RoutedEventArgs e) => AddAddress();
    void Exit_Click(object sender, RoutedEventArgs e) => Close();
    void OpenData_Click(object sender, RoutedEventArgs e) => OpenPage(store.Directory);
    void ProjectPage_Click(object sender, RoutedEventArgs e) => OpenPage($"https://github.com/{Updates.Repository}");

    void Earlier_Click(object sender, RoutedEventArgs e)
    {
        if (Target is { } node) Move(node, -1);
    }

    void Later_Click(object sender, RoutedEventArgs e)
    {
        if (Target is { } node) Move(node, 1);
    }

    void Remove_Click(object sender, RoutedEventArgs e)
    {
        if (Target is { } node) Remove(node);
    }

    void Undo_Click(object sender, RoutedEventArgs e)
    {
        var undo = undoRemove;
        undoRemove = null;
        HideToast();
        undo?.Invoke();
    }

    async void CheckNow_Click(object sender, RoutedEventArgs e)
    {
        if (updating) return;
        await CheckForUpdates(announce: false);
        if (settingsShown || update == null) return;
        if (update.Kind == Updates.Kind.Newer) OfferUpdate(Updates.Describe(update));
        else ShowToast(Updates.Describe(update));
    }

    void About_Click(object sender, RoutedEventArgs e) => new Notice("About",
        $"Taskbar Folders {Updates.Current}\n\n" + T("Folders on the Windows taskbar open a panel of their contents, and folders can hold folders."))
        { Owner = this }.ShowDialog();

    ContextMenu MenuUnder(Button button) => new()
    {
        PlacementTarget = button, Placement = System.Windows.Controls.Primitives.PlacementMode.Bottom,
        FlowDirection = FlowDirection, Language = Language,
    };

    void Add_Click(object sender, RoutedEventArgs e)
    {
        var menu = MenuUnder(AddButton);
        void Entry(string id, string glyph, string label, Action chosen)
        {
            var item = new MenuItem { Header = T(label), Icon = new TextBlock { Text = glyph, Style = (Style)FindResource("Glyph") } };
            System.Windows.Automation.AutomationProperties.SetAutomationId(item, id);
            item.Click += (_, _) => chosen();
            menu.Items.Add(item);
        }
        Entry("AddAppButton", "\uE71D", "Installed app…", AddApp);
        Entry("AddFilesButton", "\uE8A5", "Programs or files…", AddFiles);
        Entry("AddDirectoryButton", "\uE838", "Directory on disk…", AddDirectory);
        Entry("AddAddressButton", "\uE774", "Web address…", AddAddress);
        menu.Items.Add(new Separator());
        Entry("AddSubfolderButton", "\uE8F4", "New subfolder", AddSubfolder);
        Entry("AddDownloadsButton", "\uE896", "Downloads, live", () => AddLive("shell:Downloads", onTaskbar: false));
        Entry("AddScreenshotsButton", "\uE722", "Screenshots, live", () => AddLive("shell:Screenshots", onTaskbar: false));
        Entry("AddLiveButton", "\uE838", "Another directory, live…", () => AddLive(null, onTaskbar: false));
        menu.IsOpen = true;
    }

    // A folder of what is in a directory: inside the one shown, or on the taskbar.
    void AddLive(string? live, bool onTaskbar)
    {
        if (live == null)
        {
            var dialog = new OpenFolderDialog();
            if (dialog.ShowDialog(this) != true) return;
            live = dialog.FolderName;
        }
        var name = live.StartsWith("shell:") ? ShownPath(live) : Path.GetFileName(live.TrimEnd('\\')) is { Length: > 0 } last ? last : live;
        var owner = onTaskbar ? null : RequireFolder();
        if (owner != null && Refuses(owner)) return;
        var folder = owner == null ? AddRootFolder(name) : Node.NewFolder(AppGroupImport.Unique(name, owner.Items!));
        folder.Live = live;
        Library.Show(store, folder);
        Changed();
        if (owner == null) OpenFolder(folder);
        else Add(owner, new[] { folder });
    }

    void NewLive_Click(object sender, RoutedEventArgs e) => AddLive(null, onTaskbar: true);
    void NewDownloads_Click(object sender, RoutedEventArgs e) => AddLive("shell:Downloads", onTaskbar: true);
    void NewScreenshots_Click(object sender, RoutedEventArgs e) => AddLive("shell:Screenshots", onTaskbar: true);

    void AddSubfolder()
    {
        var owner = RequireFolder();
        if (Refuses(owner)) return;
        var folder = Node.NewFolder(AppGroupImport.Unique(T("New folder"), owner.Items!));
        Library.Show(store, folder);
        Add(owner, new[] { folder });
    }

    void AddFiles()
    {
        var dialog = new OpenFileDialog
        {
            Multiselect = true,
            DereferenceLinks = false,  // a shortcut keeps its arguments and identity
            Filter = T("Programs and shortcuts") + "|*.exe;*.lnk;*.url;*.bat;*.cmd|" + T("All files") + "|*.*",
            InitialDirectory = Environment.GetFolderPath(Environment.SpecialFolder.CommonPrograms),
        };
        if (dialog.ShowDialog(this) != true) return;
        Add(RequireFolder(), dialog.FileNames.Select(path => Library.FromPath(store, path)).ToList());
    }

    void AddDirectory()
    {
        var dialog = new OpenFolderDialog { Multiselect = true };
        if (dialog.ShowDialog(this) != true) return;
        Add(RequireFolder(), dialog.FolderNames.Select(path => Library.FromPath(store, path)).ToList());
    }

    void AddApp()
    {
        var picker = new AppPicker { Owner = this };
        if (picker.ShowDialog() != true) return;
        Add(RequireFolder(), picker.Chosen.Select(app => Library.FromThing(store, new Incoming.Thing(app.Target, app.Name))).ToList());
    }

    void AddAddress()
    {
        var prompt = new Prompt("Add a web address", "Address", "https://",
            typed => Library.AddressFrom(typed) == null ? T("That is not a web address. One looks like https://example.com.") : null) { Owner = this };
        if (prompt.ShowDialog() != true || Library.AddressFrom(prompt.Value) is not { } address) return;
        var host = new Uri(address).Host;
        Add(RequireFolder(), new[] { Library.FromThing(store, new Incoming.Thing(address, host.Length > 0 ? host : address)) });
    }

    void Import_Click(object sender, RoutedEventArgs e)
    {
        var groups = AppGroupImport.Read();
        if (groups.Count == 0)
        {
            new Notice(T("Import"), T("No App Group groups were found in {0}", AppGroupImport.DataFile)) { Owner = this }.ShowDialog();
            return;
        }
        var dialog = new ImportDialog(groups, config.Folders) { Owner = this };
        if (dialog.ShowDialog() != true) return;
        Node? parent = dialog.Parent_;
        if (parent == null && dialog.NewParentName != null) parent = AddRootFolder(dialog.NewParentName);
        Mouse.OverrideCursor = Cursors.Wait;
        List<string> notes;
        var before = config.Folders.Count;
        try
        {
            notes = AppGroupImport.Import(store, config, dialog.Chosen, parent);
        }
        finally { Mouse.OverrideCursor = null; }
        foreach (var folder in config.Folders) Library.Show(store, folder);
        Changed();
        Save();
        OpenFolder(parent ?? (config.Folders.Count > before ? config.Folders[before] : current));
        var summary = Count("Imported {0} group.|Imported {0} groups.", dialog.Chosen.Count);
        if (parent == null) summary += " " + T("Each new folder is added to the taskbar; switch off those you do not want there.");
        if (notes.Count > 0) summary += "\n\n" + string.Join("\n", notes);
        new Notice(T("Import"), summary) { Owner = this }.ShowDialog();
    }

    // ---- moving and removing --------------------------------------------------------------

    void Move(Node node, int by)
    {
        var (list, owner) = HolderOf(node);
        var at = list.IndexOf(node);
        var to = Math.Clamp(at + by, 0, list.Count - 1);
        if (to == at) return;
        list.RemoveAt(at);
        list.Insert(to, node);
        Changed();
        if (owner == current && owner != null) Items.SelectedItem = node;
        else if (node == current) OpenFolder(node);
    }

    void Remove(Node node)
    {
        var (list, owner) = HolderOf(node);
        var at = list.IndexOf(node);
        var pinned = owner == null && ManagesTaskbar && Pins.PinnedCopies(node).Count > 0;
        var inside = node.IsFolder ? node.Descendants().Count() : 0;
        var shown = current != null && PathTo(current).Contains(node);
        list.Remove(node);
        node.Pinned = null;  // its pin goes with it, and comes back with an undo
        Changed();
        if (shown) OpenFolder(owner ?? config.Folders.FirstOrDefault());
        else ShowInspector();
        var said = inside > 0 ? Count("Removed “{1}” and the {0} item in it.|Removed “{1}” and the {0} items in it.", inside, node.Name) : T("Removed “{0}”.", node.Name);
        if (pinned) said += " " + T("It is unpinned from the taskbar too.");
        undoRemove = () =>
        {
            list.Insert(Math.Min(at, list.Count), node);
            Changed();
            if (owner == null) OpenFolder(node);
            else OpenFolder(owner, node);
        };
        ShowToast(said, "Undo", () => Undo_Click(this, new RoutedEventArgs()));
    }

    void ShowToast(string text, string? action = null, Action? clicked = null)
    {
        ToastText.Text = T(text);
        Logbook.Write($"says: {ToastText.Text}");
        toastAction = clicked;
        ToastButton.Content = action == null ? null : T(action);
        ToastButton.Visibility = action == null ? Visibility.Collapsed : Visibility.Visible;
        Toast.Visibility = Visibility.Visible;
        toastTimer.Stop();
        toastTimer.Interval = TimeSpan.FromSeconds(action == null ? 8 : 15);  // time to reach the button
        toastTimer.Start();
        Prompt.Announce(ToastText);
    }

    void HideToast()
    {
        toastTimer.Stop();
        Toast.Visibility = Visibility.Collapsed;
        toastAction = null;
    }

    void ToastAction_Click(object sender, RoutedEventArgs e)
    {
        var action = toastAction;
        HideToast();
        action?.Invoke();
    }

    // ---- the taskbar ----------------------------------------------------------------------

    // A button and a menu say what they will do; whether the folder is pinned is said beside its name and in the list.
    void UpdatePin()
    {
        var pins = ManagesTaskbar ? Pins.PinnedIdentities() : new();
        foreach (var folder in config.Folders)
        {
            var there = !folder.Off && (!ManagesTaskbar || pins.Any(identity => Pins.Belongs(identity, folder)));
            folder.PinState = there ? "pinned" : Pinning(folder) ? "pinning" : "unpinned";
            folder.PinNote = folder.PinState switch
            {
                "pinned" => T("Pinned to the taskbar"),
                "pinning" => T("Being pinned to the taskbar…"),
                _ => T("Not pinned to the taskbar"),
            };
            foreach (var below in folder.Descendants()) below.PinState = below.PinNote = null;
        }
        var root = current != null && IsRoot(current);
        PinButton.Visibility = PinStatus.Visibility = root ? Visibility.Visible : Visibility.Collapsed;
        if (!root) return;
        var shown = current!.PinState == "pinned";
        PinSign.Visibility = shown ? Visibility.Visible : Visibility.Collapsed;
        PinWords.Text = current.PinNote + "  ·  ";
        PinGlyph.Text = shown ? "\uE77A" : "\uE718";
        PinLabel.Text = shown ? T("Unpin from taskbar") : current.PinState == "pinning" ? T("Pinning…") : T("Pin to taskbar");
        System.Windows.Automation.AutomationProperties.SetName(PinButton, PinLabel.Text);  // also when only its sign shows
        PinButton.ToolTip = shown
            ? T("Takes this folder off the taskbar. It is kept here.")
            : T("Puts this folder on the taskbar.");
    }

    // In a narrow window the button keeps its sign and gives its words' room to the folder's name.
    void Header_SizeChanged(object sender, SizeChangedEventArgs e) =>
        PinLabel.Visibility = e.NewSize.Width < 430 ? Visibility.Collapsed : Visibility.Visible;

    void Pin_Click(object sender, RoutedEventArgs e)
    {
        if (current != null && IsRoot(current)) TogglePin(current);
    }

    void PinMenu_Click(object sender, RoutedEventArgs e)
    {
        if (current != null && IsRoot(current)) TogglePin(current);
    }

    void TogglePin(Node folder)
    {
        if (!Pinning(folder)) SetShown(folder, !Shown(folder));  // else what was asked for is still being done
    }

    // ---- newer versions -------------------------------------------------------------------

    Updates.Result? update;        // what the last check found
    Updates.Outcome? failedUpdate; // the last update, if it did not install
    bool updating;                 // downloading or starting the installer
    string? updateStatus;          // how far that has got, for the Settings card
    TextBlock? updateLine;         // where the Settings card shows it
    readonly CancellationTokenSource closing = new();
    public bool AfterUpdate { get; set; }  // opened again by the update's waiter, after the installer

    async Task CheckForUpdates(bool announce)
    {
        update = await Updates.Check(store.Directory);
        var newer = update.Kind == Updates.Kind.Newer;
        UpdateBadge.Visibility = newer ? Visibility.Visible : Visibility.Collapsed;
        if (settingsShown) ShowSettings();
        else if (newer && announce) OfferUpdate(Updates.Describe(update));
    }

    // A newer version, with the one button that gets it.
    void OfferUpdate(string text)
    {
        if (update is not { Kind: Updates.Kind.Newer } found) return;
        if (Updates.CanUpdateItself) ShowToast(text, "Update", () => _ = UpdateNow());
        else ShowToast(text, "Download", () => OpenPage(found.Page));
    }

    // The newer version downloaded, checked and installed over this copy. The installer closes this
    // window and the waiter opens it again (see Updates).
    async Task UpdateNow()
    {
        if (updating) return;
        if (update is not { Kind: Updates.Kind.Newer }) await CheckForUpdates(announce: false);
        if (update is not { Kind: Updates.Kind.Newer } found)
        {
            ShowToast(update == null ? "Could not reach GitHub to check. Try again later." : Updates.Describe(update));
            return;
        }
        if (!Updates.CanUpdateItself)
        {
            OpenPage(found.Page);
            return;
        }
        updating = true;
        failedUpdate = null;
        updateStatus = T("Downloading version {0}…", found.Version);
        if (settingsShown) ShowSettings();  // its buttons off while this runs
        else ShowToast(updateStatus);
        try
        {
            var progress = new Progress<double?>(share =>
                UpdateStatus(T("Downloading version {0}…", found.Version) + (share is { } s ? $" {s:P0}" : "")));
            var installer = await Updates.Download(store.Directory, found, progress, closing.Token);
            if (!Save()) throw new Updates.Failed(T("your folders could not be saved first ({0})", unsaved));
            Updates.Install(store, installer, found);
            UpdateStatus(T("Installing version {0}. This window closes now and opens again when it is done.", found.Version));
            await Task.Delay(1500);  // long enough to read
            Close();
        }
        catch (OperationCanceledException) { updating = false; }  // the window is closing
        catch (Exception failure)
        {
            updating = false;
            updateStatus = null;
            if (settingsShown) ShowSettings();
            ShowToast(T("Could not update: {0}.", failure.Message.TrimEnd('.')), T("Release page"), () => OpenPage(found.Page));
        }
    }

    void UpdateStatus(string text)
    {
        updateStatus = text;
        if (settingsShown && updateLine != null) updateLine.Text = text;
        else ShowToast(text);
    }

    static void OpenPage(string address) => Process.Start(new ProcessStartInfo(address) { UseShellExecute = true });

    // ---- in the taskbar --------------------------------------------------------------------

    static string LoaderPath => Path.Combine(AppContext.BaseDirectory, "TbfLoader.exe");

    static (int code, string output) Loader(string arguments)
    {
        using var process = Process.Start(new ProcessStartInfo(LoaderPath, arguments)
        {
            UseShellExecute = false, RedirectStandardOutput = true, CreateNoWindow = true,
        })!;
        var output = process.StandardOutput.ReadToEnd();
        process.WaitForExit(90000);
        var code = process.HasExited ? process.ExitCode : -1;
        Logbook.Write($"loader {arguments}: {code}, {output.Trim()}");
        return (code, output.Trim());
    }

    // Folders are on while the app is installed; there is nothing to switch. The editor makes sure
    // of it when it opens, and says something only when they cannot run.
    async Task KeepRunning(bool repair)
    {
        if (Logbook.Programs.FirstOrDefault(name => !File.Exists(Path.Combine(AppContext.BaseDirectory, name))) is { } missing)
        {
            Logbook.Write($"{missing} is MISSING");
            Fault(T("Part of Taskbar Folders is missing ({0}). An antivirus program may have taken it away: allow the folder {1} in it, and install Taskbar Folders again.",
                missing, AppContext.BaseDirectory.TrimEnd('\\')), canRepair: false);
            return;
        }
        RepairButton.IsEnabled = false;
        var tripped = false;
        var said = "";
        var running = await Task.Run(() =>
        {
            var status = Loader("--status");
            if (status.code == 0) return true;
            tripped = status.output.Contains("breaker");
            if (tripped && !repair) return false;  // only the user's say-so resets the breaker
            said = Loader(repair ? "--repair" : "--load").output;
            status = Loader("--status");
            tripped = status.output.Contains("breaker");
            return status.code == 0;
        });
        RepairButton.IsEnabled = true;
        if (running) Fault(null, canRepair: false);
        else if (tripped) Fault("Folders stopped after Windows Explorer kept closing.", canRepair: true);
        // The loader's own words (src\loader): why it could not follow a Windows update.
        else if (said.Contains("x64 processor")) Fault("Folders need a PC with an Intel or AMD processor: they cannot work on Windows on Arm.", canRepair: false);
        else if (said.Contains("does not have this build's symbols"))
            Fault(T("Windows was updated, and Microsoft has not yet published what folders need to follow it. They come back at a later sign-in, once it has."), canRepair: true);
        else if (said.Contains("symbol server could not be reached") || said.Contains("download did not finish"))
            Fault(T("Folders need a file from Microsoft for this version of Windows, and it could not be fetched. It is being tried again for a few minutes. Check the internet connection, and that nothing on this network blocks msdl.microsoft.com."), canRepair: true);
        else if (said.Contains("file copy or move"))
            Fault(T("Folders start by themselves once the copy or move that is open in File Explorer has finished. It may be waiting for an answer."), canRepair: false);
        else Fault("Folders are not running in the taskbar.", canRepair: true);
        if (!running) _ = UntilRunning();
    }

    // The loader may still get there by itself, in the background. The note goes when it has.
    async Task UntilRunning()
    {
        if (waiting) return;
        waiting = true;
        while (FaultCard.Visibility == Visibility.Visible && !TaskbarSync.Running) await Task.Delay(1000);
        waiting = false;
        if (FaultCard.Visibility != Visibility.Visible) return;
        Fault(null, canRepair: false);
        await SyncTaskbar();
    }

    bool waiting;  // for that

    void Fault(string? text, bool canRepair)
    {
        FaultCard.Visibility = text == null ? Visibility.Collapsed : Visibility.Visible;
        FaultText.Text = T(text ?? "");
        if (text != null) Logbook.Write($"says: {FaultText.Text}");
        RepairButton.Visibility = canRepair ? Visibility.Visible : Visibility.Collapsed;
    }

    async void Repair_Click(object sender, RoutedEventArgs e) => await KeepRunning(repair: true);

    // ---- a picture of the window, for checking how it looks --------------------------------

    public void ScreenshotAndClose(string path, string? folder, string? item, bool settings, string? menu, bool fault, bool pane)
    {
        WindowStartupLocation = WindowStartupLocation.Manual;
        Left = -30000;
        Top = 0;
        ShowActivated = false;
        ShowInTaskbar = false;
        Show();
        if (folder != null && config.Everything().FirstOrDefault(n => n.IsFolder && n.Name == folder) is { } shown)
            OpenFolder(shown);
        if (item != null) Items.SelectedItem = current?.Items!.FirstOrDefault(n => n.Name == item);
        if (settings) ShowSettings();
        if (fault) Fault("Folders stopped after Windows Explorer kept closing.", canRepair: true);
        // A menu closes itself at once in a window that has no focus, so its popup is opened directly.
        var opened = MenuBar.Items.OfType<MenuItem>().FirstOrDefault(m => (m.Header as string)?.Replace("_", "") == menu);
        System.Windows.Controls.Primitives.Popup? popup = null;
        if (opened != null)
        {
            UpdateLayout();
            Menu_Opened(opened, new RoutedEventArgs());
            popup = opened.Template.FindName("PART_Popup", opened) as System.Windows.Controls.Primitives.Popup;
            if (popup != null) popup.IsOpen = true;
        }
        Dispatcher.BeginInvoke(DispatcherPriority.ApplicationIdle, () =>
        {
            var content = pane ? Inspector : (FrameworkElement)Content;
            var size = new Size(content.ActualWidth + content.Margin.Left + content.Margin.Right, content.ActualHeight + content.Margin.Top + content.Margin.Bottom);
            var picture = new RenderTargetBitmap((int)size.Width, (int)size.Height, 96, 96, PixelFormats.Pbgra32);
            var backdrop = new DrawingVisual();
            using (var drawing = backdrop.RenderOpen())
                drawing.DrawRectangle(Background, null, new Rect(size));
            picture.Render(backdrop);
            picture.Render(content);
            if (opened != null && popup is { Child: FrameworkElement list })
            {
                var at = opened.TranslatePoint(new Point(0, opened.ActualHeight), content);
                var over = new DrawingVisual();
                using (var drawing = over.RenderOpen())
                    drawing.DrawRectangle(new VisualBrush(list), null, new Rect(at, new Size(list.ActualWidth, list.ActualHeight)));
                picture.Render(over);
            }
            // The window turns a right-to-left language's contents round, and only the contents were drawn.
            BitmapSource seen = Direction == FlowDirection.RightToLeft ? new TransformedBitmap(picture, new ScaleTransform(-1, 1)) : picture;
            ShellInterop.SavePng(seen, path);
            Application.Current.Shutdown();
        });
    }
}
