// Choosing installed apps, what to bring over from App Group, and the small questions.
using System.ComponentModel;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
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
