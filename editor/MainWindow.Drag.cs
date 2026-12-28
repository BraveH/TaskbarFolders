// Dragging: items within a folder and into others, and apps, files, folders, web addresses and
// pictures dragged in from elsewhere.
using System.IO;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Media;
using static TbfSettings.Words;

namespace TbfSettings;

public partial class MainWindow
{
    const string Moving = "TaskbarFolders.Node";
    static readonly string[] PictureFiles = { ".ico", ".png", ".jpg", ".jpeg", ".bmp", ".gif", ".tif", ".tiff" };

    Point pressedAt;
    Node? pressed;  // from the press on it until the button is let go: what a drag would take along
    Node? marked;

    static T? Up<T>(object? from) where T : DependencyObject
    {
        var element = from as DependencyObject;
        while (element != null && element is not T)
            element = element is Visual ? VisualTreeHelper.GetParent(element) : LogicalTreeHelper.GetParent(element);
        return element as T;
    }

    static Node? NodeAt(object? source) =>
        (Up<ListBoxItem>(source)?.DataContext ?? Up<TreeViewItem>(source)?.DataContext) as Node;

    void Mark(Node? node, string? how)
    {
        if (marked != null && marked != node) marked.DropMark = null;
        marked = node;
        if (node != null) node.DropMark = how;
    }

    void ClearMarks()
    {
        Mark(null, null);
        DropRing.Visibility = Visibility.Collapsed;
    }

    void Any_DragLeave(object sender, DragEventArgs e) => ClearMarks();

    // ---- starting a drag ------------------------------------------------------------------

    void Items_MouseDown(object sender, MouseButtonEventArgs e)
    {
        pressedAt = e.GetPosition(this);
        pressed = null;
        if (Up<ScrollBar>(e.OriginalSource) != null) return;
        pressed = NodeAt(e.OriginalSource);
        if (pressed == null) Items.SelectedItem = null;  // a click beside the tiles: the folder's own pane
    }

    void Tree_MouseDown(object sender, MouseButtonEventArgs e)
    {
        pressedAt = e.GetPosition(this);
        pressed = Up<ToggleButton>(e.OriginalSource) != null ? null : NodeAt(e.OriginalSource);
    }

    // A press ends with the button, wherever that is let go, and with this window being the one in use. A file dialog closes at the
    // second press of a double click: the button is still down when the pointer is over this window again, and what had
    // been pressed here before would be dragged off to wherever that is.
    protected override void OnPreviewMouseLeftButtonUp(MouseButtonEventArgs e)
    {
        pressed = null;
        base.OnPreviewMouseLeftButtonUp(e);
    }

    protected override void OnDeactivated(EventArgs e)
    {
        pressed = null;
        base.OnDeactivated(e);
    }

    void Items_MouseMove(object sender, MouseEventArgs e) => StartDrag(Items, e);
    void Tree_MouseMove(object sender, MouseEventArgs e) => StartDrag(Tree, e);

    void StartDrag(DependencyObject source, MouseEventArgs e)
    {
        if (e.LeftButton != MouseButtonState.Pressed || pressed == null) return;
        var moved = e.GetPosition(this) - pressedAt;
        if (Math.Abs(moved.X) < SystemParameters.MinimumHorizontalDragDistance &&
            Math.Abs(moved.Y) < SystemParameters.MinimumVerticalDragDistance)
            return;
        var dragged = pressed;
        pressed = null;
        DragDrop.DoDragDrop(source, new DataObject(Moving, dragged), DragDropEffects.Move);
        ClearMarks();
    }

    // ---- over the folder shown ------------------------------------------------------------

    static bool Pictures_Only(IReadOnlyList<Incoming.Thing> things) =>
        things.Count == 1 && PictureFiles.Contains(Path.GetExtension(things[0].Target).ToLowerInvariant()) && File.Exists(things[0].Target);

    // What a drop on this spot would do: the tile under it, and "into", "before" or "after".
    (Node? tile, string? how) Spot(DragEventArgs e, Node? dragged)
    {
        var item = Up<ListBoxItem>(e.OriginalSource);
        if (item?.DataContext is not Node tile || tile == dragged) return (null, null);
        var x = e.GetPosition(item).X / Math.Max(1, item.ActualWidth);
        var inMiddle = x is > 0.25 and < 0.75;
        if (inMiddle && dragged != null && tile.TakesItems && !dragged.Descendants().Contains(tile)) return (tile, "into");
        // From outside: into a folder, or a single picture onto anything, which becomes its icon.
        if (inMiddle && dragged == null && (tile.TakesItems || Pictures_Only(Incoming.Read(e.Data)))) return (tile, "into");
        return (tile, x < 0.5 ? "before" : "after");
    }

