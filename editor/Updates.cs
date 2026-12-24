// Is there a newer release on GitHub than this one, and if so, put it in place of this copy.
//
// The editor asks when it starts (unless told not to) and when the user says so. Updating, which the
// user starts with one click, goes the way PhotoCraft's updater goes on Windows:
//   1. the release's installer is downloaded (its address is built here from the checked tag, never
//      taken from an answer),
//   2. it is checked against the SHA-256 the release publishes (GitHub's digest of the file, else the
//      release's SHA256SUMS.txt; with neither, nothing is installed), and then that it is a Taskbar
//      Folders installer of that version,
//   3. a waiter outside the install folder (cmd.exe from Windows) runs it with a progress bar and no
//      restart, and opens Settings again when it is done, whether it worked or not. The installer
//      closes Settings and the helpers itself, takes the panel out of Explorer and puts it back.
//   4. Settings, opened again, compares its version with what was being installed and says which.
// As PhotoCraft does, a code-signed copy also wants the new installer signed by the same publisher;
// while the builds are unsigned the checksum is the check. A copy that is not the installed one (a
// build folder, tests) offers the release's page instead.
using System.Diagnostics;
using System.IO;
using System.Net;
using System.Net.Http;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using static TbfSettings.Words;

namespace TbfSettings;

public static partial class Updates
{
    public const string Repository = "BraveH/TaskbarFolders";

    public enum Kind { UpToDate, Newer, NothingPublished, CouldNotCheck }

    // Sha256: GitHub's digest of the release's installer, when the answer carried one.
    public sealed record Result(Kind Kind, string? Tag = null, string? Sha256 = null)
    {
        // Built here from a checked tag, never taken from the answer: only this page is ever opened.
        public string Page => Tag == null
            ? $"https://github.com/{Repository}/releases"
            : $"https://github.com/{Repository}/releases/tag/{Tag}";

        public string? Version => Tag?.TrimStart('v');
    }

    // Why an update did not go ahead, in words for the window.
    public sealed class Failed(string message) : Exception(T(message));

    sealed record Remembered(string? ETag, string? Tag, string? Sha256 = null);

    public static Version Current { get; } =
        Parse(Assembly.GetExecutingAssembly().GetName().Version?.ToString(3) ?? "0.0.0") ?? new Version(0, 0, 0);

    // Only a build for tests\updates.ps1 can be told to ask a stand-in, or to pretend about itself. In
    // every other build these are fixed: an environment variable must not choose what gets installed.
    // (The prefix is written only here, so that tools\New-Release.ps1 can tell the two builds apart.)
#if UPDATE_TESTS
    static string? ForTests(string setting) =>
        Environment.GetEnvironmentVariable("TBF_UPDATE_" + setting) is { Length: > 0 } value ? value : null;
#else
    static string? ForTests(string setting) => null;
#endif
    static string Api => ForTests("API") ?? "https://api.github.com";
    static string Web => ForTests("WEB") ?? "https://github.com";

    // [0-9] and \z, not \d and $: those let through other scripts' digits and a last line break, and a
    // tag goes into an address and into file names.
    [GeneratedRegex(@"^v?[0-9]{1,5}(\.[0-9]{1,5}){1,3}\z")]
    private static partial Regex TagShape();

    [GeneratedRegex(@"^[0-9a-f]{64}\z")]
    private static partial Regex Sha256Shape();

    static Version? Parse(string tag) =>
        TagShape().IsMatch(tag) && System.Version.TryParse(tag.TrimStart('v'), out var version)
            ? new Version(version.Major, version.Minor, Math.Max(0, version.Build))
            : null;

    static Result Compare(string? tag, string? sha256 = null) =>
        tag == null || Parse(tag) is not { } latest ? new(Kind.CouldNotCheck)
        : latest > Current ? new(Kind.Newer, tag, sha256)
        : new(Kind.UpToDate, tag);

