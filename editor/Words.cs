// What this program says, in the user's language. The English is written where it is said and is the key to
// the others: languages\<code>.json, "settings", which are built in. The panel reads the same files
// (src\common\words.h), and languages\README.md says what is in one. What has no translation is said in
// English, and so is everything in the reports the command line writes.
using System.Globalization;
using System.IO;
using System.Text.Json;
using System.Windows;
using System.Windows.Markup;

namespace TbfSettings;

public static class Words
{
    public sealed record Language(string Code, string Name);

    const string Prefix = "languages.";
    static Dictionary<string, string>? texts;
    static Plurals plurals = Plurals.English;
    public static string Code { get; private set; } = "en";
    public static FlowDirection Direction { get; private set; } = FlowDirection.LeftToRight;
    public static CultureInfo Culture { get; private set; } = CultureInfo.GetCultureInfo("en");

    // English and what there is besides, each by its own name for itself.
    public static IReadOnlyList<Language> All { get; } = Read();

    static List<Language> Read()
    {
        var all = new List<Language> { new("en", "English") };
        foreach (var name in typeof(Words).Assembly.GetManifestResourceNames().Where(name => name.StartsWith(Prefix)).Order())
            using (var json = Open(name)) all.Add(new(name[Prefix.Length..^".json".Length], json.RootElement.GetProperty("name").GetString()!));
        return all;
    }

    static JsonDocument Open(string name)
    {
        using var stream = typeof(Words).Assembly.GetManifestResourceStream(name)!;
        return JsonDocument.Parse(stream);
    }

    // The one for a language as Windows names it: its own, or that of what it is a kind of. "ar-SA" is "ar",
    // and "zh-TW" is "zh-Hant". As src\common\words.cpp finds it.
    static Language? Find(string code)
    {
        for (; code != ""; code = Wider(code))
            if (All.FirstOrDefault(known => known.Code.Equals(code, StringComparison.OrdinalIgnoreCase)) is { } found) return found;
        return null;
    }

    static string Wider(string code)
    {
        try { return CultureInfo.GetCultureInfo(code).Parent.Name; }
        catch (CultureNotFoundException) { return code.LastIndexOf('-') is > 0 and var end ? code[..end] : ""; }
    }

    // A code such as "ar", or nothing for the language Windows is shown in.
    public static void Use(string? language)
    {
        texts = null;
        plurals = Plurals.English;
        Code = "en";
        Direction = FlowDirection.LeftToRight;
        Culture = CultureInfo.GetCultureInfo("en");
        if (Find(string.IsNullOrEmpty(language) ? CultureInfo.CurrentUICulture.Name : language) is not { } found || found.Code == "en") return;
        using var json = Open(Prefix + found.Code + ".json");
        var said = json.RootElement;
        texts = said.GetProperty("settings").EnumerateObject().Where(text => text.Value.GetString() != "")  // not translated yet
            .ToDictionary(text => text.Name, text => text.Value.GetString()!);
        plurals = new(said.GetProperty("plurals").GetString()!);
        Code = found.Code;
        if (said.GetProperty("rightToLeft").GetBoolean()) Direction = FlowDirection.RightToLeft;
        Culture = CultureInfo.GetCultureInfo(found.Code);
    }

    public static string T(string english) => texts != null && texts.TryGetValue(english, out var said) ? said : english;

    // With {0}, {1} filled in.
    public static string T(string english, params object?[] parts) => string.Format(CultureInfo.CurrentCulture, T(english), parts);

    // A text that depends on a number, its {0}. English has a form for one and a form for the rest, apart by a
    // bar; a translation has as many as its language does.
    public static string Count(string english, int number, params object?[] more)
    {
        var said = T(english);
        var forms = said.Split('|');
        var form = Math.Min((said == english ? Plurals.English : plurals).Of(number), forms.Length - 1);
        return string.Format(CultureInfo.CurrentCulture, forms[form], [number, .. more]);
    }

    // Which form a number takes in the language in use.
    public static int FormOf(int number) => plurals.Of(number);
}

// The same in XAML: Header="{l:T 'New folder'}".
[MarkupExtensionReturnType(typeof(string))]
public sealed class TExtension(string english) : MarkupExtension
{
    public override object ProvideValue(IServiceProvider services) => Words.T(english);
}