    void Items_DragOver(object sender, DragEventArgs e)
    {
        e.Handled = true;
        var dragged = e.Data.GetData(Moving) as Node;
        if (dragged == null && !Incoming.Offers(e.Data))
        {
            e.Effects = DragDropEffects.None;
            return;
        }
        var (tile, how) = Spot(e, dragged);
        Mark(tile, how);
        e.Effects = dragged != null ? DragDropEffects.Move : DragDropEffects.Copy;
        // Shell sources sometimes allow only a link.
        if (dragged == null && (e.AllowedEffects & e.Effects) == 0) e.Effects = e.AllowedEffects & DragDropEffects.Link;
        DropRing.Visibility = dragged == null && how != "into" ? Visibility.Visible : Visibility.Collapsed;
    }

    void Items_Drop(object sender, DragEventArgs e)
    {
        e.Handled = true;
        var dragged = e.Data.GetData(Moving) as Node;
        var (tile, how) = Spot(e, dragged);
        ClearMarks();
        if (dragged != null)
        {
            if (current == null) return;
            if (how == "into") MoveNode(dragged, tile!, -1);
            else MoveNode(dragged, current, tile == null ? -1 : current.Items!.IndexOf(tile) + (how == "after" ? 1 : 0));
            return;
        }
        if (how == "into" && tile != null)
        {
            var things = Incoming.Read(e.Data);
            if (Pictures_Only(things))
            {
                if (!tile.IsFolder) TakeIcon(tile, things[0].Target);
                else if (TakePicture(tile, things[0].Target)) Restyle(tile, FolderArt.Own);
                return;
            }
            Take(things, tile, -1);
            return;
        }
        var folder = RequireFolder();
        Take(Incoming.Read(e.Data), folder, tile == null ? -1 : folder.Items!.IndexOf(tile) + (how == "after" ? 1 : 0));
    }

    // Adds what a drop brought, and says so.
    void Take(IReadOnlyList<Incoming.Thing> things, Node folder, int at)
    {
        if (things.Count == 0)
        {
            ShowToast("There was nothing in that drop to add.");
            return;
        }
        if (Refuses(folder)) return;
        var nodes = things.Select(thing => Library.FromThing(store, thing)).ToList();
        Add(folder, nodes, at);
        ShowToast(nodes.Count == 1 ? T("Added “{0}” to “{1}”.", nodes[0].Name, folder.Name)
            : Count("Added {0} item to “{1}”.|Added {0} items to “{1}”.", nodes.Count, folder.Name), T("Undo"), () =>
        {
            foreach (var node in nodes) folder.Items!.Remove(node);
            Changed();
            ShowInspector();
        });
    }

    // ---- over the folders on the left -----------------------------------------------------

    // Where on the folders a drop would go. A folder dragged can go above or below a row, as well as
    // into it; "first" is below an open folder's row, so ahead of what is in it. Null on the bare list.
    (Node? folder, string? how) TreeSpot(DragEventArgs e, Node? dragged)
    {
        var from = e.OriginalSource as DependencyObject;
        while (from != null && from is not FrameworkElement { Name: "Face", TemplatedParent: TreeViewItem })
            from = from is Visual ? VisualTreeHelper.GetParent(from) : LogicalTreeHelper.GetParent(from);
        if (from is not FrameworkElement { TemplatedParent: TreeViewItem { DataContext: Node target } } row)
            return (NodeAt(e.OriginalSource), "into");
        if (dragged is not { IsFolder: true }) return (target, "into");
        var y = e.GetPosition(row).Y / Math.Max(1, row.ActualHeight);
        if (y < 0.3) return (target, "before");
        if (y > 0.7) return (target, target.Expanded && target.Items!.Any(node => node.IsFolder) ? "first" : "after");
        return (target, "into");
    }

    // The folder and the place in it that a spot stands for.
    (Node? folder, int at) Destination(Node target, string how)
    {
        if (how == "into") return (target, -1);
        if (how == "first") return (target, target.Items!.TakeWhile(node => !node.IsFolder).Count());
        var (list, owner) = HolderOf(target);
        return (owner, list.IndexOf(target) + (how == "after" ? 1 : 0));
    }

