// Choosing installed apps, one of the icons in a file, a colour, what to bring over from App Group, and the small questions.
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using static TbfSettings.Words;

namespace TbfSettings;

public abstract class Dialog : Window
{
    protected readonly DockPanel Body = new() { Margin = new Thickness(20) };

    protected Dialog(string title, int width, int height, string accept, bool cancel = true)
    {
        Title = T(title);
        FlowDirection = Direction;
        Language = System.Windows.Markup.XmlLanguage.GetLanguage(Code);
        Width = width;
        if (height > 0) Height = height;
        else SizeToContent = SizeToContent.Height;
        WindowStartupLocation = WindowStartupLocation.CenterOwner;
        ShowInTaskbar = false;
        ResizeMode = height > 0 ? ResizeMode.CanResize : ResizeMode.NoResize;
        SetResourceReference(BackgroundProperty, "WindowBrush");
        SetResourceReference(ForegroundProperty, "TextBrush");
        SetResourceReference(FontFamilyProperty, "UiFont");
        FontSize = 13;
        UseLayoutRounding = true;
        TextOptions.SetTextFormattingMode(this, TextFormattingMode.Display);
        SourceInitialized += (_, _) => Theme.TitleBar(this);
        Content = Body;
        var buttons = new StackPanel
        {
            Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 16, 0, 0),
        };
        var ok = new Button { Content = T(accept), IsDefault = true, MinWidth = 88, Style = (Style)Application.Current.FindResource("Primary") };
        ok.Click += (_, _) =>
        {
            if (Accept()) DialogResult = true;
        };
        buttons.Children.Add(ok);
        if (cancel) buttons.Children.Add(new Button { Content = T("Cancel"), IsCancel = true, MinWidth = 88, Margin = new Thickness(8, 0, 0, 0) });
        else ok.IsCancel = true;
        DockPanel.SetDock(buttons, Dock.Bottom);
        Body.Children.Add(buttons);
    }

    protected abstract bool Accept();

    protected static TextBlock Words(string text, string? style = null, Thickness margin = default)
    {
        var block = new TextBlock { Text = T(text), TextWrapping = TextWrapping.Wrap, Margin = margin };
        if (style != null) block.Style = (Style)Application.Current.FindResource(style);
        return block;
    }
}

public sealed class Notice : Dialog
{
    public Notice(string title, string text) : base(title, 440, 0, "OK", cancel: false) => Body.Children.Add(Words(text));

    protected override bool Accept() => true;
}

// A folder that could not be pinned: why, and what can be done about it. Accepted means that it is to be tried again.
public sealed class NotPinned : Dialog
{
    // `allow`: the directories that a program against viruses would have to let be. `shortcut`: the file to pin by hand.
    public NotPinned(string folder, string why, string[]? allow, string? shortcut)
        : base(T("“{0}” could not be pinned", folder), 520, 0, "Try again")
    {
        var lines = new StackPanel();
        Body.Children.Add(lines);
        lines.Children.Add(Words(why));
        void Heading(string text)
        {
            var words = Words(text, null, new Thickness(0, 16, 0, 4));
            words.FontWeight = FontWeights.SemiBold;
            lines.Children.Add(words);
        }
        if (allow != null)
        {
            Heading(T("If you use an antivirus program"));
            lines.Children.Add(Words("Allow these two folders in it, then try again. The first has the app, the second your folders and their shortcuts."));
            var places = new TextBox
            {
                Text = string.Join("\n", allow.Select(place => place.TrimEnd('\\'))), IsReadOnly = true, AcceptsReturn = true,
                TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 8, 0, 0), FlowDirection = FlowDirection.LeftToRight,
            };
            System.Windows.Automation.AutomationProperties.SetName(places, T("The folders to allow"));
            lines.Children.Add(places);
        }
        if (shortcut != null)
        {
            Heading(T("Pin it yourself"));
            lines.Children.Add(Words("Show its shortcut, right-click it and choose “Pin to taskbar”, which may be under “Show more options”. It then works like any other folder here."));
            var show = new Button { Content = T("Show the shortcut"), HorizontalAlignment = HorizontalAlignment.Left, Margin = new Thickness(0, 8, 0, 0) };
            show.Click += (_, _) => ShellInterop.ShowInExplorer(shortcut);
            lines.Children.Add(show);
        }
        Heading(T("If it still does not work"));
        lines.Children.Add(Words("Switch on the detailed log under Settings › Help with a problem, try once more, and send the file with your report."));
    }

    protected override bool Accept() => true;
}

