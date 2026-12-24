// The folders on the left: their menu, renaming them, and moving them among their neighbours.
using System;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Threading;
using static TbfSettings.Words;

namespace TbfSettings;

public partial class MainWindow
{
    // What can be done with the folder under the pointer, or with the list itself.
    void Tree_ContextMenuOpening(object sender, ContextMenuEventArgs e)
    {
        var folder = NodeAt(e.OriginalSource);
        // What the menu acts on is what is shown and selected.
        if (folder != null && (folder != current || settingsShown)) OpenFolder(folder);
        var menu = Tree.ContextMenu;
        menu.Items.Clear();

        MenuItem Entry(string label, string glyph, Action chosen, string keys = "", bool enabled = true)
        {
            var item = new MenuItem
            {
                Header = T(label), InputGestureText = keys, IsEnabled = enabled,
                Icon = new TextBlock { Text = glyph, Style = (Style)FindResource("Glyph") },
            };
            item.Click += (_, _) => chosen();
            menu.Items.Add(item);
            return item;
        }

        if (folder == null)
        {
            Entry("New folder", "\uE710", () => NewFolder_Click(this, new RoutedEventArgs()), "Ctrl+N");
            Entry("Downloads, live", "\uE896", () => AddLive("shell:Downloads", onTaskbar: true));
            Entry("Screenshots, live", "\uE722", () => AddLive("shell:Screenshots", onTaskbar: true));
            Entry("Another directory, live…", "\uE838", () => AddLive(null, onTaskbar: true));
            Entry("Import from App Group…", "\uE8B5", () => Import_Click(this, new RoutedEventArgs()));
            return;
        }
        Entry("Rename", "\uE8AC", () => Rename(folder), "F2");
        if (!folder.IsLive)
        {
            Entry("New subfolder", "\uE8F4", AddSubfolder);
            Entry("Add installed app…", "\uE71D", AddApp);
            Entry("Add programs or files…", "\uE8A5", AddFiles);
            Entry("Add directory on disk…", "\uE838", AddDirectory);
            Entry("Add web address…", "\uE774", AddAddress);
        }
        menu.Items.Add(new Separator());
        if (IsRoot(folder))
        {
            var shown = new MenuItem { Header = T("Show on taskbar"), IsCheckable = true, IsChecked = Shown(folder) };
            shown.Click += (_, _) => SetShown(folder, shown.IsChecked);
            menu.Items.Add(shown);
        }
        var siblings = HolderOf(folder).list.Where(node => node.IsFolder).ToList();
        Entry("Move up", "\uE74A", () => MoveFolder(folder, -1), "Ctrl+Up", siblings.IndexOf(folder) > 0);
        Entry("Move down", "\uE74B", () => MoveFolder(folder, 1), "Ctrl+Down", siblings.IndexOf(folder) < siblings.Count - 1);
        if (!IsRoot(folder)) Entry("Move to the top level", "\uE8DE", () => MoveNode(folder, null, -1));
        menu.Items.Add(new Separator());
        Entry("Remove", "\uE74D", () => Remove(folder), "Del");
    }

    void Rename(Node folder)
    {
        if (folder != current || settingsShown) OpenFolder(folder);
        // Once the menu or the key that asked has let go of the keyboard.
        Dispatcher.BeginInvoke(DispatcherPriority.Input, () =>
        {
            FolderName.Focus();
            FolderName.SelectAll();
        });
    }

    void Rename_Click(object sender, RoutedEventArgs e)
    {
        if (current != null) Rename(current);
    }

    // Enter ends a rename: the taskbar follows at once.
    async void FolderName_KeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key is not (Key.Enter or Key.Escape)) return;
        e.Handled = true;
        Items.Focus();
        Save();
        await SyncTaskbar();
    }

    void FolderName_LostKeyboardFocus(object sender, KeyboardFocusChangedEventArgs e) => ScheduleSync();

    // Past the folder before or after it, whatever else lies between them.
    void MoveFolder(Node folder, int by)
    {
        var (list, owner) = HolderOf(folder);
        var folders = list.Where(node => node.IsFolder).ToList();
        var to = folders.IndexOf(folder) + by;
        if (to >= 0 && to < folders.Count) MoveNode(folder, owner, list.IndexOf(folders[to]) + (by > 0 ? 1 : 0));
    }
}
