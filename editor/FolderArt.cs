// A folder's picture, on its taskbar pin and in the panel: made from what is inside it (unless the
// user says otherwise), a plain folder, a picture of the user's own, or the name's initials.
using System.Globalization;
using System.IO;
using System.Security.Cryptography;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace TbfSettings;

public static class FolderArt
{
    public const string FromApps = "contents", Plain = "folder", Own = "image", Initials = "initials";

    const int PanelSize = 128;  // enough for the panel's icons at any scaling
    const int PictureSize = 256;  // what is kept of a chosen picture: the largest a pin shows

    // The colours of the panel's lettered tiles (src\shell\draw.cpp), picked from the name the same way.
    static readonly uint[] Colors = { 0x3B82F6, 0x10B981, 0xF59E0B, 0xEF4444, 0x8B5CF6, 0x14B8A6, 0xEC4899 };

    public static BitmapSource Draw(Store store, Node folder, int size) => Draw(store, folder, size, folder.IconStyle);

    // In a style that may not be the folder's own: to show what there is to choose from.
    public static BitmapSource Draw(Store store, Node folder, int size, string? style) => style switch
    {
        Plain => ShellInterop.FolderIcon(size) ?? Tile(store, folder, size),
        Own => Chosen(store, folder, size) ?? Tile(store, folder, size),
        Initials => Lettered(folder.Name, size),
        _ => Tile(store, folder, size),
    };

    // Draws the pictures of a folder and of all inside it, and keeps them where the panel reads them.
    // Each file is named after what is in it: a changed picture is a new file, which neither the panel
    // nor the shell can take for the old one.
    public static void Keep(Store store, Node folder)
    {
        foreach (var child in folder.Items!)
            if (child.IsFolder) Keep(store, child);
        var picture = Draw(store, folder, PanelSize);
        folder.Icon = Save(store, picture, "folder-");
        folder.Image = picture;
    }

    // Takes the user's picture in. False if the file holds nothing that can be shown.
    public static bool Choose(Store store, Node folder, string file)
    {
        var extension = Path.GetExtension(file).ToLowerInvariant();
        var picture = extension is ".png" or ".jpg" or ".jpeg" or ".bmp" or ".gif" or ".tif" or ".tiff"
            ? Library.LoadPicture(file)
            : ShellInterop.Picture(file, PictureSize);
        if (picture == null) return false;
        folder.Picture = Save(store, Fitted(picture, PictureSize), "picture-");
        return true;
    }

    static string Save(Store store, BitmapSource picture, string prefix)
    {
        var encoder = new PngBitmapEncoder();
        encoder.Frames.Add(BitmapFrame.Create(picture));
        using var memory = new MemoryStream();
        encoder.Save(memory);
        var bytes = memory.ToArray();
        var name = prefix + Convert.ToHexString(SHA256.HashData(bytes))[..16] + ".png";
        var path = Path.Combine(store.IconDirectory, name);
        if (!File.Exists(path))
        {
            Directory.CreateDirectory(store.IconDirectory);
            File.WriteAllBytes(path, bytes);
        }
        return name;
    }

    static BitmapSource Paint(int size, Action<DrawingContext> paint)
    {
        var visual = new DrawingVisual();
        RenderOptions.SetBitmapScalingMode(visual, BitmapScalingMode.HighQuality);
        using (var drawing = visual.RenderOpen()) paint(drawing);
        var bitmap = new RenderTargetBitmap(size, size, 96, 96, PixelFormats.Pbgra32);
        bitmap.Render(visual);
        bitmap.Freeze();
        return bitmap;
    }

    // The whole picture, as large as a square allows, in its middle.
    static BitmapSource Fitted(BitmapSource picture, int size) => Paint(size, drawing =>
    {
        double scale = Math.Min(size / (double)picture.PixelWidth, size / (double)picture.PixelHeight);
        double width = picture.PixelWidth * scale, height = picture.PixelHeight * scale;
        drawing.DrawImage(picture, new Rect((size - width) / 2, (size - height) / 2, width, height));
    });

