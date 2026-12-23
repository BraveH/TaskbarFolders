// The pane on the right (what is selected, or the folder shown), and the settings page.
using System.Diagnostics;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Data;
using System.Windows.Input;
using System.Windows.Media;
using Microsoft.Win32;

namespace TbfSettings;

public partial class MainWindow
{
    static readonly string Pictures = "Pictures and programs|*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tif;*.ico;*.exe;*.lnk;*.dll|All files|*.*";

    // ---- small parts ------------------------------------------------------------------------

    TextBlock Text(Panel into, string text, string? style = null, Thickness? margin = null)
    {
        var block = new TextBlock { Text = text, TextWrapping = TextWrapping.Wrap, Margin = margin ?? default };
        if (style != null) block.Style = (Style)FindResource(style);
        into.Children.Add(block);
        return block;
    }

    void Section(Panel into, string title) => Text(into, title.ToUpperInvariant(), "SectionLabel", new Thickness(0, 20, 0, 8));
    void Caption(Panel into, string text) => Text(into, text, "Muted", new Thickness(0, 6, 0, 0));

    TextBox Field(Panel into, string label, string value, Action<string> set)
    {
        Text(into, label, "Muted", new Thickness(0, 10, 0, 4));
        var box = new TextBox { Text = value };
        System.Windows.Automation.AutomationProperties.SetName(box, label);
        box.TextChanged += (_, _) =>
        {
            set(box.Text);
            Changed();
        };
        into.Children.Add(box);
        return box;
    }

    CheckBox Switch(Panel into, string label, bool value, Action<bool> set)
    {
        var box = new CheckBox
        {
            Content = new TextBlock { Text = label, TextWrapping = TextWrapping.Wrap }, IsChecked = value,
            Style = (Style)FindResource("Switch"), Margin = new Thickness(0, 6, 0, 0),
        };
        System.Windows.Automation.AutomationProperties.SetName(box, label);
        box.Checked += (_, _) => set(true);
        box.Unchecked += (_, _) => set(false);
        into.Children.Add(box);
        return box;
    }

    // A few choices side by side, one of them taken.
    void Segments(Panel into, string name, string[] labels, int taken, Action<int> choose)
    {
        var row = new UniformGrid { Rows = 1 };
        for (var i = 0; i < labels.Length; i++)
        {
            var at = i;
            var choice = new RadioButton
            {
                Content = labels[i], IsChecked = i == taken, GroupName = name, Style = (Style)FindResource("Segment"),
            };
            choice.Checked += (_, _) => choose(at);
            row.Children.Add(choice);
        }
        var frame = new Border { CornerRadius = new CornerRadius(8), Padding = new Thickness(2), Child = row, BorderThickness = new Thickness(1) };
        frame.SetResourceReference(Border.BackgroundProperty, "HoverBrush");
        frame.SetResourceReference(Border.BorderBrushProperty, "StrokeBrush");
        into.Children.Add(frame);
    }

