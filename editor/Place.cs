// Where the window opens: what the panel's "Edit folder…" hands over (src\common\run.h), so that it
// shows the folder that was right-clicked and not the first one. And what was dropped on a folder's icon.
using System.Globalization;

namespace TbfSettings;

public sealed record Place(string Folder, IReadOnlyList<string> Steps, string? Item)
{
    public IReadOnlyList<string> Files { get; init; } = [];  // to be put into the folder

    public static Place? From(IReadOnlyList<string> arguments)
    {
        string? folder = null, item = null;
        List<string> steps = [], files = [];
        for (var i = 0; i + 1 < arguments.Count; i++)
        {
            if (arguments[i] == "--at-folder") folder = arguments[++i];
            else if (arguments[i] == "--at-step") steps.Add(arguments[++i]);
            else if (arguments[i] == "--at-item") item = arguments[++i];
            else if (arguments[i] == "--take") files.Add(arguments[++i]);
        }
        return folder == null ? null : new Place(folder, steps, item) { Files = files };
    }

    // The folder and the item in it as they are now. What the panel showed may have been changed since:
    // it is followed as far as it still leads. Null if the folder is gone.
    public (Node Folder, Node? Item)? In(Config config)
    {
        if (config.Folders.FirstOrDefault(folder => Pins.Belongs(Folder, folder)) is not { } at) return null;
        foreach (var step in Steps)
        {
            if (Find(at, step) is not { IsFolder: true } next) return (at, null);
            at = next;
        }
        return (at, Item == null ? null : Find(at, Item));
    }

    // "4|3D": the fifth, if that is still called 3D, or else the first that is.
    static Node? Find(Node folder, string step)
    {
        var bar = step.IndexOf('|');
        if (bar < 0) return null;
        var name = step[(bar + 1)..];
        var items = folder.Items!;
        return int.TryParse(step[..bar], NumberStyles.None, CultureInfo.InvariantCulture, out var at) && at < items.Count && items[at].Name == name
            ? items[at]
            : items.FirstOrDefault(item => item.Name == name);
    }
}