    static BitmapSource? Chosen(Store store, Node folder, int size)
    {
        if (string.IsNullOrEmpty(folder.Picture)) return null;
        var picture = Library.LoadPicture(Path.Combine(store.IconDirectory, folder.Picture));
        return picture == null ? null : Fitted(picture, size);
    }

    // What stands for an entry inside a folder's picture. A subfolder of the usual kind is shown by
    // the first picture found in it: a tile of tiles is unreadable at taskbar size, and a folder that
    // holds only folders would otherwise be four blank squares.
    static ImageSource? Face(Store store, Node node) =>
        !node.IsFolder ? node.Image
        : node.IconStyle is null or FromApps ? node.Items!.Select(n => Face(store, n)).FirstOrDefault(image => image != null)
        : Draw(store, node, 64);

    // A rounded tile showing the first four things in the folder.
    static BitmapSource Tile(Store store, Node folder, int size) => Paint(size, drawing =>
    {
        var whole = new Rect(0, 0, size, size);
        var tile = Rect.Inflate(whole, -size * 0.02, -size * 0.02);
        drawing.DrawRoundedRectangle(new SolidColorBrush(Color.FromArgb(235, 0x3A, 0x3D, 0x46)),
            new Pen(new SolidColorBrush(Color.FromArgb(90, 255, 255, 255)), Math.Max(1.0, size / 64.0)),
            tile, size * 0.22, size * 0.22);
        double pad = size * 0.13, gap = size * 0.07, side = (size - 2 * pad - gap) / 2;
        var items = folder.Items!;
        for (int i = 0; i < items.Count && i < 4; i++)
        {
            var cell = new Rect(pad + i % 2 * (side + gap), pad + i / 2 * (side + gap), side, side);
            var image = Face(store, items[i]);
            if (image != null) drawing.DrawImage(image, cell);
            else drawing.DrawRoundedRectangle(new SolidColorBrush(Color.FromArgb(items[i].IsFolder ? (byte)110 : (byte)70, 255, 255, 255)),
                null, cell, side * 0.25, side * 0.25);
        }
    });

    // The first letters of the first two words; a name of one or two characters is shown whole.
    public static string LettersOf(string name)
    {
        var words = name.Split(new[] { ' ', '-', '_', '.', '&', '+' }, StringSplitOptions.RemoveEmptyEntries);
        if (words.Length == 0) return "?";
        var letters = words.Length == 1 && words[0].Length <= 2 ? words[0]
            : string.Concat(words.Take(2).Select(w => StringInfo.GetNextTextElement(w)));
        return letters.ToUpper(CultureInfo.CurrentCulture);
    }

    static BitmapSource Lettered(string name, int size) => Paint(size, drawing =>
    {
        uint hash = 0;
        foreach (var c in name) hash = hash * 31 + c;
        var color = Colors[hash % (uint)Colors.Length];
        var fill = new SolidColorBrush(Color.FromRgb((byte)(color >> 16), (byte)(color >> 8), (byte)color));
        drawing.DrawRoundedRectangle(fill, null, Rect.Inflate(new Rect(0, 0, size, size), -size * 0.02, -size * 0.02),
            size * 0.22, size * 0.22);
        var letters = LettersOf(name);
        var text = new FormattedText(letters, CultureInfo.CurrentCulture, FlowDirection.LeftToRight,
            new Typeface(new FontFamily("Segoe UI Variable Display, Segoe UI"), FontStyles.Normal, FontWeights.SemiBold,
                FontStretches.Normal),
            size * (letters.Length > 1 ? 0.44 : 0.56), Brushes.White, 1.0);
        // Centred on the letters themselves, not on the line they sit in.
        var ink = text.BuildGeometry(new Point(0, 0)).Bounds;
        if (ink.IsEmpty) return;
        drawing.DrawText(text, new Point((size - ink.Width) / 2 - ink.X, (size - ink.Height) / 2 - ink.Y));
    });
}