    // A number with a button either side.
    void Stepper(Panel into, string label, int value, int least, int most, Func<int, string> say, Action<int> set)
    {
        var line = new DockPanel { Margin = new Thickness(0, 8, 0, 0) };
        var controls = new StackPanel { Orientation = Orientation.Horizontal };
        DockPanel.SetDock(controls, Dock.Right);
        var shown = new TextBlock { Text = say(value), MinWidth = 72, TextAlignment = TextAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
        Button Step(string glyph, int by, string named)
        {
            var button = new Button
            {
                Content = new TextBlock { Text = glyph, Style = (Style)FindResource("Glyph"), FontSize = 11 }, Width = 32, Padding = default,
            };
            System.Windows.Automation.AutomationProperties.SetName(button, named);
            button.Click += (_, _) =>
            {
                var next = Math.Clamp(value + by, least, most);
                if (next == value) return;
                value = next;
                shown.Text = say(value);
                set(value);
                Changed();
            };
            return button;
        }
        controls.Children.Add(Step("\uE738", -1, "Fewer " + label.ToLowerInvariant()));
        controls.Children.Add(shown);
        controls.Children.Add(Step("\uE710", 1, "More " + label.ToLowerInvariant()));
        line.Children.Add(controls);
        line.Children.Add(new TextBlock { Text = label, VerticalAlignment = VerticalAlignment.Center });
        into.Children.Add(line);
    }

    Button Action(Panel into, string label, Action click, string? style = null)
    {
        var button = new Button { Content = label, Margin = new Thickness(0, 8, 8, 0) };
        if (style != null) button.Style = (Style)FindResource(style);
        button.Click += (_, _) => click();
        into.Children.Add(button);
        return button;
    }

    WrapPanel Line(Panel into)
    {
        var line = new WrapPanel();
        into.Children.Add(line);
        return line;
    }

    // A picture and a name, as the head of the pane.
    void Head(Node node, string kind)
    {
        var head = new DockPanel();
        var picture = new Image { Width = 44, Height = 44, Margin = new Thickness(0, 0, 12, 0) };
        picture.SetBinding(Image.SourceProperty, new Binding(nameof(Node.Image)) { Source = node });
        RenderOptions.SetBitmapScalingMode(picture, BitmapScalingMode.HighQuality);
        DockPanel.SetDock(picture, Dock.Left);
        head.Children.Add(picture);
        var words = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
        var name = new TextBlock { FontSize = 15, FontWeight = FontWeights.SemiBold, TextTrimming = TextTrimming.CharacterEllipsis };
        name.SetBinding(TextBlock.TextProperty, new Binding(nameof(Node.Name)) { Source = node });
        words.Children.Add(name);
        Text(words, kind, "Muted");
        head.Children.Add(words);
        Inspector.Children.Add(head);
    }

    // ---- the pane ---------------------------------------------------------------------------

    void FillInspector()
    {
        Inspector.Children.Clear();
        if (current == null) return;
        if (Selected is { IsFolder: false } item) ShowItem(item);
        else ShowFolder(Selected ?? current);
    }

    void ShowFolder(Node folder)
    {
        var root = IsRoot(folder);
        Head(folder, root ? "Folder on the taskbar" : "Folder");
        if (folder != current) Action(Line(Inspector), "Open", () => OpenFolder(folder), "Primary");
        if (folder != current) Field(Inspector, "Name", folder.Name, value => folder.Name = value);

        ShowPictureChoice(folder);

        if (root)
        {
            Section(Inspector, "When it doesn't all fit");
            Segments(Inspector, "view", new[] { "Scroll", "Swipe pages" }, folder.View == "pages" ? 1 : 0, chosen =>
            {
                folder.View = chosen == 1 ? "pages" : null;
                Changed();
            });

            Section(Inspector, "Size of the panel");
            var grid = folder.Sizing == "grid";
            Segments(Inspector, "sizing", new[] { "Screen share", "Rows × columns" }, grid ? 1 : 0, chosen =>
            {
                folder.Sizing = chosen == 1 ? "grid" : null;
                if (chosen == 1)
                {
                    folder.MaxColumns ??= 4;
                    folder.MaxRows ??= 3;
                }
                Changed();
                ShowInspector();
            });
            if (grid)
            {
                Stepper(Inspector, "Columns", folder.MaxColumns ?? 4, 1, 100, n => n.ToString(), n => folder.MaxColumns = n);
                Stepper(Inspector, "Rows", folder.MaxRows ?? 3, 1, 100, n => n.ToString(), n => folder.MaxRows = n);
                Caption(Inspector, "The most it shows at once, here and in every folder opened from here.");
            }
            else
            {
                Caption(Inspector, $"Up to {config.Settings.MaxWidthPercent}% of the screen's width and " +
                                   $"{config.Settings.MaxHeightPercent}% of its height (see Settings), here and in every folder opened from here.");
            }
        }

        // With rows and columns given, the root decides; a folder's own column count would fight it.
        if (RootOf(folder).Sizing != "grid")
        {
            Section(Inspector, "Layout");
            Stepper(Inspector, "Columns", folder.Columns, 0, 64, n => n == 0 ? "Automatic" : n.ToString(), n => folder.Columns = n);
        }

        Inspector.Children.Add(new Separator { Margin = new Thickness(-8, 18, -8, 4) });
        Action(Line(Inspector), "Remove folder", () => Remove(folder), "Danger");
    }

    // What the folder looks like, on the taskbar and inside another folder.
    void ShowPictureChoice(Node folder)
    {
        Section(Inspector, "Icon");
        var choices = new (string? Style, string Label)[]
        {
            (null, "Its apps"),
            (FolderArt.Plain, "Plain folder"),
            (FolderArt.Initials, "Initials"),
            (FolderArt.Own, "Your picture"),
        };
        var grid = new UniformGrid { Columns = 2, Margin = new Thickness(-3, 0, -3, 0) };
        foreach (var (style, label) in choices)
        {
            var content = new StackPanel();
            var missing = style == FolderArt.Own && string.IsNullOrEmpty(folder.Picture);
            if (missing)
            {
                var plus = new TextBlock { Text = "\uEB9F", FontSize = 26, Style = (Style)FindResource("Glyph"), Height = 36, HorizontalAlignment = HorizontalAlignment.Center };
                plus.SetResourceReference(TextBlock.ForegroundProperty, "MutedBrush");
                content.Children.Add(plus);
            }
            else
            {
                content.Children.Add(new Image { Source = FolderArt.Draw(store, folder, 72, style), Width = 36, Height = 36 });
            }
            content.Children.Add(new TextBlock { Text = label, FontSize = 12, Margin = new Thickness(0, 6, 0, 0), HorizontalAlignment = HorizontalAlignment.Center });
            var choice = new RadioButton
            {
                Content = content, GroupName = "Icon", Style = (Style)FindResource("Choice"),
                IsChecked = (folder.IconStyle ?? "") == (style ?? "") || (style == null && folder.IconStyle == FolderArt.FromApps),
            };
            System.Windows.Automation.AutomationProperties.SetName(choice, label);
            choice.Click += (_, _) =>
            {
                if (style == FolderArt.Own && string.IsNullOrEmpty(folder.Picture) && !ChoosePicture(folder))
                {
                    ShowInspector();
                    return;
                }
                Restyle(folder, style);
            };
            grid.Children.Add(choice);
        }
        Inspector.Children.Add(grid);
        if (folder.IconStyle == FolderArt.Own)
            Action(Line(Inspector), "Choose another picture…", () =>
            {
                if (ChoosePicture(folder)) Restyle(folder, FolderArt.Own);
            });
    }

    void Restyle(Node folder, string? style)
    {
        folder.IconStyle = style;
        folder.Image = FolderArt.Draw(store, folder, 64);
        Changed();
        ShowInspector();
    }

    bool ChoosePicture(Node folder)
    {
        var dialog = new OpenFileDialog { Filter = Pictures };
        return dialog.ShowDialog(this) == true && TakePicture(folder, dialog.FileName);
    }

    bool TakePicture(Node folder, string file)
    {
        if (FolderArt.Choose(store, folder, file)) return true;
        ShowToast("No picture could be read from " + Path.GetFileName(file));
        return false;
    }

    void ShowItem(Node item)
    {
        var web = Library.IsAddress(item.Target);
        var app = Library.IsAppsFolder(item.Target);
        Head(item, web ? "Web address" : app ? "App" : "Program or file");

        var problem = new TextBlock { TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 12, 0, 0) };
        problem.SetResourceReference(TextBlock.ForegroundProperty, "WarningBrush");
        problem.SetBinding(TextBlock.TextProperty,
            new Binding(nameof(Node.Problem)) { Source = item, StringFormat = "Target {0}.", TargetNullValue = "" });
        Inspector.Children.Add(problem);

        Field(Inspector, "Name", item.Name, value => item.Name = value);
        Field(Inspector, web ? "Address" : "Target", item.Target, value =>
        {
            item.Target = value;
            item.Problem = Library.ProblemWith(item);
        });
        if (!web)
        {
            Field(Inspector, "Arguments", item.Args, value => item.Args = value);
            if (!app) Field(Inspector, "Start in (empty: beside the program)", item.WorkingDir, value => item.WorkingDir = value);
            Switch(Inspector, "Run as administrator", item.RunAsAdmin, value =>
            {
                item.RunAsAdmin = value;
                Changed();
            });
        }

        Section(Inspector, "Icon");
        var icons = Line(Inspector);
        Action(icons, "Choose…", () =>
        {
            var dialog = new OpenFileDialog { Filter = Pictures };
            if (dialog.ShowDialog(this) == true) TakeIcon(item, dialog.FileName);
        });
        Action(icons, "Reset", () =>
        {
            Library.Refresh(store, item);
            Changed();
        });

        Section(Inspector, "Position");
        var order = Line(Inspector);
        Action(order, "Move earlier", () => Move(item, -1));
        Action(order, "Move later", () => Move(item, 1));

        Inspector.Children.Add(new Separator { Margin = new Thickness(-8, 18, -8, 4) });
        Action(Line(Inspector), "Remove", () => Remove(item), "Danger");
    }

