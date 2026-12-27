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
using static TbfSettings.Words;

namespace TbfSettings;

public partial class MainWindow
{
    static string Pictures => T("Pictures and programs") + "|*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tif;*.ico;*.exe;*.lnk;*.dll;*.icl;*.cpl;*.ocx;*.scr|" + T("All files") + "|*.*";

    // ---- small parts ------------------------------------------------------------------------

    TextBlock Text(Panel into, string text, string? style = null, Thickness? margin = null)
    {
        text = T(text);
        var block = new TextBlock { Text = text, TextWrapping = TextWrapping.Wrap, Margin = margin ?? default };
        if (style != null) block.Style = (Style)FindResource(style);
        into.Children.Add(block);
        return block;
    }

    void Section(Panel into, string title) => Text(into, T(title).ToUpper(Words.Culture), "SectionLabel", new Thickness(0, 20, 0, 8));
    void Caption(Panel into, string text) => Text(into, text, "Muted", new Thickness(0, 6, 0, 0));

    TextBox Field(Panel into, string label, string value, Action<string> set, bool code = false)
    {
        label = T(label);
        Text(into, label, "Muted", new Thickness(0, 10, 0, 4));
        var box = new TextBox { Text = value };
        if (code) box.FlowDirection = FlowDirection.LeftToRight;  // paths and what programs are started with, in any language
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
        label = T(label);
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
            var label = T(labels[i]);
            var choice = new RadioButton
            {
                Content = new TextBlock { Text = label, TextWrapping = TextWrapping.Wrap, TextAlignment = TextAlignment.Center },
                IsChecked = i == taken, GroupName = name, Style = (Style)FindResource("Segment"),
            };
            System.Windows.Automation.AutomationProperties.SetName(choice, label);
            choice.Checked += (_, _) => choose(at);
            row.Children.Add(choice);
        }
        var frame = new Border { CornerRadius = new CornerRadius(8), Padding = new Thickness(2), Child = row, BorderThickness = new Thickness(1) };
        frame.SetResourceReference(Border.BackgroundProperty, "HoverBrush");
        frame.SetResourceReference(Border.BorderBrushProperty, "StrokeBrush");
        into.Children.Add(frame);
    }

    // One of many: a button that says which it is, with a menu of them all.
    void Choice(Panel into, string about, string[] labels, int taken, Action<int> choose)
    {
        var button = new Button { HorizontalAlignment = HorizontalAlignment.Left, MinWidth = 220, HorizontalContentAlignment = HorizontalAlignment.Stretch, Margin = new Thickness(0, 6, 0, 0) };
        var arrow = new TextBlock { Text = "\uE70D", Style = (Style)FindResource("Glyph"), FontSize = 10, Margin = new Thickness(12, 0, 0, 0) };
        DockPanel.SetDock(arrow, Dock.Right);
        var face = new DockPanel();
        face.Children.Add(arrow);
        face.Children.Add(new TextBlock { Text = labels[taken] });
        button.Content = face;
        System.Windows.Automation.AutomationProperties.SetName(button, $"{T(about)}: {labels[taken]}");
        button.Click += (_, _) =>
        {
            var menu = MenuUnder(button);
            menu.MaxHeight = 420;
            for (var i = 0; i < labels.Length; i++)
            {
                var at = i;
                var item = new MenuItem { Header = labels[i], IsChecked = i == taken };
                item.Click += (_, _) =>
                {
                    if (at != taken) choose(at);
                };
                menu.Items.Add(item);
            }
            menu.IsOpen = true;
        };
        into.Children.Add(button);
    }

    // A number with a button either side, and if it is `typed` one that can be written too.
    void Stepper(Panel into, string label, int value, int least, int most, Func<int, string> say, Action<int> set, bool typed = false)
    {
        label = T(label);
        var line = new DockPanel { Margin = new Thickness(0, 8, 0, 0) };
        var controls = new StackPanel { Orientation = Orientation.Horizontal };
        DockPanel.SetDock(controls, Dock.Right);
        var shown = new TextBlock { Text = say(value), MinWidth = 72, TextAlignment = TextAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
        var written = new TextBox { Text = say(value), Width = 56, Margin = new Thickness(8, 0, 8, 0), TextAlignment = TextAlignment.Center, MaxLength = 4 };
        System.Windows.Automation.AutomationProperties.SetName(written, label);
        written.TextChanged += (_, _) =>
        {
            // What is not a number yet, or too large a one, changes nothing until it is.
            if (!int.TryParse(written.Text, out var next) || next < least || next > most || next == value) return;
            value = next;
            set(value);
            Changed();
        };
        written.LostKeyboardFocus += (_, _) => written.Text = say(int.TryParse(written.Text, out var wanted) ? Math.Clamp(wanted, least, most) : value);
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
                shown.Text = written.Text = say(value);
                set(value);
                Changed();
            };
            return button;
        }
        controls.Children.Add(Step("\uE738", -1, T("{0}: fewer", label)));
        controls.Children.Add(typed ? written : shown);
        controls.Children.Add(Step("\uE710", 1, T("{0}: more", label)));
        line.Children.Add(controls);
        line.Children.Add(new TextBlock { Text = label, VerticalAlignment = VerticalAlignment.Center });
        into.Children.Add(line);
    }

    Button Action(Panel into, string label, Action click, string? style = null)
    {
        var button = new Button { Content = T(label), Margin = new Thickness(0, 8, 8, 0) };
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
        Head(folder, "Folder");
        if (folder != current) Action(Line(Inspector), "Open", () => OpenFolder(folder), "Primary");
        if (folder != current) Field(Inspector, "Name", folder.Name, value => folder.Name = value);

        ShowPictureChoice(folder);
        ShowSource(folder);

        if (root)
        {
            Section(Inspector, "When it doesn't all fit");
            Segments(Inspector, "view", new[] { "Scroll", "Swipe pages" }, folder.View == "pages" ? 1 : 0, chosen =>
            {
                folder.View = chosen == 1 ? "pages" : null;
                Changed();
                ShowInspector();
            });
        }
        ShowSize(folder);
        ShowFill(folder);

        if (!folder.IsLive)
        {
            Section(Inspector, "Opening everything in it");
            Switch(Inspector, "Ask first", folder.OpenAllUnasked != true, value =>
            {
                folder.OpenAllUnasked = value ? null : true;
                Changed();
            });
            Caption(Inspector, "In the panel, a middle click on a folder, Ctrl+Enter or its right-click menu starts everything in it at once.");

            Section(Inspector, "Bar for open programs");
            Segments(Inspector, "marks", new[] { "Anything inside", "Only what is directly in it" }, folder.MarkDirect == true ? 1 : 0, chosen =>
            {
                folder.MarkDirect = chosen == 1 ? true : null;
                Changed();
            });
            Caption(Inspector, config.Settings.MarkFolders ? "What has to be open for this folder to have the bar under it: any program in it or in the folders inside, however deep, or only one that is directly in it."
                : "The bars are switched off for all folders, under Settings › Open programs.");
        }

        Inspector.Children.Add(new Separator { Margin = new Thickness(-8, 18, -8, 4) });
        Action(Line(Inspector), "Remove folder", () => Remove(folder), "Danger");
    }

    // The folder that decides something for this one: itself, or the nearest it is in for which that has been chosen.
    Node Decides(Node folder, Func<Node, string?> chosen)
    {
        var path = PathTo(folder);
        return path.LastOrDefault(one => chosen(one) != null) ?? path[0];
    }

    // How large the panel gets.
    void ShowSize(Node folder)
    {
        Section(Inspector, "Size of the panel");
        var inside = !IsRoot(folder);
        var from = Decides(folder, one => one.Sizing);
        var grid = from.Sizing == "grid";
        var labels = new List<string> { "Screen share", "Rows × columns" };
        if (inside) labels.Insert(0, "Same as parent");
        Segments(Inspector, "sizing", labels.ToArray(), inside && folder.Sizing == null ? 0 : labels.Count - (grid ? 1 : 2), chosen =>
        {
            var asked = labels.Count - 1 - chosen;  // 0: rows and columns, 1: the screen's share, 2: as the folder it is in
            if (asked == 0)
            {
                folder.MaxColumns ??= grid ? from.MaxColumns : null;
                folder.MaxRows ??= grid ? from.MaxRows : null;
                folder.MaxColumns ??= 4;
                folder.MaxRows ??= 3;
            }
            folder.Sizing = asked == 0 ? "grid" : asked == 1 && inside ? "screen" : null;
            folder.Columns = 0;
            Changed();
            ShowInspector();
        });
        int columns = from.MaxColumns ?? 4, rows = from.MaxRows ?? 3;
        if (inside && folder.Sizing == null)
        {
            Caption(Inspector, !grid ? T("As “{0}”: up to {1}% of the screen's width and {2}% of its height.", from.Name, config.Settings.MaxWidthPercent, config.Settings.MaxHeightPercent)
                : from.ExactSize == true ? T("As “{0}”: always {1} × {2} (rows × columns).", from.Name, rows, columns)
                : T("As “{0}”: at most {1} × {2} (rows × columns).", from.Name, rows, columns));
        }
        else
        {
            if (grid)
            {
                Stepper(Inspector, "Rows", rows, 1, 100, n => n.ToString(), n => folder.MaxRows = n);
                Stepper(Inspector, "Columns", columns, 1, 100, n => n.ToString(), n => folder.MaxColumns = n);
                Switch(Inspector, "Always exactly this size", folder.ExactSize == true, value =>
                {
                    folder.ExactSize = value ? true : null;
                    Changed();
                    ShowInspector();
                });
                Caption(Inspector, folder.ExactSize == true ? "Every page has this many places, as far as the screen has room. Those without an item stay empty."
                    : "The most it shows at once. With less in it the panel is smaller.");
            }
            else
            {
                Caption(Inspector, T("Up to {0}% of the screen's width and {1}% of its height (see Settings).", config.Settings.MaxWidthPercent, config.Settings.MaxHeightPercent));
            }
            Caption(Inspector, "The folders inside it have the same size, unless you choose another one for them.");
        }
        // Nothing asks for such a number any more, but one that was given counts until it is taken back.
        if (!grid && folder.Columns > 0)
            Stepper(Inspector, "Columns", folder.Columns, 0, 64, n => n == 0 ? T("Automatic") : n.ToString(), n => folder.Columns = n);
    }

    // In which order its places are filled.
    void ShowFill(Node folder)
    {
        Section(Inspector, "Filling order");
        var inside = !IsRoot(folder);
        var from = Decides(folder, one => one.Fill);
        var (which, turns) = Fills.Read(from.Fill, FlowDirection == FlowDirection.RightToLeft);
        void Choose(string? fill)
        {
            folder.Fill = fill;
            Changed();
            ShowInspector();
        }
        // The usual one is left out at the top: it goes with the language, and the folders inside have it from there.
        void Take(int one, bool turning) => Choose(!inside && !turning && one == Fills.Read(null, FlowDirection == FlowDirection.RightToLeft).Which ? null : Fills.Written(one, turning));
        if (inside)
        {
            Segments(Inspector, "fillFrom", new[] { "Same as parent", "Its own" }, folder.Fill == null ? 0 : 1, chosen => Choose(chosen == 0 ? null : Fills.Written(which, turns)));
            Inspector.Children.Add(new Border { Height = 8 });
        }
        var tiles = new UniformGrid { Columns = 4, Margin = new Thickness(-3, 0, -3, 0) };
        for (var i = 0; i < Fills.All.Length; i++)
        {
            var one = i;
            var name = T(Fills.All[i].Name);
            var tile = new RadioButton { Content = Fills.Draw(i, turns), GroupName = "fill", Style = (Style)FindResource("Choice"), IsChecked = i == which, ToolTip = name };
            System.Windows.Automation.AutomationProperties.SetName(tile, name);
            tile.Click += (_, _) => Take(one, turns);
            tiles.Children.Add(tile);
        }
        Inspector.Children.Add(tiles);
        Switch(Inspector, "Back and forth", turns, value => Take(which, value));
        var said = T(Fills.All[which].Name) + ".";
        if (turns) said += " " + T("Every other line runs the other way.");
        if (inside && folder.Fill == null) said = T("As “{0}”:", from.Name) + " " + said;
        if (Fills.Rises(which) && RootOf(folder).View != "pages") said += " " + T("If it scrolls, it opens at the bottom.");
        Caption(Inspector, said);
    }

    // Whether it holds what is put in it, or shows a directory.
    void ShowSource(Node folder)
    {
        Section(Inspector, "What is in it");
        Segments(Inspector, "source", new[] { "What you add", "A directory, live" }, folder.IsLive ? 1 : 0, chosen =>
        {
            // What was added is kept in the file, for the way back.
            folder.Live = chosen == 1 ? "shell:Downloads" : null;
            Resource(folder);
        });
        if (!folder.IsLive) return;
        var shown = Text(Inspector, ShownPath(folder.Live!), null, new Thickness(0, 10, 0, 0));
        shown.TextWrapping = TextWrapping.Wrap;
        shown.FlowDirection = folder.Live!.StartsWith("shell:") ? FlowDirection : FlowDirection.LeftToRight;
        var line = Line(Inspector);
        void Offer(string label, string live) => Action(line, label, () =>
        {
            folder.Live = live;
            Resource(folder);
        });
        if (folder.Live != "shell:Downloads") Offer("Downloads", "shell:Downloads");
        if (folder.Live != "shell:Screenshots") Offer("Screenshots", "shell:Screenshots");
        Action(line, "Choose…", () =>
        {
            var dialog = new OpenFolderDialog();
            if (dialog.ShowDialog(this) != true) return;
            folder.Live = dialog.FolderName;
            Resource(folder);
        });
        Section(Inspector, "How many files it shows");
        Stepper(Inspector, "Files at most", folder.LiveCount ?? 23, 1, 200, n => n.ToString(), n => folder.LiveCount = n, typed: true);
        Caption(Inspector, "When there are more, the last icon says how many, and opens the whole directory in your file manager.");
        Action(Line(Inspector), "Which file manager…", () =>
        {
            ShowSettings();
            Dispatcher.BeginInvoke(() => managerCard?.BringIntoView(), System.Windows.Threading.DispatcherPriority.Background);
        });
        Section(Inspector, "Which come first");
        Segments(Inspector, "order", new[] { "Newest first", "By name" }, folder.LiveOrder == "name" ? 1 : 0, chosen =>
        {
            folder.LiveOrder = chosen == 1 ? "name" : null;
            Changed();
        });
        Caption(Inspector, "Read each time it opens. A click opens a file, and a file can be dragged from the panel into a mail or another program.");
    }

    // The folder shows something else now.
    void Resource(Node folder)
    {
        folder.Image = FolderArt.Draw(store, folder, 64);
        Changed();
        if (folder == current) OpenFolder(folder);
        else ShowInspector();
    }

    // What the folder looks like, on the taskbar and inside another folder.
    void ShowPictureChoice(Node folder)
    {
        Section(Inspector, "Icon");
        var choices = new (string? Style, string Label)[]
        {
            (null, folder.IsLive ? "The directory's" : "Its apps"),
            (FolderArt.Plain, "Plain folder"),
            (FolderArt.Initials, "Initials"),
            (FolderArt.Own, "Your picture"),
        };
        Pictured(Inspector, "Icon", 2, choices.Select(choice => new Offer(choice.Label,
            choice.Style == FolderArt.Own && string.IsNullOrEmpty(folder.Picture) ? null : image => Show(image, folder, choice.Style, null),
            (folder.IconStyle ?? "") == (choice.Style ?? "") || (choice.Style == null && folder.IconStyle == FolderArt.FromApps), () =>
            {
                if (choice.Style == FolderArt.Own && string.IsNullOrEmpty(folder.Picture) && !ChoosePicture(folder)) ShowInspector();
                else Restyle(folder, choice.Style);
            })));
        if (folder.IconStyle == FolderArt.Own)
            Action(Line(Inspector), "Choose another picture…", () =>
            {
                if (ChoosePicture(folder)) Restyle(folder, FolderArt.Own);
            });
        ShowOverlayChoice(folder);
    }

    // What a folder's picture may have on it.
    static readonly (string Kind, string Label)[] Overlays =
    {
        (FolderArt.Nothing, "None"), (FolderArt.FolderSign, "Folder"), (FolderArt.ArrowSign, "Arrow"),
        (FolderArt.GridSign, "Grid"), (FolderArt.Frame, "Frame"), (FolderArt.Plate, "Tile"),
    };

    void ShowOverlayChoice(Node folder)
    {
        Section(Inspector, "Overlay");
        ShowOverlays(Inspector, "Overlay", 4, folder, folder.OwnOverlay, orDefault: true, look =>
        {
            folder.OwnOverlay = look;
            Restyle(folder, folder.IconStyle);
        });
        Caption(Inspector, "So that it is not taken for an app. The default for all folders is under Settings › Folder icons.");
    }

    // The same for all folders that have none of their own, shown on the first of them.
    void ShowUsualOverlay()
    {
        var card = Card("Folder icons");
        var example = config.Folders.FirstOrDefault(folder => folder.Overlay == null) ?? config.Folders.FirstOrDefault() ??
                      new Node { Kind = "folder", Name = "Apps", Items = new(), IconStyle = FolderArt.Initials };
        Text(card, "Overlay", null, new Thickness(0, 8, 0, 8));
        ShowOverlays(card, "UsualOverlay", 6, example, config.Settings.UsualOverlay, orDefault: false, look =>
        {
            store.UsualOverlay = config.Settings.UsualOverlay = look!;
            foreach (var folder in config.Folders) Library.Show(store, folder);
            Changed();
            ShowSettings();
        });
        Caption(card, "So that folders are not taken for apps, on the taskbar and inside other folders. A folder can have another one, or none: select it, and see under its icon.");
    }

    // Each on the picture of this folder, and what can be chosen about the one taken. `now` is null for the default, which only
    // folders can have. Colour and width go along to the next one looked at.
    void ShowOverlays(Panel into, string group, int columns, Node folder, OverlayLook? now, bool orDefault, Action<OverlayLook?> choose)
    {
        var offers = Overlays.Select(one =>
        {
            var look = new OverlayLook(one.Kind, now?.Color, now?.Width);
            return new Offer(one.Label, image => Show(image, folder, folder.IconStyle, look), now?.Kind == one.Kind, () => choose(look));
        });
        if (orDefault) offers = offers.Prepend(new Offer("Default", image => Show(image, folder, folder.IconStyle, store.UsualOverlay), now == null, () => choose(null)));
        Pictured(into, group, columns, offers);
        if (now == null) return;
        if (FolderArt.Widths(now.Kind) is { } widths)
            Stepper(into, "Stroke width", Math.Clamp(now.Width ?? widths.Usual, widths.Least, widths.Most), widths.Least, widths.Most, n => n.ToString(),
                n => choose(now with { Width = n }));
        if (FolderArt.HasColor(now.Kind)) ColorChoice(into, group + "Color", now, color => choose(now with { Color = color }));
    }

    static readonly (string Color, string Name)[] Palette =
    {
        ("#3B82F6", "Blue"), ("#14B8A6", "Teal"), ("#10B981", "Green"), ("#F59E0B", "Orange"), ("#EF4444", "Red"), ("#EC4899", "Pink"),
        ("#8B5CF6", "Purple"), ("#F4F5F7", "White"), ("#1B1D22", "Black"),
    };

    // The one it comes in, Windows' accent colour, some others, and any there is.
    void ColorChoice(Panel into, string group, OverlayLook now, Action<string?> choose)
    {
        Text(into, "Colour", null, new Thickness(0, 14, 0, 6));
        var line = new WrapPanel { Margin = new Thickness(-3, 0, -3, 0) };
        into.Children.Add(line);
        var usual = FolderArt.Written(FolderArt.ColorOf(now with { Color = null }));
        var offers = new List<(string? Color, string Shown, string Name)> { (null, usual, T("The usual colour")) };
        if (Theme.WindowsAccent is { } accent) offers.Add((FolderArt.Written(accent), FolderArt.Written(accent), T("Windows' accent colour")));
        offers.AddRange(Palette.Select(one => ((string?)one.Color, one.Color, T(one.Name))));
        if (now.Color is { } own && !offers.Any(offer => string.Equals(offer.Color, own, StringComparison.OrdinalIgnoreCase)))
            offers.Add((own, FolderArt.Written(FolderArt.ColorOf(now)), own));
        var taken = offers.FindIndex(offer => string.Equals(offer.Color, now.Color, StringComparison.OrdinalIgnoreCase));
        RadioButton Add(string? shown, string name, bool isTaken, Action chosen)
        {
            var swatch = new RadioButton { GroupName = group, Style = (Style)FindResource("Swatch"), IsChecked = isTaken, ToolTip = name };
            if (shown != null) swatch.Background = new SolidColorBrush((Color)ColorConverter.ConvertFromString(shown));
            System.Windows.Automation.AutomationProperties.SetName(swatch, name);
            swatch.Click += (_, _) => chosen();
            line.Children.Add(swatch);
            return swatch;
        }
        for (var i = 0; i < offers.Count; i++)
        {
            var offer = offers[i];
            Add(offer.Shown, offer.Name, i == taken, () => choose(offer.Color));
        }
        // Any other, which is among them once it is chosen.
        var other = Add(null, T("Another colour…"), false, () =>
        {
            if (ColorDialog.Ask(this, FolderArt.ColorOf(now)) is { } color) choose(FolderArt.Written(color));
            else choose(now.Color);  // the mark goes back to where it was
        });
        other.Content = new TextBlock { Text = "\uE710", Style = (Style)FindResource("Glyph"), FontSize = 11 };
    }

    // A folder's picture in one of these ways. Its initials follow the name as that is typed.
    void Show(Image image, Node folder, string? style, OverlayLook? overlay)
    {
        if (style == FolderArt.Initials) image.SetBinding(Image.SourceProperty, FolderArt.InitialsOf(folder, 72, overlay));
        else image.Source = FolderArt.Draw(store, folder, 72, style, overlay);
    }

    // One of a few that are shown as pictures; without `Fill`, it is still to be chosen.
    sealed record Offer(string Label, Action<Image>? Fill, bool Taken, Action Choose);

    void Pictured(Panel into, string group, int columns, IEnumerable<Offer> offers)
    {
        var grid = new UniformGrid { Columns = columns, Margin = new Thickness(-3, 0, -3, 0) };
        foreach (var offer in offers)
        {
            var content = new StackPanel();
            if (offer.Fill == null)
            {
                var plus = new TextBlock { Text = "\uEB9F", FontSize = 26, Style = (Style)FindResource("Glyph"), Height = 36, HorizontalAlignment = HorizontalAlignment.Center };
                plus.SetResourceReference(TextBlock.ForegroundProperty, "MutedBrush");
                content.Children.Add(plus);
            }
            else
            {
                var picture = new Image { Width = 36, Height = 36 };
                offer.Fill(picture);
                content.Children.Add(picture);
            }
            content.Children.Add(new TextBlock { Text = T(offer.Label), FontSize = 12, Margin = new Thickness(0, 6, 0, 0), HorizontalAlignment = HorizontalAlignment.Center });
            var choice = new RadioButton { Content = content, GroupName = group, Style = (Style)FindResource("Choice"), IsChecked = offer.Taken };
            System.Windows.Automation.AutomationProperties.SetName(choice, T(offer.Label));
            choice.Click += (_, _) => offer.Choose();
            grid.Children.Add(choice);
        }
        into.Children.Add(grid);
    }

    void Restyle(Node folder, string? style)
    {
        folder.IconStyle = style;
        folder.Image = FolderArt.Draw(store, folder, 64);
        Changed();
        ShowInspector();
    }

    // A file to take a picture from and, where it is a program or library with several icons, which of them. Null if the
    // user thinks better of it, or there is none.
    (string File, int? Icon)? AskForPicture()
    {
        var dialog = new OpenFileDialog { Filter = Pictures };
        if (dialog.ShowDialog(this) != true) return null;
        var file = dialog.FileName;
        switch (ShellInterop.IconsIn(file))
        {
            case null: return (file, null);
            // A program without one has the picture Windows gives it; a library's would be that of any library.
            case 0 when Path.GetExtension(file).Equals(".exe", StringComparison.OrdinalIgnoreCase): return (file, null);
            case 0:
                NoPicture(file);
                return null;
            case 1: return (file, 0);
            case { } count:
                var picker = new IconPicker(file, count) { Owner = this };
                return picker.ShowDialog() == true ? (file, picker.Chosen) : null;
        }
    }

    void NoPicture(string file) => ShowToast(T("No picture could be read from {0}", Path.GetFileName(file)));

    bool ChoosePicture(Node folder) => AskForPicture() is { } from && TakePicture(folder, from.File, from.Icon);

    bool TakePicture(Node folder, string file, int? icon = null)
    {
        if (FolderArt.Choose(store, folder, file, icon)) return true;
        NoPicture(file);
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
            new Binding(nameof(Node.Problem)) { Source = item, StringFormat = T("Target {0}."), TargetNullValue = "" });
        Inspector.Children.Add(problem);

        Field(Inspector, "Name", item.Name, value => item.Name = value);
        Field(Inspector, web ? "Address" : "Target", item.Target, value =>
        {
            item.Target = value;
            item.Problem = Library.ProblemWith(item);
        }, true);
        if (!web)
        {
            Field(Inspector, "Arguments", item.Args, value => item.Args = value, true);
            if (!app) Field(Inspector, "Start in (empty: beside the program)", item.WorkingDir, value => item.WorkingDir = value, true);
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
            if (AskForPicture() is { } from) TakeIcon(item, from.File, from.Icon);
        });
        Action(icons, "Reset", () =>
        {
            Library.Refresh(store, item);
            Changed();
        });

        if (!web && !app && Directory.Exists(Environment.ExpandEnvironmentVariables(item.Target)))
        {
            Section(Inspector, "Directory");
            Action(Line(Inspector), "Show what is in it here", () =>
            {
                item.Kind = "folder";
                item.Live = item.Target;
                item.Items = new();
                item.Target = "";
                item.Icon = "";
                item.Problem = null;
                Library.Show(store, item);
                Changed();
                OpenFolder(item);
            });
            Caption(Inspector, "Then it opens in the panel, with its newest files first. Now it opens in your file manager.");
        }

        Section(Inspector, "Position");
        var order = Line(Inspector);
        Action(order, "Move earlier", () => Move(item, -1));
        Action(order, "Move later", () => Move(item, 1));

        Inspector.Children.Add(new Separator { Margin = new Thickness(-8, 18, -8, 4) });
        Action(Line(Inspector), "Remove", () => Remove(item), "Danger");
    }

    void TakeIcon(Node item, string file, int? icon = null)
    {
        if (Library.Refresh(store, item, file, icon)) Changed();
        else NoPicture(file);
    }

    // ---- the settings page --------------------------------------------------------------------

    void Settings_Click(object sender, RoutedEventArgs e) => ShowSettings();

    StackPanel Card(string title)
    {
        Text(SettingsPanel, T(title).ToUpper(Words.Culture), "SectionLabel", new Thickness(2, 18, 0, 8));
        var panel = new StackPanel();
        var card = new Border { CornerRadius = new CornerRadius(12), Padding = new Thickness(18, 10, 18, 16), BorderThickness = new Thickness(1), Child = panel };
        card.SetResourceReference(Border.BackgroundProperty, "CardBrush");
        card.SetResourceReference(Border.BorderBrushProperty, "StrokeBrush");
        SettingsPanel.Children.Add(card);
        return panel;
    }

    void Share(Panel into, string label, int value, Action<int> set)
    {
        label = T(label);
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

    static List<FileManager>? managers;  // those found on this computer
    FrameworkElement? managerCard;

    // What directories open in.
    void ShowFileManager()
    {
        var card = Card("File manager");
        managerCard = card;
        if (managers == null)
        {
            managers = [];
            var looking = new Thread(() =>
            {
                var found = FileManagers.Installed();
                Dispatcher.BeginInvoke(() =>
                {
                    managers = found;
                    if (settingsShown && found.Count > 0) ShowSettings();
                });
            }) { IsBackground = true };
            looking.SetApartmentState(ApartmentState.STA);  // for the Start menu's shortcuts
            looking.Start();
        }
        var chosen = config.Settings.FileManager;
        var offers = new List<FileManager?> { null, FileManagers.Explorer };
        offers.AddRange(managers);
        var at = chosen == null ? 0 : offers.FindIndex(offer => chosen.Program.Equals(offer?.Program, StringComparison.OrdinalIgnoreCase));
        if (at < 0)
        {
            at = offers.Count;
            offers.Add(chosen);
        }
        var labels = offers.Select(offer => offer == null ? T("As Windows opens them") : offer.Name ?? T("File Explorer")).Append(T("Another program…")).ToArray();
        Choice(card, "Directories open in", labels, at, taken =>
        {
            var next = taken < offers.Count ? offers[taken] : null;
            if (taken == offers.Count)
            {
                var dialog = new OpenFileDialog { Filter = T("Programs") + "|*.exe" };
                if (dialog.ShowDialog(this) != true) return;
                next = FileManagers.For(dialog.FileName);
            }
            config.Settings.FileManager = next;
            Changed();
            Dispatcher.BeginInvoke(ShowSettings);
        });
        Caption(card, "For directories in your folders, the last icon of a live folder, and Open file location.");
        if (RustyDock.Found) Caption(card, "From the Dock of RustyFiles they open in RustyFiles.");
        if (chosen == null) return;
        if (!File.Exists(Environment.ExpandEnvironmentVariables(chosen.Program)))
            Caption(card, T("{0} is not there any more. Until you choose another, directories open as Windows opens them.", chosen.Name ?? T("File Explorer")));
        if (FileManagers.IsKnown(chosen)) return;
        Field(card, "What it is started with for a directory", chosen.Open ?? "", value => chosen.Open = value.Trim() is { Length: > 0 } some ? some : null, true);
        Field(card, "And to show a file in its directory", chosen.Show ?? "", value => chosen.Show = value.Trim() is { Length: > 0 } some ? some : null, true);
        Caption(card, "%1 stands for the path; the program's documentation says what else it takes. Without the second, the file's directory opens.");
    }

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

        ShowUsualOverlay();

        var marks = Card("Open programs");
        Switch(marks, "Show a bar under folders with an open program inside", config.Settings.MarkFolders, value =>
        {
            config.Settings.MarkFolders = value;
            Changed();
        });
        Caption(marks, "As Windows does under open programs: on the folder it is in, on the ones around that, and on the folder's button on the taskbar.");

        ShowFileManager();

        if (RustyDock.Found)
        {
            var dock = Card("RustyFiles Dock");
            Switch(dock, "Keep my folders on the Dock", config.Settings.RustyFilesDock, value =>
            {
                config.Settings.RustyFilesDock = value;
                Changed();
            });
            Caption(dock, "The Dock shows what is on Windows' taskbar until you change something on it. From then on it has a list of its own, and your folders are kept in that. One that you take off the Dock stays off.");
        }

        var language = Card("Language");
        var codes = new string?[] { null }.Concat(Words.All.Select(known => known.Code)).ToArray();
        Choice(language, "Language", Words.All.Select(known => known.Name).Prepend(T("As Windows")).ToArray(),
            Math.Max(0, Array.IndexOf(codes, string.IsNullOrEmpty(config.Settings.Language) ? null : config.Settings.Language)), chosen =>
            {
                config.Settings.Language = codes[chosen];
                Changed();
                Dispatcher.BeginInvoke(SpeakAnew);
            });
        Action(Line(language), "How to add or correct a language", () => OpenPage($"https://github.com/{Updates.Repository}/blob/main/languages/README.md"));

        var updates = Card("Updates");
        Switch(updates, "Check for a newer version when the editor starts", config.Settings.CheckForUpdates, value =>
        {
            config.Settings.CheckForUpdates = value;
            Changed();
        });
        var itself = Updates.CanUpdateItself;
        Caption(updates, itself
            ? "Asks github.com for the latest release. Update downloads that release's installer, checks it against the checksum the release publishes and installs it over this copy. This window closes and opens again, and your folders stay as they are. Nothing is installed until you choose Update."
            : "Asks github.com for the latest release. This copy was not put here by the installer, so for a newer version it offers the release's page.");
        updateLine = Text(updates, updateStatus ?? (update != null ? Updates.Describe(update) : ""), null, new Thickness(0, 10, 0, 0));
        if (failedUpdate is { } failed)
            Text(updates, failed.Text + (failed.Log != null ? " " + T("The installer's log says why.") : ""), "Muted", new Thickness(0, 6, 0, 0));
        var buttons = Line(updates);
        if (update is { Kind: Updates.Kind.Newer } found)
        {
            if (itself)
            {
                var go = Action(buttons, T("Update to {0}", found.Version), () => _ = UpdateNow(), "Primary");
                go.IsEnabled = !updating;
                Action(buttons, "What's new", () => OpenPage(found.Page));
            }
            else Action(buttons, T("Download {0}", found.Version), () => OpenPage(found.Page), "Primary");
        }
        if (failedUpdate?.Log is { } log) Action(buttons, "Open the log", () => OpenPage(log));
        Button? check = null;
        check = Action(buttons, "Check now", async () =>
        {
            check!.IsEnabled = false;
            check.Content = T("Checking…");
            await CheckForUpdates(announce: false);
        });
        check.IsEnabled = !updating;

        var help = Card("Help with a problem");
        Switch(help, "Keep a detailed log", Logbook.On, value =>
        {
            try { Logbook.On = value; }
            catch (Exception e) when (Files.IsTrouble(e)) { ShowToast(e.Message); }
            Logbook.ReportSoon(store, config);
            Dispatcher.BeginInvoke(ShowSettings);
        });
        Caption(help, T("For when something does not work and you are asked for a log. Switch this on, do what does not work once more, and send the file {0}. It says what the app does and when, with the names and places of your folders and of what is in them, which Windows this is, which antivirus programs it has and what else is loaded in Windows Explorer. It stays on this PC until you send it to somebody.",
            Path.GetFileName(Logbook.FilePath)));
        if (Logbook.On || Logbook.Any)
        {
            var logs = Line(help);
            Action(logs, "Show the file", () =>
            {
                if (File.Exists(Logbook.FilePath)) ShellInterop.ShowInExplorer(Logbook.FilePath);
                else ShowToast("There is nothing in it yet.");
            }, Logbook.On ? "Primary" : null);
            Action(logs, "Delete it", () =>
            {
                try { Logbook.Delete(); }
                catch (Exception e) when (Files.IsTrouble(e)) { ShowToast(e.Message); }
                ShowSettings();
            });
        }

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