public sealed class Prompt : Dialog
{
    readonly TextBox box = new();
    readonly TextBlock said = Words("", null, new Thickness(0, 8, 0, 0));
    readonly Func<string, string?> problem;
    public string Value => box.Text;

    // `problem` says what is wrong with what was typed, or null: until it is right the dialog stays.
    public Prompt(string title, string label, string initial, Func<string, string?> problem) : base(title, 440, 0, "Add")
    {
        this.problem = problem;
        said.SetResourceReference(TextBlock.ForegroundProperty, "WarningBrush");
        said.Visibility = Visibility.Collapsed;
        System.Windows.Automation.AutomationProperties.SetLiveSetting(said, System.Windows.Automation.AutomationLiveSetting.Assertive);
        DockPanel.SetDock(said, Dock.Bottom);
        Body.Children.Add(said);
        box.Text = initial;
        System.Windows.Automation.AutomationProperties.SetName(box, T(label));
        var words = Words(label, "Muted", new Thickness(0, 0, 0, 6));
        DockPanel.SetDock(words, Dock.Top);
        Body.Children.Add(words);
        Body.Children.Add(box);
        Loaded += (_, _) =>
        {
            Keyboard.Focus(box);
            box.CaretIndex = box.Text.Length;
        };
    }

    protected override bool Accept()
    {
        var wrong = problem(Value);
        said.Text = wrong ?? "";
        said.Visibility = wrong == null ? Visibility.Collapsed : Visibility.Visible;
        if (wrong == null) return true;
        Announce(said);
        Keyboard.Focus(box);
        return false;
    }

    // Has a screen reader say a text that has just changed.
    public static void Announce(UIElement text) =>
        System.Windows.Automation.Peers.UIElementAutomationPeer.CreatePeerForElement(text)?
            .RaiseAutomationEvent(System.Windows.Automation.Peers.AutomationEvents.LiveRegionChanged);
}

public sealed class AppPicker : Dialog
{
    sealed class Row : INotifyPropertyChanged
    {
        BitmapSource? icon;
        public required ShellInterop.InstalledApp App { get; init; }
        public string Name => App.Name;
        public BitmapSource? Icon
        {
            get => icon;
            set
            {
                icon = value;
                PropertyChanged?.Invoke(this, new(nameof(Icon)));
            }
        }
        public event PropertyChangedEventHandler? PropertyChanged;
        public override string ToString() => Name;  // what screen readers say
    }

    readonly ListBox list = new() { SelectionMode = SelectionMode.Extended };
    readonly List<Row> rows = ShellInterop.InstalledApps().Select(app => new Row { App = app }).ToList();
    int pictured;
    public List<ShellInterop.InstalledApp> Chosen { get; } = new();

    public AppPicker() : base("Add installed apps", 480, 600, "Add")
    {
        var search = new TextBox { Margin = new Thickness(0, 0, 0, 10) };
        System.Windows.Automation.AutomationProperties.SetName(search, T("Search"));
        search.TextChanged += (_, _) => list.ItemsSource =
            rows.Where(a => a.Name.Contains(search.Text, StringComparison.CurrentCultureIgnoreCase)).ToList();
        var hint = Words("Type to search. Hold Ctrl to choose several.", "Muted", new Thickness(0, 0, 0, 8));
        DockPanel.SetDock(search, Dock.Top);
        DockPanel.SetDock(hint, Dock.Top);
        Body.Children.Add(search);
        Body.Children.Add(hint);

        var line = new FrameworkElementFactory(typeof(StackPanel));
        line.SetValue(StackPanel.OrientationProperty, Orientation.Horizontal);
        var picture = new FrameworkElementFactory(typeof(Image));
        picture.SetBinding(Image.SourceProperty, new System.Windows.Data.Binding(nameof(Row.Icon)));
        picture.SetValue(WidthProperty, 24.0);
        picture.SetValue(HeightProperty, 24.0);
        picture.SetValue(MarginProperty, new Thickness(0, 0, 10, 0));
        var name = new FrameworkElementFactory(typeof(TextBlock));
        name.SetBinding(TextBlock.TextProperty, new System.Windows.Data.Binding(nameof(Row.Name)));
        name.SetValue(VerticalAlignmentProperty, VerticalAlignment.Center);
        line.AppendChild(picture);
        line.AppendChild(name);
        list.ItemTemplate = new DataTemplate { VisualTree = line };
        list.ItemsSource = rows;
        list.MouseDoubleClick += (_, _) =>
        {
            if (Accept()) DialogResult = true;
        };
        Body.Children.Add(list);
        Loaded += (_, _) =>
        {
            Keyboard.Focus(search);
            Picture();
        };
        Closed += (_, _) => pictured = rows.Count;
    }