    void TakeIcon(Node item, string file)
    {
        Library.Refresh(store, item, file);
        Changed();
    }

    // ---- the settings page --------------------------------------------------------------------

    void Settings_Click(object sender, RoutedEventArgs e) => ShowSettings();

    StackPanel Card(string title)
    {
        Text(SettingsPanel, title.ToUpperInvariant(), "SectionLabel", new Thickness(2, 18, 0, 8));
        var panel = new StackPanel();
        var card = new Border { CornerRadius = new CornerRadius(12), Padding = new Thickness(18, 10, 18, 16), BorderThickness = new Thickness(1), Child = panel };
        card.SetResourceReference(Border.BackgroundProperty, "CardBrush");
        card.SetResourceReference(Border.BorderBrushProperty, "StrokeBrush");
        SettingsPanel.Children.Add(card);
        return panel;
    }

    void Share(Panel into, string label, int value, Action<int> set)
    {
        var line = new DockPanel { Margin = new Thickness(0, 8, 0, 0) };
        var shown = new TextBlock { Text = value + "%", MinWidth = 44, TextAlignment = TextAlignment.Right };
        DockPanel.SetDock(shown, Dock.Right);
        line.Children.Add(shown);
        line.Children.Add(new TextBlock { Text = label });
        into.Children.Add(line);
        var slider = new Slider { Minimum = 10, Maximum = 95, Value = value, SmallChange = 1, LargeChange = 5, IsSnapToTickEnabled = true, TickFrequency = 1 };
        System.Windows.Automation.AutomationProperties.SetName(slider, label);
        slider.ValueChanged += (_, e) =>
        {
            shown.Text = (int)e.NewValue + "%";
            set((int)e.NewValue);
            Changed();
        };
        into.Children.Add(slider);
    }