    // What tools\New-Release.ps1 names the installer it puts on a release.
    public static string InstallerName(string tag) => $"TaskbarFolders-{tag.TrimStart('v')}-x64.msi";

    static string ReleaseFile(string tag, string name) => $"{Web}/{Repository}/releases/download/{tag}/{name}";

    // ---- is there a newer one --------------------------------------------------------------

    public static async Task<Result> Check(string dataDirectory)
    {
        var memory = Path.Combine(dataDirectory, "updates.json");
        try
        {
            using var handler = new HttpClientHandler { AllowAutoRedirect = false };
            using var client = new HttpClient(handler) { Timeout = TimeSpan.FromSeconds(15), MaxResponseContentBufferSize = 4 << 20 };
            client.DefaultRequestHeaders.UserAgent.ParseAdd("TaskbarFolders");

            // Asking with what was heard last time costs nothing against GitHub's limit when nothing changed.
            var before = Read(memory);
            using var request = new HttpRequestMessage(HttpMethod.Get, $"{Api}/repos/{Repository}/releases/latest");
            request.Headers.Accept.ParseAdd("application/vnd.github+json");
            if (before?.ETag != null && before.Tag != null) request.Headers.TryAddWithoutValidation("If-None-Match", before.ETag);
            using var response = await client.SendAsync(request);

            if (response.StatusCode == HttpStatusCode.NotModified) return Compare(before?.Tag, before?.Sha256);
            if (response.StatusCode == HttpStatusCode.NotFound) return new(Kind.NothingPublished);
            if (response.StatusCode is HttpStatusCode.Forbidden or HttpStatusCode.TooManyRequests) return await FromRedirect(client);
            if (!response.IsSuccessStatusCode) return new(Kind.CouldNotCheck);
            using var answer = JsonDocument.Parse(await response.Content.ReadAsStringAsync());
            var tag = answer.RootElement.TryGetProperty("tag_name", out var name) ? name.GetString() : null;
            var sha256 = tag == null ? null : Digest(answer.RootElement, InstallerName(tag));
            var result = Compare(tag, sha256);
            if (result.Kind != Kind.CouldNotCheck) Write(memory, new Remembered(response.Headers.ETag?.ToString(), tag, sha256));
            return result;
        }
        catch (Exception e) when (e is HttpRequestException or TaskCanceledException or JsonException or InvalidOperationException
                                      or UriFormatException or IOException or UnauthorizedAccessException)
        {
            return new(Kind.CouldNotCheck);
        }
    }

    // GitHub's "sha256:<hex>" for the release file of that exact name, if it gives one.
    static string? Digest(JsonElement release, string file)
    {
        if (!release.TryGetProperty("assets", out var assets) || assets.ValueKind != JsonValueKind.Array) return null;
        foreach (var asset in assets.EnumerateArray())
        {
            if (asset.ValueKind != JsonValueKind.Object || !asset.TryGetProperty("name", out var name) || name.GetString() != file) continue;
            if (!asset.TryGetProperty("digest", out var digest) || digest.ValueKind != JsonValueKind.String) return null;
            var text = digest.GetString()!;
            if (!text.StartsWith("sha256:", StringComparison.OrdinalIgnoreCase)) return null;
            var hex = text[7..].ToLowerInvariant();
            return Sha256Shape().IsMatch(hex) ? hex : null;
        }
        return null;
    }

    // Over the API's limit: the web page for the latest release says which it is by where it sends one.
    static async Task<Result> FromRedirect(HttpClient client)
    {
        using var response = await client.GetAsync($"{Web}/{Repository}/releases/latest", HttpCompletionOption.ResponseHeadersRead);
        var to = response.Headers.Location?.ToString();
        var at = to?.LastIndexOf("/tag/", StringComparison.Ordinal) ?? -1;
        return at < 0 ? new(Kind.CouldNotCheck) : Compare(to![(at + 5)..]);
    }