    // A few at a time, between the things the user does, so that the list is there at once.
    void Picture()
    {
        for (var i = 0; i < 6 && pictured < rows.Count; i++, pictured++)
            rows[pictured].Icon = ShellInterop.Picture(rows[pictured].App.Target, 48);
        if (pictured < rows.Count) Dispatcher.BeginInvoke(DispatcherPriority.Background, Picture);
    }

    protected override bool Accept()
    {
        Chosen.Clear();
        Chosen.AddRange(list.SelectedItems.Cast<Row>().Select(row => row.App));
        return Chosen.Count > 0;
    }
}

// The icons in a program or library, to choose one of them, as Windows asks for a shortcut's.
public sealed class IconPicker : Dialog
{
    sealed class Cell(int index) : INotifyPropertyChanged
    {
        BitmapSource? picture;
        public int Index => index;
        public BitmapSource? Picture
        {
            get => picture;
            set
            {
                picture = value;
                PropertyChanged?.Invoke(this, new(nameof(Picture)));
            }
        }
        public event PropertyChangedEventHandler? PropertyChanged;
        public override string ToString() => T("Icon {0}", index + 1);  // what screen readers say
    }

    const int Side = 32;  // as large as Windows shows them there
    readonly string file;
    readonly List<Cell> cells;
    readonly ListBox list = new() { SelectionMode = SelectionMode.Single, Padding = new Thickness(6) };
    int pictured;

    public int Chosen => (list.SelectedItem as Cell)?.Index ?? 0;

    public IconPicker(string file, int count) : base("Choose an icon", 540, 520, "OK")
    {
        this.file = file;
        cells = Enumerable.Range(0, count).Select(index => new Cell(index)).ToList();
        var about = Words(Count("{0} icon in {1}|{0} icons in {1}", count, System.IO.Path.GetFileName(file)), "Muted", new Thickness(0, 0, 0, 10));
        DockPanel.SetDock(about, Dock.Top);
        Body.Children.Add(about);

        var picture = new FrameworkElementFactory(typeof(Image));
        picture.SetBinding(Image.SourceProperty, new System.Windows.Data.Binding(nameof(Cell.Picture)));
        picture.SetValue(WidthProperty, (double)Side);
        picture.SetValue(HeightProperty, (double)Side);
        picture.SetValue(MarginProperty, new Thickness(2, 5, 2, 5));
        list.ItemTemplate = new DataTemplate { VisualTree = picture };
        list.ItemsPanel = new ItemsPanelTemplate(new FrameworkElementFactory(typeof(WrapPanel)));
        ScrollViewer.SetHorizontalScrollBarVisibility(list, ScrollBarVisibility.Disabled);
        System.Windows.Automation.AutomationProperties.SetName(list, T("Icons"));
        list.ItemsSource = cells;
        list.SelectedIndex = 0;
        list.MouseDoubleClick += (_, e) =>
        {
            if (e.OriginalSource is DependencyObject on && ItemsControl.ContainerFromElement(list, on) != null) DialogResult = true;
        };
        Body.Children.Add(list);
        Loaded += (_, _) =>
        {
            (list.ItemContainerGenerator.ContainerFromIndex(0) as UIElement)?.Focus();
            Picture();
        };
        Closed += (_, _) => pictured = cells.Count;
    }

    // Some at a time, so that the window is there at once however many there are.
    void Picture()
    {
        var some = Math.Min(24, cells.Count - pictured);
        if (some <= 0) return;
        var pictures = ShellInterop.IconsIn(file, pictured, some, (int)Math.Round(Side * VisualTreeHelper.GetDpi(this).DpiScaleX));
        foreach (var picture in pictures) cells[pictured++].Picture = picture;
        Dispatcher.BeginInvoke(DispatcherPriority.Background, Picture);
    }

