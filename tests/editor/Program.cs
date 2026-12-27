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

        // As the Start menu hands over an app: with its identity where a file's path belongs.
        var app = new System.Windows.DataObject();
        app.SetData(System.Windows.DataFormats.FileDrop, new[] { "windows.immersivecontrolpanel_cw5n1h2txyewy!microsoft.windows.immersivecontrolpanel" });
        Check(Incoming.Read(app).Count == 0, "an identity is not taken for a file");
        app.SetData(System.Windows.DataFormats.FileDrop, new[] { @"C:\Windows\notepad.exe", "relative.txt" });
        Check(Incoming.Read(app) is [{ Target: @"C:\Windows\notepad.exe" }], "a path is");
    }

    // Every Windows has these: Settings' picture is the plain one from its package, not the one on a tile's plate of colour.
    static void AppPictures()
    {
        if (ShellInterop.Picture(@"shell:AppsFolder\windows.immersivecontrolpanel_cw5n1h2txyewy!microsoft.windows.immersivecontrolpanel") is not { } gear)
        {
            Console.WriteLine("  no Settings app here: its picture is not looked at");
            return;
        }
        var pictures = Environment.ExpandEnvironmentVariables(@"%SystemRoot%\ImmersiveControlPanel\images");
        if (!Directory.Exists(pictures) || !Directory.EnumerateFiles(pictures, "logo.*unplated*.png").Any())
        {
            Console.WriteLine("  the Settings app has no plain picture here: not looked at");
            return;
        }
        var corner = new byte[4];
        gear.CopyPixels(new System.Windows.Int32Rect(0, 0, 1, 1), corner, 4, 0);
        Check(gear.PixelWidth >= 48 && corner[3] == 0, "an app's picture has nothing around it");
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

        // Of a library's icons, the one that was chosen.
        var library = Path.Combine(Environment.SystemDirectory, "shell32.dll");
        Check(ShellInterop.IconsIn(library) > 100, "the icons in a library are counted");
        Check(ShellInterop.IconsIn(Path.Combine(Environment.SystemDirectory, "kernel32.dll")) == 0, "one without any has none");
        Check(ShellInterop.IconsIn(file) == null && ShellInterop.IconsIn(@"C:\no\such\thing.dll") == null, "a picture is no library, nor is what is not there");
        byte[] IconOf(int icon) => Library.Refresh(store, node, library, icon) ? File.ReadAllBytes(Path.Combine(store.IconDirectory, node.Icon)) : [];
        byte[] first = IconOf(0), other = IconOf(3), again = IconOf(3);
        Check(first.Length > 0 && other.Length > 0 && !FolderArt.LookAlike(first, other), "an item gets the icon that was chosen, not the first");
        Check(FolderArt.LookAlike(other, again), "and the same one again");
        before = node.Icon;
        Check(!Library.Refresh(store, node, library, 60000) && node.Icon == before, "one that is not there changes nothing");
        var chosen = Node.NewFolder("Chosen");
        byte[] PictureOf(int? icon) => FolderArt.Choose(store, chosen, library, icon) ? File.ReadAllBytes(Path.Combine(store.IconDirectory, chosen.Picture!)) : [];
        byte[] plain = PictureOf(null), third = PictureOf(3);
        Check(plain.Length > 0 && third.Length > 0 && !FolderArt.LookAlike(plain, third), "so does a folder");
        var row = ShellInterop.IconsIn(library, 2, 3, ShellInterop.IconSize);
        Check(row.Length == 3 && row.All(icon => icon != null), "several are read at once");
        ShellInterop.SavePng(row[1]!, Path.Combine(directory, "row.png"));
        Check(FolderArt.LookAlike(File.ReadAllBytes(Path.Combine(directory, "row.png")), other), "each in its place");
        Check(ShellInterop.IconsIn(library, ShellInterop.IconsIn(library)!.Value - 1, 4, 32)[1] == null, "with nothing past the last");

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
        changed.Folders[1].OpenAllUnasked = changed.Folders[1].MarkDirect = true;
        changed.Settings.MarkFolders = false;
        changed.Settings.Language = "ar";
        other.Save(changed);
        Check(store.ChangedElsewhere(), "what another wrote is");
        var config = With("One");
        var shown = config.Folders;
        config.Become(store.Load());
        Check(ReferenceEquals(shown, config.Folders) && Names(config) == "One,Two" && !store.ChangedElsewhere(), "taken over, in the list that is shown");
        Check(config.Folders[0] is { IsLive: true, TakesItems: false, LiveCount: 7 } && config.Folders[1] is { OpenAllUnasked: true, MarkDirect: true } && !config.Settings.MarkFolders, "with all that is new");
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
        Check(Place.From(["--at-folder", identity, "--take", @"C:\a.txt", "--take", @"C:\b c.txt"]) is { Files: [@"C:\a.txt", @"C:\b c.txt"] } &&
              Place.From(["--at-folder", identity]) is { Files.Count: 0 }, "what was dropped on its icon");
        Check(At("--at-folder", "TaskbarFolders.Folder.nobody") == null, "a folder that is gone is nowhere");
        Check(Place.From(["--at-folder"]) == null && Place.From([]) == null && Place.From(["--theme", "dark"]) == null, "no place given");
    }

    // The list of the Dock of RustyFiles, which is another program's.
    static void OnTheDock()
    {
        var directory = Fresh();
        string list = Path.Combine(directory, "dock-pins.json"), memory = Path.Combine(directory, "dock.json");
        var config = With("Apps", "AI");
        Node apps = config.Folders[0], ai = config.Folders[1];
        var picture = "1";
        RustyDock.Entry? Made(Node folder) => folder.Name == "" ? null : new(folder.Id!, folder.Name, $"{Config.AppIdPrefix}{folder.Id}.{picture}ABC", @"C:\Folders\TbfOpen.exe", $"--open {folder.Id}", $@"C:\pins\{folder.Id}-{picture}.ico");
        bool Sync() => RustyDock.Sync(list, memory, config, Made);
        System.Text.Json.Nodes.JsonObject Now() => (System.Text.Json.Nodes.JsonObject)System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(list))!;
        string Shown(string which = "pins") => string.Join(",", ((System.Text.Json.Nodes.JsonArray?)Now()[which])?.Select(pin => (string)pin!["name"]!) ?? []);
        void TakeOff(string name)
        {
            var root = Now();
            var pins = (System.Text.Json.Nodes.JsonArray)root["pins"]!;
            pins.Remove(pins.First(pin => (string)pin!["name"]! == name));
            File.WriteAllText(list, root.ToJsonString());
        }

        Check(!Sync() && !File.Exists(list), "a Dock without a list of its own is not given one");
        File.WriteAllText(list, "{\"version\":1,\"seeded\":false,\"pins\":[]}");
        Check(!Sync() && Shown() == "", "nor is one it has not begun filled");
        const string chrome = "{\"name\":\"Chrome\",\"aumid\":\"chrome\",\"exe\":\"c:\\\\chrome.exe\",\"launch\":{\"kind\":\"link\",\"path\":\"C:\\\\é.lnk\"},\"icon\":{\"kind\":\"shell\",\"name\":\"x\"},\"later\":[1,2]}";
        File.WriteAllText(list, "{\"version\":1,\"seeded\":true,\"new\":{\"a\":1},\"pins\":[" + chrome + "]}");
        Check(Sync() && Shown() == "Chrome,Apps,AI", "folders are added after what is there");
        Check(Now()["pins"]![0]!.ToJsonString() == System.Text.Json.Nodes.JsonNode.Parse(chrome)!.ToJsonString() && (int)Now()["new"]!["a"]! == 1, "which stays as it was, with what we do not know");
        var pin = Now()["pins"]![1]!;
        Check((string)pin["aumid"]! == $"taskbarfolders.folder.{apps.Id}.1abc" && pin["exe"] == null && (string)pin["launch"]!["kind"]! == "exe" &&
              (string)pin["launch"]!["path"]! == @"C:\Folders\TbfOpen.exe" && (string)pin["launch"]!["args"]! == $"--open {apps.Id}" && (string)pin["icon"]!["path"]! == $@"C:\pins\{apps.Id}-1.ico", "each as the Dock writes one, by its identity and not its program");
        Check(!Sync(), "once is enough");
        var older = Now();
        older["pins"]![1]!["launch"] = System.Text.Json.Nodes.JsonNode.Parse("{\"kind\":\"link\",\"path\":\"C:\\\\Menu\\\\Apps.lnk\"}");
        File.WriteAllText(list, older.ToJsonString());
        Check(Sync() && (string)Now()["pins"]![1]!["launch"]!["kind"]! == "exe" && Shown() == "Chrome,Apps,AI" && !Sync(), "one that starts the shortcut, as it was before, starts the program");
        picture = "2";
        apps.Name = "Tools";
        Check(Sync() && Shown() == "Chrome,Tools,AI" && ((string)Now()["pins"]![1]!["icon"]!["path"]!).EndsWith("-2.ico"), "a new name or picture arrives, in the same place");
        apps.Name = "";
        Check(!Sync() && Shown() == "Chrome,Tools,AI", "a name being typed does not");
        apps.Name = "Tools";

        TakeOff("AI");
        Check(!Sync() && Shown() == "Chrome,Tools", "a folder taken off the Dock stays off");
        picture = "3";
        Check(Sync() && Shown() == "Chrome,Tools", "also when it changes");
        ai.Disabled = true;
        Sync();
        ai.Disabled = null;
        Check(Sync() && Shown() == "Chrome,Tools,AI", "until it is switched off and on again");

        // Moved to the Dock's left island, and there twice.
        var moved = Now();
        var tools = moved["pins"]![1]!.DeepClone();
        ((System.Text.Json.Nodes.JsonArray)moved["pins"]!).RemoveAt(1);
        moved["left"] = new System.Text.Json.Nodes.JsonArray(tools, tools.DeepClone());
        File.WriteAllText(list, moved.ToJsonString());
        Check(Sync() && Shown() == "Chrome,AI" && Shown("left") == "Tools", "one is found wherever it was put, and is there once");

        config.Folders.Remove(ai);
        Check(Sync() && Shown() == "Chrome", "a folder that is gone goes");
        Check(RustyDock.Sync(list, memory, new Config(), Made) && Shown() == "Chrome" && Shown("left") == "", "and all of them, when they are not to be there");
        Check(Sync() && Shown() == "Chrome,Tools", "to come back when they are");

        foreach (var foreign in new[] { "not json", "[]", "{\"version\":2,\"seeded\":true,\"pins\":[]}", "{\"version\":1,\"seeded\":true,\"pins\":{}}" })
        {
            File.WriteAllText(list, foreign);
            Check(!Sync() && File.ReadAllText(list) == foreign, "a list we do not understand is left alone: " + foreign);
        }

        // Shown from Windows' taskbar at first; the first change made to the Dock is that one is taken off.
        File.Delete(list);
        config.Folders.Add(ai);
        apps.Pinned = ai.Pinned = true;
        Sync();
        File.WriteAllText(list, "{\"version\":1,\"seeded\":true,\"pins\":[" + chrome + "]}");
        config.Folders.Add(With("New").Folders[0]);
        Check(Sync() && Shown() == "Chrome,New", "taken off with the first change, they stay off; a new one is added");
        Directory.Delete(directory, true);
    }

    // A pin that does not come: it is asked for again a few times, given up, and asked for anew when the user does.
    static void PinsThatDoNotCome()
    {
        var directory = Fresh();
        Pins.Pinned = Path.Combine(directory, "taskbar");
        Directory.CreateDirectory(Pins.Pinned);
        var store = new Store(Path.Combine(directory, "data"));
        var config = With("Apps", "AI");
        Node apps = config.Folders[0], ai = config.Folders[1];
        int asked = 0;
        var comes = false;
        TaskbarSync.Ask = (identity, _, _) =>
        {
            ++asked;
            if (comes) PinnedList.Now.Add((identity, ""));
            return true;
        };
        ai.Disabled = true;
        (List<Node> awaited, List<Node> unasked) Apply() => TaskbarSync.Apply(store, config, PinnedList.Pins()!);

        for (var i = 1; i <= 3; i++)
        {
            var (awaited, _) = Apply();
            Check(awaited.SequenceEqual([apps]) && asked == i && TaskbarSync.Awaits(apps) && !TaskbarSync.Awaits(ai), $"a pin is asked for, time {i}");
            Check(TaskbarSync.Settle(config, all: false).Result == i < 3, $"and again if it did not come, time {i}");
        }
        Check(!TaskbarSync.Awaits(apps) && Apply().awaited.Count == 0 && asked == 3, "then it is given up");
        TaskbarSync.Forget(apps);
        comes = true;
        var last = Apply().awaited;
        Check(asked == 4 && last.Count == 1, "the user's click asks again");
        Check(TaskbarSync.Confirm(config, last).Result && last.Count == 0 && apps.Pinned == true && !TaskbarSync.Awaits(apps), "and it is there");

        // Removed or switched off while its pin is waited for: that is no failure to speak of.
        comes = false;
        ai.Disabled = null;
        var waited = Apply().awaited;
        Check(waited.SequenceEqual([ai]), "another is waited for");
        config.Folders.Remove(ai);
        var watch = System.Diagnostics.Stopwatch.StartNew();
        Check(!TaskbarSync.Confirm(config, waited).Result && waited.Count == 0 && watch.ElapsedMilliseconds < 2000, "one that is removed is not waited for");
        TaskbarSync.Ask = (_, _, _) => false;
        config.Folders.Add(ai);
        TaskbarSync.Forget(ai);
        Check(Apply().unasked.SequenceEqual([ai]) && !TaskbarSync.Awaits(ai), "one that cannot be asked for is named");
        Directory.Delete(directory, true);
    }

    // Windows does not hand out the icon of a directory the same to the last bit each time.
    static void PicturesThatLookTheSame()
    {
        var directory = Fresh();
        Pins.Pinned = Path.Combine(directory, "taskbar");
        Directory.CreateDirectory(Pins.Pinned);
        var store = new Store(Path.Combine(directory, "data"));
        var config = With("Apps");
        var apps = config.Folders[0];
        apps.IconStyle = FolderArt.Own;
        (string Icon, string Identity, string Picture) Shown(int shade, int off, int size = 128)
        {
            var pixels = new byte[size * size * 4];
            for (int i = 0; i < pixels.Length; i += 4)
            {
                pixels[i] = pixels[i + 1] = pixels[i + 2] = (byte)(shade + (i / 4 % 97 == 0 ? off : 0));
                pixels[i + 3] = 255;
            }
            var encoder = new System.Windows.Media.Imaging.PngBitmapEncoder();
            encoder.Frames.Add(System.Windows.Media.Imaging.BitmapFrame.Create(System.Windows.Media.Imaging.BitmapSource.Create(
                size, size, 96, 96, System.Windows.Media.PixelFormats.Bgra32, null, pixels, size * 4)));
            var file = Path.Combine(directory, "picture.png");
            using (var stream = File.Create(file)) encoder.Save(stream);
            Check(FolderArt.Choose(store, apps, file), "a picture is taken in");
            FolderArt.Keep(store, apps);
            var (shortcut, identity) = Pins.Write(store, apps);
            return (ShellInterop.ReadShortcut(shortcut)!.IconPath, identity, apps.Icon!);
        }
        var first = Shown(100, 0);
        Check(Shown(100, 3) == first, "a picture nobody could tell from the one before leaves the pin as it is");
        Check(Shown(100, 0) == first, "nor does it when it is back");
        var other = Shown(100, 60);
        Check(other.Icon != first.Icon && other.Identity != first.Identity && other.Picture != first.Picture, "one that can be told is another");
        var darker = Shown(80, 60);
        Check(darker.Icon != other.Icon && darker.Identity != other.Identity, "and so is a darker one");
        Check(Directory.GetFiles(Path.Combine(store.Directory, "pins"), "*.ico").Length == 1, "with one file at a time");
        Directory.Delete(directory, true);
    }

    // An icon chosen for a folder shows as the program's own does: in each size the image drawn for it, and none made smaller so
    // that only some of its pixels are left (issue 6).
    static void PicturesAsSharpAsTheyCome()
    {
        var directory = Fresh();
        Pins.Pinned = Path.Combine(directory, "taskbar");
        Directory.CreateDirectory(Pins.Pinned);
        var store = new Store(Path.Combine(directory, "data"));
        static BitmapSource Of(int size, Func<int, int, Color> colour)
        {
            var pixels = new byte[size * size * 4];
            for (int i = 0; i < size * size; i++)
            {
                var c = colour(i % size, i / size);
                (pixels[i * 4], pixels[i * 4 + 1], pixels[i * 4 + 2], pixels[i * 4 + 3]) = (c.B, c.G, c.R, c.A);
            }
            return BitmapSource.Create(size, size, 96, 96, PixelFormats.Bgra32, null, pixels, size * 4);
        }
        static byte[] PixelsOf(BitmapSource picture)
        {
            var pixels = new byte[picture.PixelWidth * picture.PixelHeight * 4];
            new FormatConvertedBitmap(picture, PixelFormats.Pbgra32, null, 0).CopyPixels(pixels, picture.PixelWidth * 4, 0);
            return pixels;
        }
        static bool Only(BitmapSource picture, Color colour) =>
            PixelsOf(picture).Chunk(4).All(p => Math.Abs(p[0] - colour.B) < 3 && Math.Abs(p[1] - colour.G) < 3 && Math.Abs(p[2] - colour.R) < 3);
        // How far apart its lightest and darkest are, `edge` pixels in.
        static int Range(BitmapSource picture, int edge)
        {
            var greens = PixelsOf(picture).Chunk(4).Select(p => (int)p[1]).Where((_, i) =>
                i % picture.PixelWidth >= edge && i % picture.PixelWidth < picture.PixelWidth - edge &&
                i / picture.PixelWidth >= edge && i / picture.PixelWidth < picture.PixelHeight - edge).ToList();
            return greens.Max() - greens.Min();
        }

        var folder = With("Icon").Folders[0];
        folder.IconStyle = FolderArt.Own;
        var file = Path.Combine(directory, "colours.ico");
        foreach (var largeFirst in new[] { false, true })
        {
            var images = new[] { (16, Colors.Red), (32, Colors.Lime), (48, Colors.Blue), (256, Colors.White) }.Select(one => Of(one.Item1, (_, _) => one.Item2));
            File.WriteAllBytes(file, FolderArt.IconFile((largeFirst ? images.Reverse() : images).ToList()));
            Check(FolderArt.Choose(store, folder, file), "an icon file is taken in");
            foreach (var (size, colour) in new[] { (16, Colors.Red), (20, Colors.Lime), (24, Colors.Lime), (32, Colors.Lime), (36, Colors.Blue), (48, Colors.Blue), (64, Colors.White), (256, Colors.White) })
                Check(Only(FolderArt.Draw(store, folder, size), colour), $"at {size} it shows the image drawn for that size, or the next larger");
        }
        // The same in the pin's own file, by Windows' reading.
        var icon = ShellInterop.ReadShortcut(Pins.Write(store, folder).Shortcut)!.IconPath;
        Check(Only(ShellInterop.IconIn(icon, 0, 16)!, Colors.Red) && Only(ShellInterop.IconIn(icon, 0, 24)!, Colors.Lime) &&
              Only(ShellInterop.IconIn(icon, 0, 36)!, Colors.Blue) && Only(ShellInterop.IconIn(icon, 0, 256)!, Colors.White), "and so does the taskbar");

        // One without a large image is not blown up and made small again.
        static Color Board(int x, int y) => (x + y) % 2 == 0 ? Colors.Black : Colors.White;
        File.WriteAllBytes(file, FolderArt.IconFile([Of(48, Board)]));
        Check(FolderArt.Choose(store, folder, file) && PixelsOf(FolderArt.Draw(store, folder, 48)).SequenceEqual(PixelsOf(Of(48, Board))), "an old icon stays as it is");
        var small = Path.Combine(directory, "small.png");
        ShellInterop.SavePng(Of(48, Board), small);
        Check(FolderArt.Choose(store, folder, small) && PixelsOf(FolderArt.Draw(store, folder, 48)).SequenceEqual(PixelsOf(Of(48, Board))), "and so does a small picture");

        // Every pixel counts when one is made smaller: a fine pattern comes out as an even grey.
        var fine = Path.Combine(directory, "fine.png");
        ShellInterop.SavePng(Of(256, Board), fine);
        Check(FolderArt.Choose(store, folder, fine), "a picture is taken in");
        foreach (var size in new[] { 16, 24, 30, 48, 72 })
            Check(Range(FolderArt.Draw(store, folder, size), 1) < 40, $"a picture made smaller keeps all of it, at {size}");
        var apps = With("Apps").Folders[0];
        for (var i = 0; i < 4; i++) apps.Items!.Add(new Node { Name = "One", Image = Of(96, Board) });
        foreach (var (size, from, to) in new[] { (24, 3, 11), (48, 6, 22) })
            Check(Range(new CroppedBitmap(FolderArt.Draw(store, apps, size), new System.Windows.Int32Rect(from, from, to - from, to - from)), 1) < 40,
                $"and so do the apps in a folder's picture, at {size}");

        // What Windows' own programs have: small images of their own, which are kept.
        var program = Path.Combine(Environment.SystemDirectory, "cmd.exe");
        var sides = ShellInterop.ImagesOf(program, 0).Select(image => image.PixelWidth).ToList();
        Check(sides.Contains(16) && sides.Contains(32) && sides.Contains(48) && sides.Contains(256), $"a program's icon is kept with all its images: {string.Join(", ", sides)}");
        Check(FolderArt.Choose(store, folder, program, 0), "a program's icon is taken in");
        foreach (var size in sides)
            Check(PixelsOf(FolderArt.Draw(store, folder, size)).Zip(PixelsOf(ShellInterop.IconIn(program, 0, size)!)).All(p => Math.Abs(p.First - p.Second) < 3), $"and shows as Windows shows it, at {size}");
        Check(ShellInterop.ImagesOf(Path.Combine(Environment.SystemDirectory, "shell32.dll"), 3).Count > 3, "so is one of a library's");
        var link = Path.Combine(directory, "Program.lnk");
        ShellInterop.WriteShortcut(link, program, "", "", "Tbf.Test", "");
        var chosen = folder.Picture;
        Check(FolderArt.Choose(store, folder, link) && folder.Picture == chosen, "and that of a shortcut is its program's");
        Check(!FolderArt.Choose(store, folder, program, 500) && folder.Picture == chosen, "one that is not there changes nothing");
        File.WriteAllBytes(file, [0, 0, 1, 0, 9, 0, 16, 16]);
        Check(!Throws(() => FolderArt.Choose(store, folder, file)), "a file cut short is not an error");

        // Kept while a folder has it.
        var config = With("Tidy");
        FolderArt.Choose(store, config.Folders[0], program, 0);
        File.WriteAllBytes(Path.Combine(store.IconDirectory, "picture-0.ico"), [0]);
        Library.Tidy(store, config);
        Check(File.Exists(Path.Combine(store.IconDirectory, config.Folders[0].Picture!)) && !File.Exists(Path.Combine(store.IconDirectory, "picture-0.ico")),
            "an icon goes when nothing uses it, and not before");
        Directory.Delete(directory, true);
    }

    // What a folder's picture has on it: what Settings says, unless the folder says otherwise (issue 5).
    static void SignsOnPictures()
    {
        var directory = Fresh();
        Pins.Pinned = Path.Combine(directory, "taskbar");
        Directory.CreateDirectory(Pins.Pinned);
        var store = new Store(Path.Combine(directory, "data"));
        static string PixelsOf(System.Windows.Media.ImageSource source)
        {
            var picture = (BitmapSource)source;
            var pixels = new byte[picture.PixelWidth * picture.PixelHeight * 4];
            picture.CopyPixels(pixels, picture.PixelWidth * 4, 0);
            return Convert.ToHexString(pixels);
        }
        var config = With("Work Files", "Other");
        var (folder, other) = (config.Folders[0], config.Folders[1]);
        folder.IconStyle = other.IconStyle = FolderArt.Initials;
        string Now(Node of, int size = 24) => PixelsOf(FolderArt.Draw(store, of, size));
        string Of(string? overlay, int size = 24, string? color = null, int? width = null) =>
            PixelsOf(FolderArt.Draw(store, folder, size, folder.IconStyle, overlay == null ? null : new(overlay, color, width)));
        string[] all = [FolderArt.FolderSign, FolderArt.ArrowSign, FolderArt.GridSign, FolderArt.Frame, FolderArt.Plate];

        store.Save(config);
        Check(!File.ReadAllText(store.ConfigPath).Contains("verlay"), "nothing is written of it until it is chosen");
        Check(Now(folder) == Of(null) && Of(null) == Of(FolderArt.Nothing), "as it comes there is nothing on a folder's picture");
        Check(Of("something newer") == Of(null), "nor for what this version does not know");
        foreach (var size in new[] { 16, 24, 30, 256 })
            Check(all.Select(one => Of(one, size)).Append(Of(null, size)).Distinct().Count() == all.Length + 1, $"each of them can be told from the others, at {size}");
        // Its colour and how wide its line is, for those that have them.
        foreach (var overlay in all)
        {
            Check((Of(overlay, color: "#EF4444") != Of(overlay)) == FolderArt.HasColor(overlay) && FolderArt.HasColor(overlay) == (overlay != FolderArt.FolderSign), $"{overlay} has a colour, if it is not the folder");
            Check(Of(overlay, color: "red") == Of(overlay) && Of(overlay, color: "#12345") == Of(overlay), "what is no colour is the usual one");
            var lines = Enumerable.Range(0, 7).Select(width => Of(overlay, 24, null, width)).ToList();
            Check(lines.Distinct().Count() == (FolderArt.Widths(overlay) is { } widths ? widths.Most - widths.Least + 1 : 1) &&
                  FolderArt.Widths(overlay) != null == overlay is FolderArt.Frame or FolderArt.Plate, $"{overlay} has as many widths as can be chosen");
            if (FolderArt.Widths(overlay) is { } has) Check(lines[has.Usual] == Of(overlay), "the usual one among them");
        }
        Check(FolderArt.Written(FolderArt.ColorOf(new(FolderArt.Frame, "#0a1b2c"))) == "#0A1B2C", "a colour is read as it is written");
        foreach (var overlay in all)
        {
            folder.Overlay = overlay;
            Check(Now(folder) == Of(overlay) && Now(other) == PixelsOf(FolderArt.Draw(store, other, 24, other.IconStyle, null)), "a folder has its own, and only that one");
        }

        // One for all, in Settings.
        folder.Overlay = null;
        config.Settings.FolderOverlay = FolderArt.Frame;
        var before = Pins.Write(store, folder);
        store.Save(config);
        Check(Now(folder) == Of(FolderArt.Frame), "what Settings says is on the folders that do not say");
        Check(Pins.Write(store, folder).Identity != before.Identity, "and on their pins, which are made anew");
        folder.Overlay = FolderArt.Nothing;
        Check(Now(folder) == Of(null), "a folder can have none all the same");
        folder.OwnOverlay = new(FolderArt.ArrowSign, "#F59E0B");
        config.Settings.UsualOverlay = new(FolderArt.Frame, "#3B82F6", 4);
        store.Save(config);
        Check(Now(folder) == Of(FolderArt.ArrowSign, color: "#F59E0B"), "or another, in another colour");
        Check(Now(other) == PixelsOf(FolderArt.Draw(store, other, 24, other.IconStyle, new(FolderArt.Frame, "#3B82F6", 4))), "while the others have colour and width from Settings");
        var later = new Store(store.Directory);
        var read = later.Load();
        Check(later.UsualOverlay == new OverlayLook(FolderArt.Frame, "#3B82F6", 4) && read.Settings.UsualOverlay == later.UsualOverlay &&
              read.Folders[0].OwnOverlay == new OverlayLook(FolderArt.ArrowSign, "#F59E0B") && read.Folders[1].OwnOverlay == null,
            "both are there the next time");
        Check(PixelsOf(FolderArt.Draw(later, read.Folders[0], 24)) == Now(folder) && PixelsOf(FolderArt.Draw(later, read.Folders[1], 24)) == Now(other), "and on the pictures");
        config.Settings.UsualOverlay = new(FolderArt.Nothing);
        store.Save(config);
        Check(Now(other) == PixelsOf(FolderArt.Draw(store, other, 24, other.IconStyle, null)), "taken off again, they are as before");

        // In the picture of the folder around it there is no room for one.
        var around = With("Around").Folders[0];
        around.Items!.Add(folder);
        folder.OwnOverlay = null;
        var plain = Now(around, 48);
        folder.Overlay = FolderArt.GridSign;
        Check(Now(around, 48) == plain, "inside another folder's picture it is left out");

        // To choose from, with the name as it is typed.
        var shown = new System.Windows.Controls.Image();
        shown.SetBinding(System.Windows.Controls.Image.SourceProperty, FolderArt.InitialsOf(folder, 72, new(FolderArt.GridSign)));
        Check(PixelsOf(shown.Source) == Of(FolderArt.GridSign, 72), "the one to choose is the one that comes");
        folder.Name = "Games";
        Check(PixelsOf(shown.Source) == Of(FolderArt.GridSign, 72), "with another name too");
        Directory.Delete(directory, true);
    }

    // The picture with the initials to choose from is that of the name as it is now.
    static void InitialsFollowTheName()
    {
        static byte[] Pixels(System.Windows.Controls.Image image)
        {
            var source = (System.Windows.Media.Imaging.BitmapSource)image.Source;
            var pixels = new byte[source.PixelWidth * source.PixelHeight * 4];
            source.CopyPixels(pixels, source.PixelWidth * 4, 0);
            return pixels;
        }
        var folder = Node.NewFolder("New folder");
        var shown = new System.Windows.Controls.Image();
        shown.SetBinding(System.Windows.Controls.Image.SourceProperty, FolderArt.InitialsOf(folder, 72));
        var before = Pixels(shown);
        folder.Name = "Games";
        var after = Pixels(shown);
        Check(!before.SequenceEqual(after), "another name, another picture, at once");
        folder.IconStyle = FolderArt.Initials;
        var drawn = new System.Windows.Controls.Image { Source = FolderArt.Draw(new Store(Fresh()), folder, 72) };
        Check(after.SequenceEqual(Pixels(drawn)), "the one the folder gets");
        folder.Name = "";
        Check(Pixels(shown).Length == after.Length, "a name that has been emptied has one too");
    }

    // The orders are named here and in the panel's code, whose side of it is in tests\unit.cpp.
    static void SizesAndOrders([System.Runtime.CompilerServices.CallerFilePath] string here = "")
    {
        var panel = File.ReadAllText(Path.Combine(Path.GetDirectoryName(here)!, @"..\..\src\shell\fill.h"));
        var known = System.Text.RegularExpressions.Regex.Match(panel, @"kFills\[\] = \{(.*?)\};").Groups[1].Value;
        Check(string.Join(", ", Fills.All.Select(one => $"L\"{one.Key}\"")) == known, "the panel knows the same orders");
        for (var i = 0; i < Fills.All.Length; i++)
            foreach (var turns in new[] { false, true })
                Check(Fills.Read(Fills.Written(i, turns), false) == (i, turns) && Fills.Read(Fills.Written(i, turns), true) == (i, turns), "each is read as it was written");
        Check(Fills.Read(null, false) == (0, false) && Fills.Read(null, true) == (1, false) && Fills.Read("sideways", false) == (0, false), "none is as one reads");

        var store = new Store(Fresh());
        var config = With("Work");
        store.Save(config);
        var text = File.ReadAllText(store.ConfigPath);
        Check(!text.Contains("sizing") && !text.Contains("exactSize") && !text.Contains("fill"), "nothing is written that has not been chosen");
        var inside = Node.NewFolder("Inside");
        (inside.Sizing, inside.MaxColumns, inside.MaxRows, inside.ExactSize, inside.Fill) = ("grid", 6, 2, true, Fills.Written(6, true));
        config.Folders[0].Items!.Add(inside);
        store.Save(config);
        var read = store.Load().Folders[0].Items![0];
        Check(read is { Sizing: "grid", MaxColumns: 6, MaxRows: 2, ExactSize: true, Fill: "up-right-turning" }, "a folder in another keeps its own size and order");
        Directory.Delete(store.Directory, true);
    }

    // What each file manager is started with; the opener's side of it is in tests\unit.cpp.
    static void FileManagersKnown()
    {
        var arke = FileManagers.For(@"D:\Tools\arke-0.15.0.exe");
        Check(arke is { Name: "Arke", Open: "\"%1\"" } && arke.Show!.Contains("%j") && FileManagers.IsKnown(arke), "one that is known, by its file's name");
        Check(FileManagers.For(@"C:\totalcmd\TOTALCMD64.EXE") is { Name: "Total Commander", Show: null }, "one that cannot be told to mark a file");
        var other = FileManagers.For(@"D:\Tools\filesorter.exe");
        Check(other is { Name: "filesorter", Open: "\"%1\"", Show: null } && !FileManagers.IsKnown(other), "one that is not gets the path");
        var explorer = FileManagers.For(Environment.ExpandEnvironmentVariables(@"%windir%\explorer.exe"));
        Check(explorer.Name == null && FileManagers.IsKnown(explorer), "File Explorer has a name of its own in each language");
        var offered = FileManagers.Offered([@"C:\b\doublecmd.exe", @"C:\x\notepad.exe", @"C:\a\arke.exe", @"C:\c\ARKE.exe"]);
        Check(string.Join(",", offered.Select(one => one.Program)) == @"C:\a\arke.exe,C:\b\doublecmd.exe", "each is offered once");

        var store = new Store(Fresh());
        var config = new Config();
        config.Settings.FileManager = arke;
        store.Save(config);
        var read = store.Load().Settings.FileManager;
        Check(read?.Name == "Arke" && read.Program == arke.Program && read.Show == arke.Show, "and is written down with all that starting it takes");
        config.Settings.FileManager = null;
        store.Save(config);
        Check(!File.ReadAllText(Path.Combine(store.Directory, "config.json")).Contains("fileManager"), "nothing is written when it is up to Windows");
        Directory.Delete(store.Directory, true);
    }

    // What is in the list of each pin, and of no pin that has gone.
    static void MenusOfThePins()
    {
        var directory = Fresh();
        var store = new Store(directory);
        var said = new List<string>();
        var refuse = false;
        PinMenus.Give = (identity, entries) => said.Add($"+{identity} {string.Join('/', entries.Select(entry => entry.Title))}");
        PinMenus.Take = identity => { if (refuse) throw new System.Runtime.InteropServices.COMException("no"); said.Add("-" + identity); };
        List<PinMenus.Pin> Live(params string[] identities) => identities.Select(identity => new PinMenus.Pin(identity, All: false, Asks: true)).ToList();
        string Kept(params PinMenus.Pin[] pins) { said.Clear(); PinMenus.Keep(store, pins); return string.Join(", ", said); }
        string Keep(params string[] identities) => Kept(Live(identities).ToArray());
        Check(Keep("a.1", "b.1") == "+a.1 Edit folder…, +b.1 Edit folder…", "each pin gets it");
        Check(Keep("a.1", "B.1") == "", "once");
        Check(Keep("a.2", "a.1", "b.1") == "+a.2 Edit folder…", "one that is being replaced keeps it until then");
        refuse = true;
        Check(Keep("a.2", "b.1") == "" && !PinMenus.Keep(store, Live("a.2", "b.1")), "what cannot be taken away now");
        refuse = false;
        Check(Keep("a.2", "b.1") == "-a.1", "is the next time");
        Check(Keep() == "-a.2, -b.1", "none is left when the folders go");
        Check(Keep() == "" && PinMenus.Keep(store, []), "and nothing is left to do then");
        Check(Keep("a.2") == "+a.2 Edit folder…", "one that comes back gets it again");
        var folder = new Node { Id = "x", Name = "Games", Kind = "folder", Items = new() };
        Check(Kept(new PinMenus.Pin("a.2", folder)) == "+a.2 Open everything in it…/Edit folder…", "a folder that is no longer live can be opened as a whole");
        folder.OpenAllUnasked = true;
        Check(Kept(new PinMenus.Pin("a.2", folder)) == "+a.2 Open everything in it/Edit folder…", "without the dots if it does not ask");
        Check(new PinMenus.Pin("a.2", folder).Entries()[0] is { Program: "TbfOpen.exe", Arguments: "--all \"a.2\"" }, "by the opener");
        folder.Live = "shell:Downloads";
        Check(Kept(new PinMenus.Pin("a.2", folder)) == "+a.2 Edit folder…", "and what is in a directory is not opened all at once");
        Directory.Delete(directory, true);
    }

    // Explorer makes the pins, on any Windows. Only where it does not, and Windows can ask, the user is asked.
    static void PinsWindowsAsksAbout()
    {
        var directory = Fresh();
        Pins.Pinned = Path.Combine(directory, "taskbar");
        Directory.CreateDirectory(Pins.Pinned);
        var store = new Store(Path.Combine(directory, "data"));
        var config = With("Apps", "AI");
        Node apps = config.Folders[0], ai = config.Folders[1];
        ai.Disabled = true;
        int asked = 0, questions = 0;
        TaskbarSync.Ask = (_, _, _) => ++asked > 0;
        TaskbarSync.Told = _ => (TaskbarSync.Outcome.Done, 0);
        var turn = new SemaphoreSlim(1);
        var answer = new TaskCompletionSource<TaskbarSync.Answer>();
        var identity = "";
        TaskbarSync.AskWindows = (id, _) =>
        {
            ++questions;
            identity = id;
            return answer.Task;
        };
        (List<Node> awaited, List<Node> unasked) Apply() => TaskbarSync.Apply(store, config, PinnedList.Pins()!);
        Task<TaskbarSync.Answer> Question(Node folder, bool wanted = true)
        {
            answer = new();
            return TaskbarSync.AskUser(store, folder, turn, () => Task.FromResult<IntPtr?>(wanted ? 1 : null));
        }
        // Explorer turns a pin down, at once.
        void Refuse(Node folder)
        {
            TaskbarSync.Forget(folder);
            TaskbarSync.Told = _ => (TaskbarSync.Outcome.Refused, 5);
            var (tried, _) = Apply();
            Check(tried.Contains(folder) && !TaskbarSync.WantsQuestion(folder), "Explorer comes first");
            Check(!TaskbarSync.Confirm(config, tried).Result && !TaskbarSync.Settle(config, all: false).Result, "and does not make it");
        }

        Check(!TaskbarSync.CanAsk(22631, 9999) && !TaskbarSync.CanAsk(26100, 6899) && !TaskbarSync.CanAsk(26200, 7704), "Windows without its updates of 2026 cannot ask");
        Check(TaskbarSync.CanAsk(26100, 7705) && TaskbarSync.CanAsk(26200, 8000) && TaskbarSync.CanAsk(26300, 1), "and with them it can");

        foreach (var can in new[] { false, true })
        {
            TaskbarSync.AsksForPins = can;
            asked = 0;
            var (late, _) = Apply();
            Check(late.SequenceEqual([apps]) && asked == 1 && !TaskbarSync.WantsQuestion(apps), "Explorer is asked, whether or not Windows can ask");
            var there = Task.Delay(2600).ContinueWith(_ => PinnedList.Now = [(Config.AppIdPrefix + apps.Id + ".1", "")]);
            Check(TaskbarSync.Confirm(config, late).Result && apps.Pinned == true && questions == 0 && !TaskbarSync.WantsQuestion(apps), "a pin that comes late is waited for, and nobody is asked");
            there.Wait();
            PinnedList.Now = [];
            apps.Pinned = null;
            TaskbarSync.Forget(apps);
        }

        TaskbarSync.AsksForPins = false;
        Refuse(apps);
        Check(!TaskbarSync.WantsQuestion(apps) && TaskbarSync.WhyNot(apps).What == TaskbarSync.Outcome.Refused, "where Windows cannot ask, that is how it is");

        TaskbarSync.AsksForPins = true;
        Refuse(apps);
        Check(TaskbarSync.WantsQuestion(apps) && !TaskbarSync.WantsQuestion(ai), "where it can, the user is to be asked now");
        asked = 0;
        Check(Apply().awaited.Count == 0 && asked == 0 && TaskbarSync.WantsQuestion(apps), "and Explorer not again");
        Check(!TaskbarSync.Unsettled && !TaskbarSync.Awaits(apps), "with nothing to wait for until then");
        var question = Question(apps);
        var kept = Pins.ShortcutOf(store, apps);
        Check(questions == 1 && identity.StartsWith(Config.AppIdPrefix + apps.Id) && TaskbarSync.Awaits(apps) && !TaskbarSync.WantsQuestion(apps), "Windows is asked, once");
        apps.Name = "Programs";
        Pins.Write(store, apps);
        Pins.RemoveStale(store, config);
        Check(File.Exists(kept) && Pins.ShortcutOf(store, apps) == kept, "a new name leaves the shortcut in question as it is");
        Check(Apply().awaited.Count == 0 && asked == 0 && !TaskbarSync.WantsQuestion(apps), "nor is it asked about again meanwhile");
        PinnedList.Now = [(identity, "")];
        answer.SetResult(TaskbarSync.Answer.Yes);
        Check(question.Result == TaskbarSync.Answer.Yes && !TaskbarSync.Awaits(apps) && TaskbarSync.WhyNot(apps).What == TaskbarSync.Outcome.Unknown, "with a yes it is there");
        Check(TaskbarSync.Notice(config, PinnedList.AppIds()!) && apps.Pinned == true, "and known to be");
        PinnedList.Now = [(identity, "old.lnk")];
        Apply();
        Pins.RemoveStale(store, config);
        Check(asked == 1 && !TaskbarSync.WantsQuestion(apps) && !File.Exists(kept) && Path.GetFileName(Pins.ShortcutOf(store, apps)) == "Programs.lnk",
            "then the new name is written, and Explorer puts it in the place of the old");

        ai.Disabled = null;
        Refuse(ai);
        Check(TaskbarSync.WantsQuestion(ai), "another");
        question = Question(ai);
        answer.SetResult(TaskbarSync.Answer.No);
        asked = 0;
        Check(question.Result == TaskbarSync.Answer.No && !TaskbarSync.Awaits(ai) && Apply().awaited.Count == 0 && !TaskbarSync.WantsQuestion(ai) && asked == 0, "a no is an answer: nothing more is tried");
        Refuse(ai);
        Check(TaskbarSync.WantsQuestion(ai), "until the user wants it");
        question = Question(ai);
        answer.SetResult(TaskbarSync.Answer.None);
        Check(question.Result == TaskbarSync.Answer.None && TaskbarSync.WhyNot(ai).What == TaskbarSync.Outcome.Unanswered && !TaskbarSync.WantsQuestion(ai), "nobody answers: that is the reason");

        // Not wanted any more when its turn comes.
        Refuse(ai);
        var before = questions;
        Check(Question(ai, wanted: false).Result == TaskbarSync.Answer.Unknown && questions == before && !TaskbarSync.Awaits(ai), "one not wanted any more is not asked about");

        // Windows cannot ask after all: what Explorer said is the reason, and it is not tried over and over.
        Refuse(ai);
        question = Question(ai);
        answer.SetResult(TaskbarSync.Answer.Unsupported);
        Check(question.Result == TaskbarSync.Answer.Unsupported && TaskbarSync.WhyNot(ai) == (TaskbarSync.Outcome.Refused, 5) && !TaskbarSync.WantsQuestion(ai), "Windows cannot ask after all: Explorer's reason stands");
        asked = 0;
        Check(Apply().awaited.Count == 0 && asked == 0 && questions == before + 1, "and nothing more is tried");

        // Explorer says that it is done, and there is no pin, as with its list since 24H2.
        TaskbarSync.Forget(ai);
        TaskbarSync.Told = _ => (TaskbarSync.Outcome.Done, 0);
        for (var again = true; again;)
        {
            Apply();
            again = TaskbarSync.Settle(config, all: false).Result;
        }
        Check(TaskbarSync.WhyNot(ai).What == TaskbarSync.Outcome.NotThere && TaskbarSync.WantsQuestion(ai), "a yes without a pin is no pin: the user is asked");
        TaskbarSync.Forget(ai);
        TaskbarSync.AsksForPins = false;
        TaskbarSync.Told = _ => default;
        PinnedList.Now = [];
        Directory.Delete(directory, true);
    }

    // Explorer says why a pin is not made: then nothing is waited for or asked again.
    static void PinsWithAReason()
    {
        var directory = Fresh();
        Pins.Pinned = Path.Combine(directory, "taskbar");
        Directory.CreateDirectory(Pins.Pinned);
        var store = new Store(Path.Combine(directory, "data"));
        var config = With("Apps");
        var apps = config.Folders[0];
        int asked = 0, looked = 0;
        var says = (TaskbarSync.Outcome.Waiting, 0);
        TaskbarSync.Ask = (_, _, _) => ++asked > 0;
        TaskbarSync.Told = _ =>
        {
            if (++looked == 3) says = (TaskbarSync.Outcome.Refused, unchecked((int)0x80070005));
            return says;
        };
        var watch = System.Diagnostics.Stopwatch.StartNew();
        var (awaited, _) = TaskbarSync.Apply(store, config, PinnedList.Pins()!);
        Check(!TaskbarSync.Confirm(config, awaited).Result && awaited.SequenceEqual([apps]), "a pin that is turned down has not come");
        Check(!TaskbarSync.Settle(config, all: false).Result && asked == 1 && !TaskbarSync.Awaits(apps), "it is not asked for again");
        Check(watch.ElapsedMilliseconds < 2000, $"and that is known soon ({watch.ElapsedMilliseconds} ms)");
        Check(TaskbarSync.WhyNot(apps) == (TaskbarSync.Outcome.Refused, unchecked((int)0x80070005)), "with the reason");
        Check(Pins.ShortcutOf(store, apps) is { } file && File.Exists(file), "there is a shortcut to pin by hand");

        // Told that it was made, and it is nowhere: also a reason.
        TaskbarSync.Forget(apps);
        Check(TaskbarSync.WhyNot(apps).What == TaskbarSync.Outcome.Unknown, "asked for anew, the old reason counts no more");
        TaskbarSync.Told = _ => (TaskbarSync.Outcome.Done, 0);
        for (var again = true; again;)
        {
            TaskbarSync.Apply(store, config, PinnedList.Pins()!);
            again = TaskbarSync.Settle(config, all: false).Result;
        }
        Check(asked == 4 && TaskbarSync.WhyNot(apps).What == TaskbarSync.Outcome.NotThere, "made, and yet not there");
        Check(TaskbarSync.NumberOf("TaskbarFolders.Folder.6C8FA91b25e5.0a23cf57").ToInt64() == -3597649989441720726, "a folder's number, as Explorer has it");
        TaskbarSync.Told = _ => default;
        Directory.Delete(directory, true);
    }

    static void TheLog()
    {
        var directory = Fresh();
        var store = new Store(directory);
        Logbook.Use(store);
        Logbook.Write("not kept");
        Check(!Logbook.On && !Logbook.Any, "no log is kept unless it is switched on");
        Logbook.On = true;
        var home = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
        Logbook.Write($"one\ntwo at {home.ToUpperInvariant()}\\there");
        var lines = File.ReadAllLines(Logbook.FilePath);
        Check(lines.Length == 2 && lines[0].EndsWith(" one") && lines[1].EndsWith(@"two at %USERPROFILE%\there"), "a line for each, without the user's name");
        // Several at once: none is written over another.
        Parallel.For(0, 200, i => Logbook.Write($"line {i}."));
        lines = File.ReadAllLines(Logbook.FilePath);
        Check(lines.Length == 202 && Enumerable.Range(0, 200).All(i => lines.Count(line => line.EndsWith($" line {i}.")) == 1), "all lines are there");
        Logbook.Report(store, With("Apps"));
        var said = File.ReadAllText(Logbook.FilePath);
        Check(!said.Contains("Taskbar.dll: MISSING") && System.Text.RegularExpressions.Regex.IsMatch(said, @"Taskbar\.dll: [0-9A-F]+ [0-9A-F]+, .* bytes"),
            "Windows' taskbar is looked for where it is");
        Check(said.Contains("build ") && said.Contains("antivirus: ") && said.Contains("Apps, ") && !said.Contains(home, StringComparison.OrdinalIgnoreCase),
            "what this computer is like");
        File.WriteAllBytes(Logbook.FilePath, new byte[(4 << 20) + 1]);
        Logbook.Write("begun anew");
        Check(new FileInfo(Logbook.FilePath).Length < 100 && Logbook.Any, "it does not grow without end");
        Logbook.On = false;
        Logbook.Delete();
        Logbook.Write("not kept");
        Check(!Logbook.Any, "and it can be deleted");
        Logbook.Use(new Store(Fresh()));
        Directory.Delete(directory, true);
    }

    [STAThread]
    static int Main()
    {
        TaskbarSync.AsksForPins = false;  // whatever this runs on: one test is about where it does
        PinMenus.Give = (_, _) => { };  // else this computer's user would get those of the test's folders
        PinMenus.Take = _ => { };
        Places();
        OnTheDock();
        PinsThatDoNotCome();
        PicturesThatLookTheSame();
        PicturesAsSharpAsTheyCome();
        SignsOnPictures();
        InitialsFollowTheName();
        MenusOfThePins();
        SizesAndOrders();
        FileManagersKnown();
        PinsWithAReason();
        PinsWindowsAsksAbout();
        TheLog();
        Speaking();
        Meanwhile();
        Saving();
        Recovering();
        Addresses();
        Drops();
        AppPictures();
        Pictures();
        Targets();
        OneWindow();
        Console.WriteLine(failed == 0 ? "all checks passed" : $"{failed} check(s) failed");
        return failed == 0 ? 0 : 1;
    }
}