    // A folder cannot go into itself or into what it holds.
    bool CanMove(Node dragged, Node? folder) =>
        folder == null ? dragged.IsFolder : folder.TakesItems && folder != dragged && !dragged.Descendants().Contains(folder);

    void Tree_DragOver(object sender, DragEventArgs e)
    {
        e.Handled = true;
        ScrollWhileDragging(e);
        var dragged = e.Data.GetData(Moving) as Node;
        var (target, how) = TreeSpot(e, dragged);
        if (dragged != null)
        {
            var fine = target == null ? dragged.IsFolder : target != dragged && CanMove(dragged, Destination(target, how!).folder);
            e.Effects = fine ? DragDropEffects.Move : DragDropEffects.None;
            Mark(fine ? target : null, how == "first" ? "after" : how);
        }
        else if (Incoming.Offers(e.Data))
        {
            e.Effects = (e.AllowedEffects & DragDropEffects.Copy) != 0 ? DragDropEffects.Copy : e.AllowedEffects & DragDropEffects.Link;
            Mark(target, "into");
        }
        else e.Effects = DragDropEffects.None;
    }

    // A drag held near the top or bottom brings more of the list into reach.
    void ScrollWhileDragging(DragEventArgs e)
    {
        var viewer = Descendant<ScrollViewer>(Tree);
        var y = e.GetPosition(Tree).Y;
        if (y < 28) viewer?.LineUp();
        else if (y > Tree.ActualHeight - 28) viewer?.LineDown();
    }

    static T? Descendant<T>(DependencyObject from) where T : DependencyObject
    {
        for (var i = 0; i < VisualTreeHelper.GetChildrenCount(from); i++)
        {
            var child = VisualTreeHelper.GetChild(from, i);
            if (child is T found) return found;
            if (Descendant<T>(child) is { } deeper) return deeper;
        }
        return null;
    }

    // Onto a folder or between two: moved there. Onto the space below: a folder becomes one of its own
    // on the taskbar, and things from outside make a new one.
    void Tree_Drop(object sender, DragEventArgs e)
    {
        e.Handled = true;
        var dragged = e.Data.GetData(Moving) as Node;
        var (target, how) = TreeSpot(e, dragged);
        ClearMarks();
        if (dragged != null)
        {
            if (target == null) MoveNode(dragged, null, -1);
            else if (target != dragged)
            {
                var (folder, at) = Destination(target, how!);
                MoveNode(dragged, folder, at);
            }
            return;
        }
        var things = Incoming.Read(e.Data);
        if (things.Count == 0) return;
        var into = target ?? AddRootFolder(T("New folder"));
        Take(things, into, -1);
        OpenFolder(into);
    }

    // To a place in a folder, or (no folder) among the folders at the top; -1 is the end.
    void MoveNode(Node dragged, Node? folder, int at)
    {
        if (!CanMove(dragged, folder)) return;
        var shown = current;  // the tree may change what is selected while the node is moving
        var (list, owner) = HolderOf(dragged);
        var into = folder?.Items ?? config.Folders;
        var before = list.IndexOf(dragged);
        list.Remove(dragged);
        if (list == into && at > before) at--;
        if (at < 0 || at > into.Count) into.Add(dragged);
        else into.Insert(at, dragged);
        if (folder != null) folder.Expanded = true;
        if ((owner == null) != (folder == null))  // to the top or from it: a pin to make or to take away
        {
            if (string.IsNullOrEmpty(dragged.Id)) dragged.Id = Config.NewId();
            dragged.Pinned = null;
            dragged.Disabled = null;
        }
        Changed();
        // The folder shown may have moved, or gone somewhere else with what holds it.
        if (shown != null) OpenFolder(shown, shown.Items!.Contains(dragged) ? dragged : null);
    }

    // How a drop is tried without a mouse (--drop): the same data the shell would put on a drag.
    public List<string> DropNames(IEnumerable<string> parsingNames, string? into)
    {
        var said = new List<string>();
        var folder = config.Everything().FirstOrDefault(n => n.IsFolder && n.Name == into) ?? current ?? AddRootFolder("Apps");
        foreach (var name in parsingNames)
        {
            var data = Incoming.DataFor(name) ?? throw new FileNotFoundException("The shell knows no " + name);
            var things = Incoming.Read(data);
            said.AddRange(things.Select(thing => $"{name} -> {thing.Target} ({thing.Name})"));
            Take(things, folder, -1);
        }
        Save();
        return said;
    }
}