    protected override bool Accept() => list.SelectedItem != null;
}

public sealed class ImportDialog : Dialog
{
    readonly List<(CheckBox box, AppGroupImport.Group group)> groups = new();
    readonly List<(RadioButton choice, Node folder)> into = new();
    readonly RadioButton separate = new() { Content = T("As folders of their own, each with its place on the taskbar"), IsChecked = true, GroupName = "where" };
    readonly RadioButton fresh = new() { Content = T("Inside a new folder:"), GroupName = "where" };
    readonly TextBox name = new() { Text = T("Apps"), Margin = new Thickness(27, 2, 0, 0) };

    public List<AppGroupImport.Group> Chosen { get; } = new();
    public Node? Parent_ { get; private set; }
    public string? NewParentName { get; private set; }

    public ImportDialog(List<AppGroupImport.Group> found, IList<Node> folders) : base("Import from App Group", 500, 620, "Import")
    {
        var where = new StackPanel();
        where.Children.Add(Words("BRING THEM IN", "SectionLabel", new Thickness(0, 14, 0, 6)));
        where.Children.Add(separate);
        foreach (var folder in folders)
        {
            var choice = new RadioButton { Content = T("Inside “{0}”", folder.Name), GroupName = "where" };
            into.Add((choice, folder));
            where.Children.Add(choice);
        }
        where.Children.Add(fresh);
        System.Windows.Automation.AutomationProperties.SetName(name, T("New folder's name"));
        name.GotKeyboardFocus += (_, _) => fresh.IsChecked = true;
        where.Children.Add(name);
        where.Children.Add(Words("App Group keeps its own pins and settings; nothing of it is changed.", "Muted", new Thickness(0, 10, 0, 0)));
        DockPanel.SetDock(where, Dock.Bottom);
        Body.Children.Add(where);

        var title = Words("GROUPS", "SectionLabel", new Thickness(0, 0, 0, 6));
        DockPanel.SetDock(title, Dock.Top);
        Body.Children.Add(title);
        var checks = new StackPanel();
        foreach (var group in found)
        {
            var box = new CheckBox { Content = Count("{1}  ({0} app)|{1}  ({0} apps)", group.Entries.Count, group.Name), IsChecked = true };
            groups.Add((box, group));
            checks.Children.Add(box);
        }
        Body.Children.Add(new ScrollViewer { Content = checks, VerticalScrollBarVisibility = ScrollBarVisibility.Auto });
    }

    protected override bool Accept()
    {
        Chosen.Clear();
        Chosen.AddRange(groups.Where(g => g.box.IsChecked == true).Select(g => g.group));
        Parent_ = into.FirstOrDefault(i => i.choice.IsChecked == true).folder;
        NewParentName = null;
        if (fresh.IsChecked == true)
        {
            var typed = name.Text.Trim();
            if (typed.Length == 0) return false;
            NewParentName = typed;
        }
        return Chosen.Count > 0;
    }
}

// Windows' own window for a colour. The colours made in it are there again the next time, until the program ends.
static class ColorDialog
{
    [StructLayout(LayoutKind.Sequential)]
    struct Request
    {
        public int Size;
        public IntPtr Owner, Instance;
        public int Color;
        public IntPtr Custom;
        public int Flags;
        public IntPtr Data, Hook, Template;
    }

    [DllImport("comdlg32.dll", CharSet = CharSet.Unicode, EntryPoint = "ChooseColorW")] static extern bool ChooseColor(ref Request request);

    static readonly int[] made = Enumerable.Repeat(0xFFFFFF, 16).ToArray();

    public static Color? Ask(Window owner, Color now)
    {
        const int StartWith = 0x1, WithAll = 0x2;
        var custom = GCHandle.Alloc(made, GCHandleType.Pinned);
        try
        {
            var request = new Request
            {
                Size = Marshal.SizeOf<Request>(), Owner = new WindowInteropHelper(owner).Handle, Color = now.R | now.G << 8 | now.B << 16,
                Custom = custom.AddrOfPinnedObject(), Flags = StartWith | WithAll,
            };
            return ChooseColor(ref request) ? Color.FromRgb((byte)request.Color, (byte)(request.Color >> 8), (byte)(request.Color >> 16)) : null;
        }
        finally { custom.Free(); }
    }
}
