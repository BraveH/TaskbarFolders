// Is there a newer release on GitHub than this one? The editor asks when it starts (unless told not
// to) and when the user says so. It never downloads or runs anything: it offers the release's page.
using System.IO;
using System.Net;
using System.Net.Http;
using System.Reflection;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace TbfSettings;

public static partial class Updates
{
    public const string Repository = "BraveH/TaskbarFolders";

    public enum Kind { UpToDate, Newer, NothingPublished, CouldNotCheck }

    public sealed record Result(Kind Kind, string? Tag = null)
    {
        // Built here from a checked tag, never taken from the answer: only this page is ever opened.
        public string Page => Tag == null
            ? $"https://github.com/{Repository}/releases"
            : $"https://github.com/{Repository}/releases/tag/{Tag}";
    }

    sealed record Remembered(string? ETag, string? Tag);

    public static Version Current { get; } =
        Parse(Assembly.GetExecutingAssembly().GetName().Version?.ToString(3) ?? "0.0.0") ?? new Version(0, 0, 0);

    // For tries against a server of one's own.
    static string Api => Environment.GetEnvironmentVariable("TBF_UPDATE_API") ?? "https://api.github.com";
    static string Web => Environment.GetEnvironmentVariable("TBF_UPDATE_WEB") ?? "https://github.com";

    [GeneratedRegex(@"^v?\d{1,5}(\.\d{1,5}){1,3}$")]
    private static partial Regex TagShape();

    static Version? Parse(string tag) =>
        TagShape().IsMatch(tag) && Version.TryParse(tag.TrimStart('v'), out var version)
            ? new Version(version.Major, version.Minor, Math.Max(0, version.Build))
            : null;

    static Result Compare(string? tag) =>
        tag == null || Parse(tag) is not { } latest ? new(Kind.CouldNotCheck)
        : latest > Current ? new(Kind.Newer, tag)
        : new(Kind.UpToDate, tag);

    public static async Task<Result> Check(string dataDirectory)
    {
        var memory = Path.Combine(dataDirectory, "updates.json");
        try
        {
            using var handler = new HttpClientHandler { AllowAutoRedirect = false };
            using var client = new HttpClient(handler) { Timeout = TimeSpan.FromSeconds(15) };
            client.DefaultRequestHeaders.UserAgent.ParseAdd("TaskbarFolders");

            // Asking with what was heard last time costs nothing against GitHub's limit when nothing changed.
            var before = Read(memory);
            using var request = new HttpRequestMessage(HttpMethod.Get, $"{Api}/repos/{Repository}/releases/latest");
            request.Headers.Accept.ParseAdd("application/vnd.github+json");
            if (before?.ETag != null && before.Tag != null) request.Headers.TryAddWithoutValidation("If-None-Match", before.ETag);
            using var response = await client.SendAsync(request);

            if (response.StatusCode == HttpStatusCode.NotModified) return Compare(before?.Tag);
            if (response.StatusCode == HttpStatusCode.NotFound) return new(Kind.NothingPublished);
            if (response.StatusCode is HttpStatusCode.Forbidden or HttpStatusCode.TooManyRequests) return await FromRedirect(client);
            if (!response.IsSuccessStatusCode) return new(Kind.CouldNotCheck);
            using var answer = JsonDocument.Parse(await response.Content.ReadAsStringAsync());
            var tag = answer.RootElement.TryGetProperty("tag_name", out var name) ? name.GetString() : null;
            var result = Compare(tag);
            if (result.Kind != Kind.CouldNotCheck) Write(memory, new(response.Headers.ETag?.ToString(), tag));
            return result;
        }
        catch (Exception e) when (e is HttpRequestException or TaskCanceledException or JsonException or InvalidOperationException
                                      or UriFormatException or IOException or UnauthorizedAccessException)
        {
            return new(Kind.CouldNotCheck);
        }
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

    static void Write(string file, Remembered remembered)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(file)!);
        File.WriteAllText(file, JsonSerializer.Serialize(remembered));
    }

    public static string Describe(Result result) => result.Kind switch
    {
        Kind.Newer => $"Version {result.Tag!.TrimStart('v')} is available.",
        Kind.UpToDate => "This is the latest version.",
        Kind.NothingPublished => "No release has been published yet.",
        _ => "Could not reach GitHub to check. Try again later.",
    };
}
