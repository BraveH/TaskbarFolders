// Checks of the settings window's code that need no window: that folders are never lost, above all.
using System.IO;
using System.Text;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace TbfSettings.Tests;

static class Program
{
    static int failed;

    static void Check(bool good, string what)
    {
        if (good) return;
        failed++;
        Console.WriteLine("FAILED: " + what);
    }

    static string Fresh()
    {
        var directory = Path.Combine(Path.GetTempPath(), "tbf-editor-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(directory);
        return directory;
    }

    static Config With(params string[] names)
    {
        var config = new Config();
        foreach (var name in names)
        {
            var folder = Node.NewFolder(name);
            folder.Id = Config.NewId();
            config.Folders.Add(folder);
        }
        return config;
    }

    static string Names(Config config) => string.Join(",", config.Folders.Select(folder => folder.Name));

    static bool Throws(Action action)
    {
        try { action(); }
        catch (Exception) { return true; }
        return false;
    }

    static void Saving()
    {
        var directory = Fresh();
        var store = new Store(directory);
        Check(store.Load().Folders.Count == 0 && store.Recovered == null, "nothing there yet: no folders, and nothing said");
        store.Save(With("One"));
        store.Save(With("One", "Two"));
        Check(Names(new Store(directory).Load()) == "One,Two", "what was saved is read");
        Check(File.ReadAllText(store.BackupPath).Contains("One") && !File.ReadAllText(store.BackupPath).Contains("Two"), "the one before is kept");
        Check(!File.Exists(store.ConfigPath + ".new"), "nothing half-written is left");
        Check(Directory.GetFiles(store.CopyDirectory).Length == 1, "one copy for the day, not one for each save");

        // Another program writes the file while this one has it open.
        File.WriteAllText(store.ConfigPath, File.ReadAllText(store.ConfigPath).Replace("Two", "Theirs"));
        store.Save(With("One", "Mine"));
        Check(Directory.GetFiles(store.CopyDirectory).Any(copy => File.ReadAllText(copy).Contains("Theirs")), "what another program wrote is kept");
        Check(Names(new Store(directory).Load()) == "One,Mine", "and this one's is saved");

        for (var day = 1; day <= 30; day++)
        {
            var old = Path.Combine(store.CopyDirectory, $"config-200001{day:00}.json");
            File.WriteAllText(old, "{}");
            File.SetLastWriteTimeUtc(old, new DateTime(2000, 1, day, 0, 0, 0, DateTimeKind.Utc));
        }
        File.WriteAllText(store.ConfigPath, "{\"folders\":[{\"id\":\"x\",\"name\":\"Again\",\"items\":[]}]}");
        store.Save(With("Last"));
        Check(Directory.GetFiles(store.CopyDirectory).Length == 20, "old copies go");
        Check(Directory.GetFiles(store.CopyDirectory).Any(copy => File.ReadAllText(copy).Contains("Again")), "the newest stay");
        Directory.Delete(directory, true);
    }

    static void Recovering()
    {
        foreach (var (damage, what) in new (byte[]? Bytes, string)[]
                 { (new byte[4096], "zeroed by a power cut"), (Encoding.UTF8.GetBytes("{\"folders\": [{\"na"), "cut short"), ([], "empty"),
                   ("null"u8.ToArray(), "holding nothing"), (null, "gone") })
        {
            var directory = Fresh();
            var store = new Store(directory);
            store.Save(With("Kept"));
            store.Save(With("Kept", "Newer"));
            if (damage == null) File.Delete(store.ConfigPath);
            else File.WriteAllBytes(store.ConfigPath, damage);
            var again = new Store(directory);
            Check(Names(again.Load()) == "Kept", $"folders come back from the copy when the file is {what}");
            Check(again.Recovered != null, $"and the user is told when it was {what}");
            Check(Directory.GetFiles(directory, "config.damaged-*.json").Length == (damage == null ? 0 : 1), $"the file {what} is put aside, not destroyed");
            Check(Names(new Store(directory).Load()) == "Kept", $"and is whole again after having been {what}");
            Directory.Delete(directory, true);
        }

        // A swap that stopped halfway: the old file moved away, the new one still under its working name.
        {
            var directory = Fresh();
            var store = new Store(directory);
            store.Save(With("Old"));
            store.Save(With("New"));
            File.Move(store.ConfigPath, store.ConfigPath + ".new");
            Check(Names(new Store(directory).Load()) == "New", "a swap that stopped halfway is finished with the newer");
            Directory.Delete(directory, true);
        }

        // Damaged, and so is every copy: nothing is made up, and nothing is overwritten.
        {
            var directory = Fresh();
            var store = new Store(directory);
            File.WriteAllText(store.ConfigPath, "{ broken");
            File.WriteAllText(store.BackupPath, "also broken");
            Check(Throws(() => store.Load()), "with no copy to read it stops");
            Check(File.ReadAllText(store.ConfigPath) == "{ broken", "and leaves the file alone");
            Directory.Delete(directory, true);
        }

        // Held by another program: that is not damage.
        {
            var directory = Fresh();
            var store = new Store(directory);
            store.Save(With("One"));
            store.Save(With("One", "Two"));
            using (new FileStream(store.ConfigPath, FileMode.Open, FileAccess.Read, FileShare.None))
            {
                Check(Throws(() => new Store(directory).Load()), "a file that is held is not taken for a damaged one");
                Check(Throws(() => store.Save(With("Three"))), "and a save over it fails out loud");
            }
            Check(Names(new Store(directory).Load()) == "One,Two", "with nothing lost");
            Directory.Delete(directory, true);
        }
    }

    static void Addresses()
    {
        foreach (var (typed, want) in new (string, string?)[]
                 { ("example.com", "https://example.com"), (" https://example.com/a?b=c ", "https://example.com/a?b=c"),
                   ("localhost:3000", "http://localhost:3000"), ("127.0.0.1:8080/x", "http://127.0.0.1:8080/x"),
                   ("example.com:8443/path", "https://example.com:8443/path"), ("mailto:someone@example.com", "mailto:someone@example.com"),
                   ("steam://run/440", "steam://run/440"), ("", null), ("https://", null), ("two words", null), ("https://a b", null) })
            Check(Library.AddressFrom(typed) == want, $"\"{typed}\" gives {want ?? "nothing"}, not {Library.AddressFrom(typed) ?? "nothing"}");
    }

    static void Drops()
    {
        byte[] list = [4, 0, 1, 2, 3, 0, 9, 0, 0];  // two items and the end
        Check(Incoming.Whole(list, 0), "a whole ID list");
        Check(Incoming.Whole(list, 7), "an empty one");
        Check(!Incoming.Whole(list, 8), "one that starts at the last byte");
        Check(!Incoming.Whole([200, 0, 1, 2], 0), "one that says it is longer than what there is");
        Check(!Incoming.Whole([1, 0, 0, 0], 0), "one with a size that cannot be");
        Check(!Incoming.Whole(list, uint.MaxValue), "one that starts nowhere");
    }

    static void Pictures()
    {
        var directory = Fresh();
        var store = new Store(directory);
        var wide = BitmapSource.Create(3000, 500, 96, 96, PixelFormats.Bgr24, null, new byte[3000 * 3 * 500], 3000 * 3);
        var file = Path.Combine(directory, "photo.jpg");
        var encoder = new JpegBitmapEncoder();
        encoder.Frames.Add(BitmapFrame.Create(wide));
        using (var to = File.Create(file)) encoder.Save(to);
        var node = new Node { Name = "Item", Target = @"C:\Windows\System32\notepad.exe" };
        Library.Refresh(store, node, file);
        Check(node.Image is BitmapSource { PixelWidth: 256, PixelHeight: 256 }, "a photograph becomes a square the panel takes");
        Check(node.Icon.Length > 0 && File.Exists(Path.Combine(store.IconDirectory, node.Icon)), "and is kept");
        var before = node.Icon;
        var bad = Path.Combine(directory, "bad.png");
        File.WriteAllBytes(bad, [0x89, 0x50, 0x4E, 0x47, 1, 2, 3]);
        Library.Refresh(store, node, bad);
        Check(node.Icon == before, "a damaged picture changes nothing");
        Check(Library.LoadPicture(bad) == null && Library.LoadPicture(Path.Combine(directory, "none.png")) == null, "and is not an error");

        // Pictures that a copy of the configuration still uses stay.
        var config = With("Folder");
        config.Folders[0].Items!.Add(node);
        store.Save(config);
        config.Folders[0].Items!.Clear();
        store.Save(config);
        store.Save(With("Other"));
        store.Save(With("Another"));
        File.WriteAllBytes(Path.Combine(store.IconDirectory, "nobodys.png"), [1]);
        Library.Tidy(store, With("Another"));
        Check(File.Exists(Path.Combine(store.IconDirectory, node.Icon)), "a picture in the day's copy is kept");
        Check(!File.Exists(Path.Combine(store.IconDirectory, "nobodys.png")), "one that nothing uses is not");
        Directory.Delete(directory, true);
    }

    static void Targets()
    {
        Check(Library.ProblemWith(new Node { Target = @"C:\no\such\thing.exe" }) != null, "a missing file is noticed");
        Check(Library.ProblemWith(new Node { Target = @"C:\Windows\explorer.exe" }) == null, "one that is there is fine");
        var start = Environment.TickCount64;
        Check(Library.ProblemWith(new Node { Target = @"\\192.0.2.1\share\program.exe" }) == null, "one on another computer is not waited for");
        Check(Environment.TickCount64 - start < 500, "not even a moment");
    }

    static void OneWindow()
    {
        var directory = Fresh();
        var handed = new System.Collections.Concurrent.BlockingCollection<string[]>();
        Check(OnlyOne.Take(directory, [], handed.Add) == OnlyOne.Turn.First, "the first is the one");
        // The mutex is held by this thread, so another has to ask.
        OnlyOne.Turn Second(params string[] arguments)
        {
            var turn = OnlyOne.Turn.First;
            var thread = new Thread(() => turn = OnlyOne.Take(directory.ToUpperInvariant() + @"\", arguments, _ => { }));
            thread.Start();
            thread.Join();
            return turn;
        }
        for (var again = 0; again < 3; again++)
        {
            Check(Second("--at-folder", "id", "--at-step", "0|Ünïcode & \"quotes\"") == OnlyOne.Turn.HandedOver,
                "a second for the same folder is not, however it is spelt");
            Check(handed.TryTake(out var got, 3000) && got.SequenceEqual(["--at-folder", "id", "--at-step", "0|Ünïcode & \"quotes\""]),
                "and the first gets what it was started with, whole");
        }
        Check(Second() == OnlyOne.Turn.HandedOver && handed.TryTake(out var none, 3000) && Place.From(none) == null, "also when that is nothing");
        var other = Fresh();
        Check(OnlyOne.Take(other, [], _ => { }) == OnlyOne.Turn.First, "another folder's window is another matter");
        Directory.Delete(directory, true);
        Directory.Delete(other, true);
    }

    // What a language's file says of it is all there is to it. (Whether the files say everything, and rightly, is
    // for tools\Test-Languages.ps1.)
    static void Speaking([System.Runtime.CompilerServices.CallerFilePath] string here = "")
    {
        const string items = "{0} item|{0} items";
        string[] Counted(params int[] numbers) => [.. numbers.Select(number => Words.Count(items, number))];
        Words.Use("en");
        Check(Words.T("Undo") == "Undo" && Counted(1, 5, 0).SequenceEqual(["1 item", "5 items", "0 items"]), "English");
        Check(Words.All[0].Code == "en" && Words.All.Any(known => known is { Code: "ar", Name: "العربية" }), "there is Arabic besides");
        Words.Use("ar");
        Check(Words.T("Undo") != "Undo" && Words.Direction == System.Windows.FlowDirection.RightToLeft, "in Arabic, from right to left");
        Check(new[] { 0, 1, 2, 3, 10, 11, 99, 100, 102, 103, 111 }.Select(Words.FormOf).SequenceEqual([0, 1, 2, 3, 3, 4, 4, 5, 5, 3, 4]), "its six forms");
        Words.Use("he-IL");
        Check(Words.Code == "he" && Words.Direction == System.Windows.FlowDirection.RightToLeft && Words.T("Undo") == "ביטול", "another from right to left");
        Check(Words.T("Remove") == "Remove", "what is not translated yet is said in English");
        Words.Use("ru");
        Check(Words.Direction == System.Windows.FlowDirection.LeftToRight
              && new[] { 1, 2, 4, 5, 11, 12, 21, 22, 25, 111, 121 }.Select(Words.FormOf).SequenceEqual([0, 1, 1, 2, 2, 2, 0, 1, 2, 2, 0]), "Russian's three");
        foreach (var place in new[] { "zh-Hant", "zh-TW", "zh-HK", "ZH-hant-tw" })
        {
            Words.Use(place);
            Check(Words.Code == "zh-Hant" && Counted(1, 2).SequenceEqual(["1 個項目", "2 個項目"]), "Chinese by its way of writing: " + place);
        }
        foreach (var place in new[] { "zh-CN", "pt-PT", "pt", "en-GB", "xx-Hant", "xx", "not a language" })
        {
            Words.Use(place);
            Check(Words.Code == "en" && Words.T("Undo") == "Undo" && Words.Direction == System.Windows.FlowDirection.LeftToRight, "English where there is no other: " + place);
        }
        Words.Use("pt-br");
        Check(Words.T("Undo") == "Desfazer" && Counted(0, 1, 2).SequenceEqual(["0 item", "1 item", "2 itens"]), "one country's");
        Words.Use("en");

        // The rule for plurals, as other programs' translations have it.
        static int[] Forms(string rule, params int[] numbers) => [.. numbers.Select(number => new Plurals(rule).Of(number))];
        Check(Forms("nplurals=1; plural=0;", 0, 1, 7).SequenceEqual([0, 0, 0]), "one form for all");
        Check(Forms("nplurals=3; plural=n==1 ? 0 : (n>=2 && n<=4) ? 1 : 2", 0, 1, 2, 4, 5).SequenceEqual([2, 0, 1, 1, 2]), "Czech");
        Check(Forms("nplurals=4; plural=(n%100==1 ? 0 : n%100==2 ? 1 : n%100==3 || n%100==4 ? 2 : 3);", 1, 101, 102, 104, 5).SequenceEqual([0, 0, 1, 2, 3]), "Slovenian");
        Check(new Plurals("nplurals=2; plural=(n != 1);").Rule == "( n != 1 )", "in C, for the panel");
        // The ones the guide offers to copy.
        var guide = File.ReadAllText(Path.Combine(Path.GetDirectoryName(here)!, "..", "..", "languages", "README.md"));
        var offered = System.Text.RegularExpressions.Regex.Matches(guide, @"\| `(nplurals=(\d)[^`]+)` \|");
        Check(offered.Count >= 10, "the guide's rules were found");
        foreach (System.Text.RegularExpressions.Match rule in offered)
            Check(Enumerable.Range(0, 200).Select(new Plurals(rule.Groups[1].Value.Replace(@"\|", "|")).Of).Distinct().Count() == int.Parse(rule.Groups[2].Value),
                "all forms are used: " + rule.Groups[1].Value);
        foreach (var wrong in new[]
                 {
                     "", "plural=0", "nplurals=0; plural=0;", "nplurals=7; plural=0;", "nplurals=2; plural=2;", "nplurals=2; plural=n;", "nplurals=2; plural=(n != 1;",
                     "nplurals=2; plural=n != 1);", "nplurals=2; plural=n % 0;", "nplurals=2; plural=1 % n;", "nplurals=2; plural=n % (1-1);", "nplurals=2; plural=n > 010;",
                     "nplurals=2; plural=n ? 1;", "nplurals=2; plural=n = 1;", "nplurals=2; plural=system(1);", "nplurals=2; plural=1; } int x() { return 0;",
                     "nplurals=2; plural=n == 99999999999;", "nplurals=2; plural=n /* */ > 1;", "nplurals=1; plural=" + new string('(', 500) + "0" + new string(')', 500),
                 })
        {
            var refused = false;
            try { _ = new Plurals(wrong); }
            catch (FormatException) { refused = true; }
            Check(refused, "refused: " + wrong[..Math.Min(60, wrong.Length)]);
        }
    }

    // The panel's changes come by way of the file, from another program.
    static void Meanwhile()
    {
        var directory = Fresh();
        var store = new Store(directory);
        store.Save(With("One"));
        Check(!store.ChangedElsewhere(), "what this program wrote is no news");
        var other = new Store(directory);
        other.Load();
        var changed = With("One", "Two");
        changed.Folders[0].Live = "shell:Downloads";
        changed.Folders[0].LiveCount = 7;
        changed.Folders[1].OpenAllUnasked = true;
        changed.Settings.MarkFolders = false;
        changed.Settings.Language = "ar";
        other.Save(changed);
        Check(store.ChangedElsewhere(), "what another wrote is");
        var config = With("One");
        var shown = config.Folders;
        config.Become(store.Load());
        Check(ReferenceEquals(shown, config.Folders) && Names(config) == "One,Two" && !store.ChangedElsewhere(), "taken over, in the list that is shown");
        Check(config.Folders[0] is { IsLive: true, TakesItems: false, LiveCount: 7 } && config.Folders[1].OpenAllUnasked == true && !config.Settings.MarkFolders, "with all that is new");
        Check(store.Language() == "ar" && new Store(Fresh()).Language() == null, "the language, without reading the folders");
        // Two at once: neither's file is ever half of anything.
        var writers = Enumerable.Range(0, 4).Select(which => Task.Run(() =>
        {
            var own = new Store(directory);
            for (var i = 0; i < 25; i++) own.Save(With($"W{which}-{i}"));
        })).ToArray();
        var broken = 0;
        while (!Task.WaitAll(writers, 1))
            try { if (new Store(directory).Load() is not { Folders.Count: > 0 }) broken++; }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        Check(broken == 0 && new Store(directory).Load().Folders.Count == 1, "many writers, one after another");
    }

    static void Places()
    {
        var config = With("Create", "Code");
        var create = config.Folders[0];
        Node Sub(Node owner, string name)
        {
            var folder = Node.NewFolder(name);
            owner.Items!.Add(folder);
            return folder;
        }
        Node App(Node owner, string name)
        {
            var app = new Node { Name = name, Target = "x" };
            owner.Items!.Add(app);
            return app;
        }
        App(create, "Sketch");
        var first = Sub(create, "3D");
        var second = Sub(create, "3D");  // two may share a name
        var deep = Sub(second, "Deep | down");
        var item = App(deep, "Tool");
        var identity = Config.AppIdOf(create);
        (Node, Node?)? At(params string[] arguments) => Place.From(arguments)?.In(config);

        Check(At("--at-folder", identity) == (create, null), "a folder on the taskbar");
        Check(At("--at-folder", identity + ".a1b2c3") == (create, null), "by the identity its pin has now");
        Check(At("--at-folder", identity, "--at-step", "2|3D") == (second, null), "a folder in it, the right one of two");
        Check(At("--at-folder", identity, "--at-step", "2|3D", "--at-step", "0|Deep | down", "--at-item", "0|Tool") == (deep, item), "an item far down");
        Check(At("--at-folder", identity, "--at-step", "9|3D") == (first, null), "one that has moved is found by its name");
        Check(At("--at-folder", identity, "--at-step", "2|3D", "--at-step", "0|Gone", "--at-item", "0|Tool") == (second, null), "one that is gone ends the way there");
        Check(At("--at-folder", identity, "--at-step", "0|Sketch") == (create, null), "an app is not gone into");
        Check(At("--at-folder", identity, "--at-item", "nonsense") == (create, null), "nonsense picks nothing");
        Check(At("--at-folder", "TaskbarFolders.Folder.nobody") == null, "a folder that is gone is nowhere");
        Check(Place.From(["--at-folder"]) == null && Place.From([]) == null && Place.From(["--theme", "dark"]) == null, "no place given");
    }

    [STAThread]
    static int Main()
    {
        Places();
        Speaking();
        Meanwhile();
        Saving();
        Recovering();
        Addresses();
        Drops();
        Pictures();
        Targets();
        OneWindow();
        Console.WriteLine(failed == 0 ? "all checks passed" : $"{failed} check(s) failed");
        return failed == 0 ? 0 : 1;
    }
}