    static Remembered? Read(string file)
    {
        try { return File.Exists(file) ? JsonSerializer.Deserialize<Remembered>(File.ReadAllText(file)) : null; }
        catch (Exception e) when (e is IOException or JsonException or UnauthorizedAccessException) { return null; }
    }

    static void Write<T>(string file, T value)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(file)!);
        File.WriteAllText(file, JsonSerializer.Serialize(value));
    }

    public static string Describe(Result result) => result.Kind switch
    {
        Kind.Newer => T("Version {0} is available.", result.Version),
        Kind.UpToDate => "This is the latest version.",
        Kind.NothingPublished => "No release has been published yet.",
        _ => "Could not reach GitHub to check. Try again later.",
    };

    // ---- can this copy put a newer one in its place -----------------------------------------

    // Where the installer puts the programs (INSTALLFOLDER in installer\TaskbarFolders.wxs).
    public static string InstalledFolder { get; } = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Programs", "TaskbarFolders");

    // This copy is the one the installer put there, and Windows Installer knows of it. A build folder or
    // a test run gets the release's page instead.
    public static bool CanUpdateItself =>
        ForTests("FOLDER") is { } pretend  // tests: be the copy in that folder
            ? SameFolder(AppContext.BaseDirectory, pretend) && Package.Installed()
            : SameFolder(AppContext.BaseDirectory, InstalledFolder) && Package.Installed();

    static bool SameFolder(string a, string b) =>
        string.Equals(Path.GetFullPath(a).TrimEnd('\\'), Path.GetFullPath(b).TrimEnd('\\'), StringComparison.OrdinalIgnoreCase);

    // ---- fetching and checking the installer ------------------------------------------------

    const long Largest = 64L << 20;  // a release installer is about 1 MB

    static HttpClient DownloadClient()
    {
        // Release files are sent on from github.com to its file host: redirects are followed here, never
        // from https to http (.NET refuses that).
        var handler = new HttpClientHandler { AllowAutoRedirect = true, MaxAutomaticRedirections = 5 };
        // The limit is for what is read whole, the checksum list; the installer is streamed and counted.
        var client = new HttpClient(handler, disposeHandler: true) { Timeout = TimeSpan.FromMinutes(5), MaxResponseContentBufferSize = 1 << 20 };
        client.DefaultRequestHeaders.UserAgent.ParseAdd($"TaskbarFolders/{Current}");
        return client;
    }

    // The installer of `release`, downloaded into the data folder and checked; its path. Progress is the
    // share downloaded, or null while the size is unknown.
    public static async Task<string> Download(string dataDirectory, Result release, IProgress<double?>? progress,
                                              CancellationToken cancel)
    {
        if (release is not { Kind: Kind.Newer, Tag: { } tag } || Parse(tag) is not { } version)
            throw new Failed("there is no newer version to install");
        var name = InstallerName(tag);
        var folder = Path.Combine(dataDirectory, "updates");
        Directory.CreateDirectory(folder);
        var file = Path.Combine(folder, name);
        var part = file + ".part";
        try
        {
            using var client = DownloadClient();
            var expected = release.Sha256 ?? await PublishedSum(client, tag, name, cancel);

            // Kept from a try that did not finish installing: used again only if it still matches.
            if (File.Exists(file) && await Sha256Of(file, cancel) == expected)
            {
                Package.Check(file, version);
                CheckPublisher(file);
                return file;
            }

            using (var response = await client.GetAsync(ReleaseFile(tag, name), HttpCompletionOption.ResponseHeadersRead, cancel))
            {
                if (response.StatusCode == HttpStatusCode.NotFound) throw new Failed(T("the release has no {0}", name));
                if (!response.IsSuccessStatusCode) throw new Failed(T("GitHub answered {0} for the installer", (int)response.StatusCode));
                var size = response.Content.Headers.ContentLength;
                if (size > Largest) throw new Failed("the installer is far larger than it should be");
                await using var from = await response.Content.ReadAsStreamAsync(cancel);
                await using var to = new FileStream(part, FileMode.Create, FileAccess.Write, FileShare.None);
                var buffer = new byte[81920];
                long done = 0;
                progress?.Report(size > 0 ? 0 : null);
                for (int read; (read = await Next(from, buffer, cancel)) > 0;)
                {
                    done += read;
                    if (done > Largest) throw new Failed("the installer is far larger than it should be");
                    await to.WriteAsync(buffer.AsMemory(0, read), cancel);
                    progress?.Report(size > 0 ? Math.Min(1.0, (double)done / size.Value) : null);
                }
            }
            if (await Sha256Of(part, cancel) != expected)
                throw new Failed("the download does not match the checksum the release publishes, so it was not installed");
            Package.Check(part, version);
            File.Move(part, file, overwrite: true);  // under its own name before its signature is read
            try { CheckPublisher(file); }
            catch { TryDelete(file); throw; }
            return file;
        }
        catch (Exception e) when (e is HttpRequestException or IOException or UnauthorizedAccessException
                                      or TaskCanceledException && !cancel.IsCancellationRequested)
        {
            throw new Failed(e is HttpRequestException or TaskCanceledException
                ? "could not download it from GitHub. Try again later"
                : T("could not write the download ({0})", e.Message));
        }
        finally
        {
            TryDelete(part);  // gone once moved; otherwise half a file, or one that failed its checks
        }
    }

    // The client's own time limit ends with the headers, so each piece has one of its own: a connection that
    // has gone quiet is given up.
    static async Task<int> Next(Stream from, byte[] buffer, CancellationToken cancel)
    {
        using var patience = CancellationTokenSource.CreateLinkedTokenSource(cancel);
        patience.CancelAfter(TimeSpan.FromSeconds(30));
        try { return await from.ReadAsync(buffer, patience.Token); }
        catch (Exception e) when (e is IOException or OperationCanceledException && !cancel.IsCancellationRequested)
        {
            throw new Failed("the download stopped before it was complete. Check the connection and try again");
        }
    }

    // The installer's line in the release's SHA256SUMS.txt. A release without one is not installed.
    static async Task<string> PublishedSum(HttpClient client, string tag, string name, CancellationToken cancel)
    {
        using var response = await client.GetAsync(ReleaseFile(tag, "SHA256SUMS.txt"), cancel);
        if (response.StatusCode == HttpStatusCode.NotFound)
            throw new Failed("the release publishes no checksum for its installer, so it cannot be checked");
        if (!response.IsSuccessStatusCode) throw new Failed(T("GitHub answered {0} for the release's checksums", (int)response.StatusCode));
        var text = await response.Content.ReadAsStringAsync(cancel);
        foreach (var line in text.Split('\n'))
        {
            // "<hex>  <name>", or "<hex> *<name>" as sha256sum writes binary files
            var parts = line.Trim().Split(' ', 2, StringSplitOptions.TrimEntries);
            if (parts.Length == 2 && parts[1].TrimStart('*') == name && Sha256Shape().IsMatch(parts[0].ToLowerInvariant()))
                return parts[0].ToLowerInvariant();
        }
        throw new Failed("the release publishes no checksum for its installer, so it cannot be checked");
    }

    static async Task<string> Sha256Of(string file, CancellationToken cancel)
    {
        await using var stream = new FileStream(file, FileMode.Open, FileAccess.Read, FileShare.Read);
        return Convert.ToHexStringLower(await SHA256.HashDataAsync(stream, cancel));
    }

    // PhotoCraft's rule: a signed copy takes only an installer signed by the same publisher. A checksum
    // from the release proves the file is the one on the release, not who made the release. While these
    // builds are unsigned there is no publisher to compare with, and the checksum is the only check.
    static void CheckPublisher(string msi)
    {
        var running = ForTests("SIGNED_AS") ?? Environment.ProcessPath!;
        if (Signature.Publisher(running) is not { } mine) return;
        if (Signature.Publisher(msi) != mine)
            throw new Failed("the installer is not signed by the publisher of this copy, so it was not installed");
    }

    // ---- installing it ----------------------------------------------------------------------

    // Where the installer writes its log. Worked out from the version, never read from a file.
    static string LogFile(string dataDirectory, string version) =>
        Path.Combine(dataDirectory, "updates", $"install-{version.TrimStart('v')}.log");

    sealed record Pending(string From, string To, DateTime Started);

    static string Marker(string dataDirectory) => Path.Combine(dataDirectory, "updates", "pending.json");

    // Starts the installer and the waiter that opens Settings again; the caller then closes at once,
    // since the installer replaces its files. Nothing here waits for the installer.
    public static void Install(Store store, string msi, Result release)
    {
        var folder = Path.GetDirectoryName(msi)!;
        var log = LogFile(store.Directory, release.Version!);
        Write(Marker(store.Directory), new Pending(Current.ToString(3), release.Version!, DateTime.UtcNow));

        var system = Environment.GetFolderPath(Environment.SpecialFolder.System);
        var settings = Path.Combine(AppContext.BaseDirectory, "TbfSettings.exe");
        // The paths go in as variables, so that nothing in them (a space, an ampersand) is read as part of
        // the command. `start /wait`: cmd does not wait for a windowed program otherwise. Settings is
        // started whatever the installer's result, and says what came of it, from the same data (--data,
        // which only tests give) as the window that started the update, where the marker is.
        var info = new ProcessStartInfo(Path.Combine(system, "cmd.exe"))
        {
            // /d: no AutoRun. /v:off: a ! in a path stays a !, whatever the registry says.
            Arguments = "/d /v:off /s /c \"start \"\" /wait \"%TBF_MSIEXEC%\" /i \"%TBF_MSI%\" /passive /norestart /l*v \"%TBF_LOG%\"" +
                        " & start \"\" /d \"%TBF_HOME%\" \"%TBF_SETTINGS%\" --after-update" +
                        (store.IsDefault ? "" : " --data \"%TBF_DATA%\"") + "\"",
            UseShellExecute = false,
            CreateNoWindow = true,
            WorkingDirectory = folder,  // not the install folder, which the installer changes
        };
        info.Environment["TBF_MSIEXEC"] = Path.Combine(system, "msiexec.exe");
        info.Environment["TBF_MSI"] = msi;
        info.Environment["TBF_LOG"] = log;
        info.Environment["TBF_HOME"] = AppContext.BaseDirectory.TrimEnd('\\');
        info.Environment["TBF_SETTINGS"] = settings;
        info.Environment["TBF_DATA"] = store.Directory.TrimEnd('\\');  // a last \ would escape the closing quote
        try
        {
            using var waiter = Process.Start(info) ?? throw new Failed("Windows did not start the installer");
        }
        catch (System.ComponentModel.Win32Exception e)
        {
            File.Delete(Marker(store.Directory));
            throw new Failed(T("Windows did not start the installer ({0})", e.Message));
        }
    }

    public sealed record Outcome(bool Updated, string Text, string? Log);

    // What came of the last update, said once. `final`: Settings was opened by the waiter, after the
    // installer ended. Otherwise an update started a short while ago may still be installing, and is
    // left for the waiter's Settings to report.
    public static Outcome? TakeOutcome(string dataDirectory, bool final)
    {
        var marker = Marker(dataDirectory);
        Pending? pending;
        try { pending = File.Exists(marker) ? JsonSerializer.Deserialize<Pending>(File.ReadAllText(marker)) : null; }
        catch (Exception e) when (e is IOException or JsonException or UnauthorizedAccessException) { pending = null; }
        if (pending == null || Parse(pending.To) is not { } to) { TryDelete(marker); return null; }
        if (!final && DateTime.UtcNow - pending.Started < TimeSpan.FromMinutes(15) && Current < to) return null;
        TryDelete(marker);
        var log = LogFile(dataDirectory, pending.To);
        if (Current >= to)
        {
            // Done with: the installer and its log.
            foreach (var file in Directory.EnumerateFiles(Path.GetDirectoryName(marker)!, "TaskbarFolders-*.msi*")) TryDelete(file);
            TryDelete(log);
            return new(true, T("Updated to version {0}.", Current.ToString(3)), null);
        }
        return new(false, T("Version {0} did not install, and {1} is still in place.", pending.To, Current.ToString(3)),
                   File.Exists(log) ? log : null);
    }

    static void TryDelete(string file)
    {
        try { File.Delete(file); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }

    // ---- what Windows Installer says ---------------------------------------------------------

    static class Package
    {
        // The UpgradeCode of installer\TaskbarFolders.wxs: every version of Taskbar Folders has it.
        static readonly Guid UpgradeCode = new("F5EE001B-C44E-44F9-B0ED-A5AFDD95370D");

        // Windows Installer has a Taskbar Folders installed for this account.
        public static bool Installed()
        {
            var product = new StringBuilder(39);
            return MsiEnumRelatedProducts(UpgradeCode.ToString("B").ToUpperInvariant(), 0, 0, product) == 0;
        }

        // `msi` is an installer of Taskbar Folders, of that version.
        public static void Check(string msi, Version version)
        {
            if (MsiOpenDatabase(msi, IntPtr.Zero /* read only */, out var database) != 0)
                throw new Failed("the download is not an installer");
            try
            {
                var upgrade = Property(database, "UpgradeCode");
                if (!Guid.TryParse(upgrade, out var code) || code != UpgradeCode)
                    throw new Failed("the download is not a Taskbar Folders installer");
                var said = Property(database, "ProductVersion");
                if (said == null || !System.Version.TryParse(said, out var its) ||
                    new Version(its.Major, its.Minor, Math.Max(0, its.Build)) != version)
                    throw new Failed(T("the installer is for version {0}, not {1}", said, version));
            }
            finally { MsiCloseHandle(database); }
        }

        static string? Property(IntPtr database, string name)
        {
            if (MsiDatabaseOpenView(database, $"SELECT `Value` FROM `Property` WHERE `Property` = '{name}'", out var view) != 0) return null;
            try
            {
                if (MsiViewExecute(view, IntPtr.Zero) != 0 || MsiViewFetch(view, out var record) != 0) return null;
                try
                {
                    uint length = 0;
                    var empty = new StringBuilder(1);
                    MsiRecordGetString(record, 1, empty, ref length);  // asks for the length
                    var value = new StringBuilder((int)length + 1);
                    length++;
                    return MsiRecordGetString(record, 1, value, ref length) == 0 ? value.ToString() : null;
                }
                finally { MsiCloseHandle(record); }
            }
            finally { MsiCloseHandle(view); }
        }

        [DllImport("msi.dll", EntryPoint = "MsiEnumRelatedProductsW", CharSet = CharSet.Unicode)]
        static extern uint MsiEnumRelatedProducts(string upgradeCode, uint reserved, uint index, StringBuilder productCode);

        [DllImport("msi.dll", EntryPoint = "MsiOpenDatabaseW", CharSet = CharSet.Unicode)]
        static extern uint MsiOpenDatabase(string path, IntPtr persist, out IntPtr database);

        [DllImport("msi.dll", EntryPoint = "MsiDatabaseOpenViewW", CharSet = CharSet.Unicode)]
        static extern uint MsiDatabaseOpenView(IntPtr database, string query, out IntPtr view);

        [DllImport("msi.dll")]
        static extern uint MsiViewExecute(IntPtr view, IntPtr record);

        [DllImport("msi.dll")]
        static extern uint MsiViewFetch(IntPtr view, out IntPtr record);

        [DllImport("msi.dll", EntryPoint = "MsiRecordGetStringW", CharSet = CharSet.Unicode)]
        static extern uint MsiRecordGetString(IntPtr record, uint field, StringBuilder value, ref uint length);

        [DllImport("msi.dll")]
        static extern uint MsiCloseHandle(IntPtr handle);
    }
}
