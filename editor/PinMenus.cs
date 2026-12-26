// What a right click on a folder's pin offers besides Windows' own entries: "Open everything in it…" and "Edit folder…".
// Windows keeps such a list by the identity of the pin, shows it and starts what is chosen from it itself: nothing of this
// runs in Explorer. (The Dock of RustyFiles reads the same lists.)
using System.IO;
using System.Runtime.InteropServices;
using static TbfSettings.Words;

namespace TbfSettings;

public static class PinMenus
{
    // Which identities have been given one, so that they can be taken back: a renamed folder has another identity.
    static string Ledger(Store store) => Path.Combine(store.Directory, "pins", "menus.txt");

    static readonly Dictionary<string, string> written = new(StringComparer.OrdinalIgnoreCase);  // by this run, with its words

    public sealed record Entry(string Title, string Program, string Arguments);

    // `All`: it has things of its own that can be opened all at once. A live folder has not, and what others hold is changed
    // in the panel too, so that an empty one has the entry as well: chosen then, it opens the folder.
    public sealed record Pin(string Identity, bool All, bool Asks)
    {
        public Pin(string identity, Node folder) : this(identity, !folder.IsLive, folder.OpenAllUnasked != true) { }

        internal List<Entry> Entries()
        {
            var entries = new List<Entry>();
            if (All) entries.Add(new(Asks ? T("Open everything in it…") : T("Open everything in it"), "TbfOpen.exe", $"--all \"{Identity}\""));
            entries.Add(new(T("Edit folder…"), "TbfSettings.exe", $"--at-folder \"{Identity}\""));
            return entries;
        }
    }

    // Tests have their own.
    internal static Action<string, List<Entry>> Give { get; set; } = (identity, entries) =>
        ShellInterop.WritePinMenu(identity, entries, AppContext.BaseDirectory);
    internal static Action<string> Take { get; set; } = ShellInterop.RemovePinMenu;

    // Sees to it that these pins have the entries, and no others of ours. Written once by each run: other programs clear them away.
    // False if one is still to be taken back: Explorer has its file open for a moment after the pin has gone.
    public static bool Keep(Store store, IEnumerable<Pin> pins)
    {
        var wanted = pins.DistinctBy(pin => pin.Identity, StringComparer.OrdinalIgnoreCase).ToList();
        try
        {
            var ledger = Ledger(store);
            var had = File.Exists(ledger) ? File.ReadAllLines(ledger).Where(line => line.Length > 0).ToList() : [];
            var have = new List<string>();
            foreach (var old in had.Except(wanted.Select(pin => pin.Identity), StringComparer.OrdinalIgnoreCase))
            {
                written.Remove(old);
                if (!Try(() => Take(old), old)) have.Add(old);
            }
            foreach (var pin in wanted)
            {
                have.Add(pin.Identity);
                var entries = pin.Entries();
                var words = string.Join('\n', entries.Select(entry => entry.Title));
                if (written.TryGetValue(pin.Identity, out var said) && said == words) continue;
                written[pin.Identity] = words;  // tried once, whatever comes of it
                Try(() => Give(pin.Identity, entries), pin.Identity);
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
