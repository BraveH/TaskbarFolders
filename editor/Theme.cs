// The editor's colours: light or dark as Windows is set for apps, with the system's accent, made
// readable where it has to be (a black accent would vanish on a dark window). The styles that use
// them are in Theme.xaml.
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;
using Microsoft.Win32;

namespace TbfSettings;

public static class Theme
{
    public static bool Light { get; private set; }
    public static bool? Forced { get; set; }  // --theme, so both can be pictured

    static Color caption;

    [DllImport("dwmapi.dll")] static extern int DwmSetWindowAttribute(IntPtr window, int attribute, ref int value, int size);

    public static void Start()
    {
        Apply();
        SystemEvents.UserPreferenceChanged += Changed;
        Application.Current.Exit += (_, _) => SystemEvents.UserPreferenceChanged -= Changed;
    }

    static void Changed(object sender, UserPreferenceChangedEventArgs e) => Application.Current?.Dispatcher.BeginInvoke(() =>
    {
        Apply();
        foreach (Window window in Application.Current.Windows) TitleBar(window);
    });

    static void Apply()
    {
        Contrast_ = Forced == null && SystemParameters.HighContrast;
        if (Contrast_)
        {
            ApplyContrast();
            return;
        }
        Light = Forced ?? SystemLight();
        var window = Rgb(Light ? 0xF7F7F9u : 0x1B1B1Eu);
        var card = Rgb(Light ? 0xFFFFFFu : 0x242428u);
        var text = Rgb(Light ? 0x1A1A1Fu : 0xF2F2F5u);
        var accent = Readable(SystemAccent() ?? Rgb(Light ? 0x0F62D6u : 0x60A5FAu), card);
        caption = Rgb(Light ? 0xEFEFF2u : 0x151517u);

        Set("WindowBrush", window);
        Set("SidebarBrush", caption);
        Set("CardBrush", card);
        Set("InputBrush", Rgb(Light ? 0xFFFFFFu : 0x2C2C31u));
        Set("ControlBrush", Rgb(Light ? 0xFFFFFFu : 0x303036u));
        Set("MenuBrush", Rgb(Light ? 0xFFFFFFu : 0x2B2B30u));
        Set("StrokeBrush", Over(text, window, Light ? 0.11 : 0.10));
        Set("StrongStrokeBrush", Over(text, window, Light ? 0.28 : 0.26));
        Set("HoverBrush", With(text, Light ? 0.055 : 0.075));
        Set("PressedBrush", With(text, Light ? 0.10 : 0.12));
        Set("TextBrush", text);
        Set("MutedBrush", Over(text, window, Light ? 0.62 : 0.64));
        Set("AccentBrush", accent);
        Set("OnAccentBrush", Contrast(accent, Colors.White) >= Contrast(accent, Colors.Black) ? Colors.White : Colors.Black);
        Set("AccentSoftBrush", With(accent, Light ? 0.13 : 0.24));
        Set("DangerBrush", Rgb(Light ? 0xB3261Eu : 0xFF8A80u));
        Set("WarningBrush", Rgb(Light ? 0x92500Au : 0xF5B95Cu));
        Set("GoodBrush", Rgb(Light ? 0x1F8A4Cu : 0x4ADE80u));
    }

    static bool Contrast_;

    // One of Windows' contrast themes: the user's own colours and no others, at full strength.
    static void ApplyContrast()
    {
        Color window = SystemColors.WindowColor, text = SystemColors.WindowTextColor, chosen = SystemColors.HighlightColor;
        Light = Contrast(window, Colors.Black) > Contrast(window, Colors.White);
        foreach (var fill in new[] { "WindowBrush", "SidebarBrush", "CardBrush", "InputBrush", "ControlBrush", "MenuBrush" }) Set(fill, window);
        foreach (var ink in new[] { "TextBrush", "MutedBrush", "StrokeBrush", "StrongStrokeBrush", "DangerBrush", "WarningBrush", "GoodBrush" }) Set(ink, text);
        Set("AccentBrush", chosen);
        Set("OnAccentBrush", SystemColors.HighlightTextColor);
        Set("AccentSoftBrush", With(chosen, 0.35));
        Set("HoverBrush", With(chosen, 0.25));
        Set("PressedBrush", With(chosen, 0.40));
    }

    public static void TitleBar(Window window)
    {
        var handle = new WindowInteropHelper(window).Handle;
        if (handle == IntPtr.Zero) return;
        if (Contrast_)
        {
            var own = -1;  // DWMWA_COLOR_DEFAULT: Windows' own for the contrast theme
            DwmSetWindowAttribute(handle, 35, ref own, sizeof(int));
            return;
        }
        int dark = Light ? 0 : 1, color = caption.R | caption.G << 8 | caption.B << 16;
        // DWMWA_USE_IMMERSIVE_DARK_MODE, which had another number up to Windows 10 1909.
        DwmSetWindowAttribute(handle, Environment.OSVersion.Version.Build < 18985 ? 19 : 20, ref dark, sizeof(int));
        DwmSetWindowAttribute(handle, 35, ref color, sizeof(int));  // DWMWA_CAPTION_COLOR, Windows 11
    }

    static bool SystemLight() =>
        Registry.GetValue(@"HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize",
            "AppsUseLightTheme", 1) is not 0;

    // Windows keeps the accent's shades, lightest first; it uses a light one on dark and a dark one
    // on light. The colour itself is in the middle.
    static Color? SystemAccent() => AccentShade(Light ? 4 : 1);
    public static Color? WindowsAccent => AccentShade(3);

    static Color? AccentShade(int shade)
    {
        if (Registry.GetValue(@"HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Explorer\Accent",
                "AccentPalette", null) is not byte[] { Length: >= 32 } palette)
            return null;
        var at = shade * 4;
        return Color.FromRgb(palette[at], palette[at + 1], palette[at + 2]);
    }

    // Lightened or darkened until it stands out from what it is drawn on.
    static Color Readable(Color color, Color on)
    {
        var toward = Light ? Colors.Black : Colors.White;
        for (double amount = 0; amount <= 1; amount += 0.05)
        {
            var mixed = Over(toward, color, amount);
            if (Contrast(mixed, on) >= 3.2) return mixed;
        }
        return toward;
    }

    static double Contrast(Color a, Color b)
    {
        static double Part(byte value)
        {
            var c = value / 255.0;
            return c <= 0.04045 ? c / 12.92 : Math.Pow((c + 0.055) / 1.055, 2.4);
        }
        static double Luminance(Color c) => 0.2126 * Part(c.R) + 0.7152 * Part(c.G) + 0.0722 * Part(c.B);
        double x = Luminance(a), y = Luminance(b);
        return (Math.Max(x, y) + 0.05) / (Math.Min(x, y) + 0.05);
    }

    static Color Rgb(uint value) => Color.FromRgb((byte)(value >> 16), (byte)(value >> 8), (byte)value);
    static Color With(Color color, double alpha) => Color.FromArgb((byte)Math.Round(alpha * 255), color.R, color.G, color.B);

    static Color Over(Color top, Color under, double amount)
    {
        byte Mix(byte a, byte b) => (byte)Math.Round(a * amount + b * (1 - amount));
        return Color.FromRgb(Mix(top.R, under.R), Mix(top.G, under.G), Mix(top.B, under.B));
    }

    static void Set(string key, Color color)
    {
        var brush = new SolidColorBrush(color);
        brush.Freeze();
        Application.Current.Resources[key] = brush;
    }
}