    // Filling a pane anew takes the keyboard's place in it away. It goes back to the control that stands
    // where the old one stood.
    void Refill(Panel pane, Action fill)
    {
        var at = Keyboard.FocusedElement is UIElement focused ? Stops(pane).IndexOf(focused) : -1;
        fill();
        if (at < 0) return;
        Dispatcher.BeginInvoke(System.Windows.Threading.DispatcherPriority.Loaded, () =>
        {
            var stops = Stops(pane);
            if (stops.Count > 0) stops[Math.Min(at, stops.Count - 1)].Focus();
        });
    }

    static List<UIElement> Stops(DependencyObject pane)
    {
        var found = new List<UIElement>();
        foreach (var child in LogicalTreeHelper.GetChildren(pane).OfType<DependencyObject>())
        {
            if (child is Control { Focusable: true, IsTabStop: true } stop) found.Add(stop);
            else found.AddRange(Stops(child));
        }
        return found;
    }

    void ShowInspector() => Refill(Inspector, FillInspector);
    void ShowSettings() => Refill(SettingsPanel, FillSettings);

    void FillSettings()
    {
        settingsShown = true;
        HideToast();
        FolderPage.Visibility = Visibility.Collapsed;
        InspectorPane.Visibility = Visibility.Collapsed;
        SettingsPage.Visibility = Visibility.Visible;
        SettingsPanel.Children.Clear();
        Text(SettingsPanel, "Settings", null, default).FontSize = 22;

        var size = Card("Size of the panel");
        Share(size, "Widest, as a share of the screen's width", config.Settings.MaxWidthPercent, n => config.Settings.MaxWidthPercent = n);
        Share(size, "Tallest, as a share of the screen's height", config.Settings.MaxHeightPercent, n => config.Settings.MaxHeightPercent = n);
        Caption(size, "For folders whose size is the screen share. Items that do not fit are reached by scrolling or on further pages.");

        var updates = Card("Updates");
        Switch(updates, "Check for a newer version when the editor starts", config.Settings.CheckForUpdates, value =>
        {
            config.Settings.CheckForUpdates = value;
            Changed();
        });
        var itself = Updates.CanUpdateItself;
        Caption(updates, itself
            ? "Asks github.com for the latest release. Update downloads that release's installer, checks it against the " +
              "checksum the release publishes and installs it over this copy. This window closes and opens again, and your " +
              "folders stay as they are. Nothing is installed until you choose Update."
            : "Asks github.com for the latest release. This copy was not put here by the installer, so for a newer " +
              "version it offers the release's page.");
        updateLine = Text(updates, updateStatus ?? (update != null ? Updates.Describe(update) : ""), null, new Thickness(0, 10, 0, 0));
        if (failedUpdate is { } failed)
            Text(updates, failed.Text + (failed.Log != null ? " The installer's log says why." : ""), "Muted", new Thickness(0, 6, 0, 0));
        var buttons = Line(updates);
        if (update is { Kind: Updates.Kind.Newer } found)
        {
            if (itself)
            {
                var go = Action(buttons, "Update to " + found.Version, () => _ = UpdateNow(), "Primary");
                go.IsEnabled = !updating;
                Action(buttons, "What's new", () => OpenPage(found.Page));
            }
            else Action(buttons, "Download " + found.Version, () => OpenPage(found.Page), "Primary");
        }
        if (failedUpdate?.Log is { } log) Action(buttons, "Open the log", () => OpenPage(log));
        Button? check = null;
        check = Action(buttons, "Check now", async () =>
        {
            check!.IsEnabled = false;
            check.Content = "Checking…";
            await CheckForUpdates(announce: false);
        });
        check.IsEnabled = !updating;

        var about = Card("About");
        Text(about, $"Taskbar Folders {Updates.Current}", null, new Thickness(0, 6, 0, 0));
        Caption(about, "Your folders on the taskbar open a panel of their contents, and folders can hold folders.");
        Action(Line(about), "Open the data folder", () =>
        {
            Directory.CreateDirectory(store.Directory);
            OpenPage(store.Directory);  // by the shell: a bare "explorer.exe" would be looked for here first
        });
    }
}
