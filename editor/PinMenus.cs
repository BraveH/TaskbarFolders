// What a right click on a folder's pin offers besides Windows' own entries: "Edit folder…". Windows keeps such a list by the
// identity of the pin, shows it and starts what is chosen from it itself: nothing of this runs in Explorer.
using System.IO;
using System.Runtime.InteropServices;
using static TbfSettings.Words;

namespace TbfSettings;

public static class PinMenus
{
    // Which identities have been given one, so that they can be taken back: a renamed folder has another identity.
    static string Ledger(Store store) => Path.Combine(store.Directory, "pins", "menus.txt");

    static readonly Dictionary<string, string> written = new(StringComparer.OrdinalIgnoreCase);  // by this run, with its words

    // Tests have their own.
    internal static Action<string, string> Give { get; set; } = (identity, title) =>
        ShellInterop.WritePinMenu(identity, title, Path.Combine(AppContext.BaseDirectory, "TbfSettings.exe"), $"--at-folder \"{identity}\"");
    internal static Action<string> Take { get; set; } = ShellInterop.RemovePinMenu;

    // Sees to it that these pins have the entry, and no others of ours. Written once by each run: other programs clear them away.
    // False if one is still to be taken back: Explorer has its file open for a moment after the pin has gone.
    public static bool Keep(Store store, IEnumerable<string> identities)
    {
        var title = T("Edit folder…");
        var wanted = identities.Distinct(StringComparer.OrdinalIgnoreCase).ToList();
        try
        {
            var ledger = Ledger(store);
            var had = File.Exists(ledger) ? File.ReadAllLines(ledger).Where(line => line.Length > 0).ToList() : [];
            var have = new List<string>();
            foreach (var old in had.Except(wanted, StringComparer.OrdinalIgnoreCase))
            {
                written.Remove(old);
                if (!Try(() => Take(old), old)) have.Add(old);
            }
            foreach (var identity in wanted)
            {
                have.Add(identity);
                if (written.TryGetValue(identity, out var said) && said == title) continue;
                written[identity] = title;  // tried once, whatever comes of it
                Try(() => Give(identity, title), identity);
            }
            if (!have.SequenceEqual(had))
            {
                Directory.CreateDirectory(Path.GetDirectoryName(ledger)!);
                Files.Write(ledger, System.Text.Encoding.UTF8.GetBytes(string.Concat(have.Select(line => line + "\r\n"))));
            }
            return have.Count == wanted.Count;
        }
        catch (Exception e) when (Files.IsTrouble(e)) { Logbook.Write($"pin menus: {e.Message}"); }
        return true;
    }

    static bool Try(Action act, string identity)
    {
        try
        {
            act();
            return true;
        }
        catch (Exception e) when (e is COMException or InvalidCastException || Files.IsTrouble(e))
        {
            Logbook.Write($"pin menus: {identity}: {e.Message}");
            return false;
        }
    }
}
