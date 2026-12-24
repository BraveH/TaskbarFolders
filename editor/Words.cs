// What this program says, in the user's language. The English is written where it is said and is the key to
// the others: languages\<code>.json, "settings", which are built in. The panel reads the same files
// (src\common\words.h). What has no translation is said in English, and so is everything in the reports the
// command line writes.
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
    public static string Code { get; private set; } = "en";
    public static FlowDirection Direction { get; private set; } = FlowDirection.LeftToRight;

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

    // A code such as "ar", or nothing for the language Windows is shown in.
    public static void Use(string? language)
    {
        var wanted = string.IsNullOrEmpty(language) ? CultureInfo.InstalledUICulture.TwoLetterISOLanguageName : language;
        if (string.IsNullOrEmpty(language)) wanted = CultureInfo.CurrentUICulture.TwoLetterISOLanguageName;
        texts = null;
        Code = "en";
        Direction = FlowDirection.LeftToRight;
        if (All.FirstOrDefault(known => known.Code == wanted) is not { } found || found.Code == "en") return;
        using var json = Open(Prefix + found.Code + ".json");
        texts = json.RootElement.GetProperty("settings").EnumerateObject().ToDictionary(text => text.Name, text => text.Value.GetString()!);
        Code = found.Code;
        if (json.RootElement.GetProperty("rightToLeft").GetBoolean()) Direction = FlowDirection.RightToLeft;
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
        var form = Math.Min(FormOf(said == english ? "en" : Code, number), forms.Length - 1);
        return string.Format(CultureInfo.CurrentCulture, forms[form], [number, .. more]);
    }

    // As src\common\words.cpp has it.
    public static int FormOf(string language, int number)
    {
        if (language != "ar") return number == 1 ? 0 : 1;
        if (number is >= 0 and <= 2) return number;
        return (number % 100) switch { >= 3 and <= 10 => 3, >= 11 => 4, _ => 5 };
    }
}

// The same in XAML: Header="{l:T 'New folder'}".
[MarkupExtensionReturnType(typeof(string))]
public sealed class TExtension(string english) : MarkupExtension
{
    public override object ProvideValue(IServiceProvider services) => Words.T(english);
}
