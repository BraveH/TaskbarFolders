// A folder's picture, on its taskbar pin and in the panel: made from what is inside it (unless the
// user says otherwise), a plain folder, a picture of the user's own, or the name's initials.
using System.Globalization;
using System.IO;
using System.Security.Cryptography;
using System.Windows;
using System.Windows.Data;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace TbfSettings;

public static class FolderArt
{
    public const string FromApps = "contents", Plain = "folder", Own = "image", Initials = "initials";
    // What a picture may have on it, so that it is not taken for an app's: a sign in its corner, or something around it.
    // Settings has the usual one, and a folder may have another.
    public const string Nothing = "none", FolderSign = "folder", ArrowSign = "arrow", GridSign = "grid", Frame = "frame", Plate = "tile";

    const int PanelSize = 128;  // enough for the panel's icons at any scaling
    const int PictureSize = 256;  // what is kept of a chosen picture: the largest a pin shows

    // The colours of the panel's lettered tiles (src\shell\draw.cpp), picked from the name the same way.
    static readonly uint[] Colors = { 0x3B82F6, 0x10B981, 0xF59E0B, 0xEF4444, 0x8B5CF6, 0x14B8A6, 0xEC4899 };

    public static BitmapSource Draw(Store store, Node folder, int size) => Draw(store, folder, size, folder.IconStyle, folder.OwnOverlay ?? store.UsualOverlay);

    // In a style that may not be the folder's own, and with something else on it: to show what there is to choose from.
    public static BitmapSource Draw(Store store, Node folder, int size, string? style, OverlayLook? overlay) =>
        With(overlay, size, side => Bare(store, folder, side, style));

    static BitmapSource Bare(Store store, Node folder, int size, string? style) => style switch
    {
        Plain => ShellInterop.FolderIcon(size) ?? Tile(store, folder, size),
        Own => Chosen(store, folder, size) ?? Tile(store, folder, size),
        Initials => Lettered(folder.Name, size),
        _ => (folder.IsLive ? ShellInterop.Picture(folder.Live!, size) : null) ?? Tile(store, folder, size),
    };

    // Draws the pictures of a folder and of all inside it, and keeps them where the panel reads them.
    // Each file is named after what is in it: a changed picture is a new file, which neither the panel
    // nor the shell can take for the old one.
    public static void Keep(Store store, Node folder)
    {
        foreach (var child in folder.Items!)
            if (child.IsFolder) Keep(store, child);
        var picture = Draw(store, folder, PanelSize);
        folder.Icon = Save(store, picture, "folder-", folder.Icon);
        folder.Image = picture;
    }

    // Takes the user's picture in. False if the file holds nothing that can be shown. `icon`: which of those in the file.
    public static bool Choose(Store store, Node folder, string file, int? icon = null)
    {
        // An icon is kept whole, with every image in it: the pin shows the one drawn for its size, as the program's own does.
        if ((icon is { } one ? (file, one) : ShellInterop.IconPlace(file)) is { } place && ShellInterop.ImagesOf(place.Item1, place.Item2) is { Count: > 0 } images)
        {
            var bytes = IconFile(images);
            folder.Picture = NameOf("picture-", bytes, ".ico");
            var path = Path.Combine(store.IconDirectory, folder.Picture);
            if (!File.Exists(path)) Files.Write(path, bytes);
            return true;
        }
        if (icon != null) return false;
        var picture = Library.IsPicture(file) ? Library.LoadPicture(file, users: true) : ShellInterop.Picture(file, PictureSize);
        if (picture == null) return false;
        folder.Picture = Save(store, Taken(picture), "picture-");
        return true;
    }

    static string NameOf(string prefix, byte[] bytes, string ending) => prefix + Convert.ToHexString(SHA256.HashData(bytes))[..16] + ending;

    static byte[] Png(BitmapSource picture)
    {
        var encoder = new PngBitmapEncoder();
        encoder.Frames.Add(BitmapFrame.Create(picture));
        using var memory = new MemoryStream();
        encoder.Save(memory);
        return memory.ToArray();
    }

    // An icon file of these images, all square.
    public static byte[] IconFile(IReadOnlyList<BitmapSource> pictures)
    {
        var images = pictures.Select(Png).ToList();
        using var file = new MemoryStream();
        var writer = new BinaryWriter(file);
        writer.Write((ushort)0);
        writer.Write((ushort)1);  // an icon
        writer.Write((ushort)images.Count);
        int offset = 6 + 16 * images.Count;
        for (int i = 0; i < images.Count; i++)
        {
            var side = (byte)(pictures[i].PixelWidth >= 256 ? 0 : pictures[i].PixelWidth);
            writer.Write(side);
            writer.Write(side);
            writer.Write((byte)0);
            writer.Write((byte)0);
            writer.Write((ushort)1);
            writer.Write((ushort)32);
            writer.Write(images[i].Length);
            writer.Write(offset);
            offset += images[i].Length;
        }
        foreach (var image in images) writer.Write(image);
        writer.Flush();
        return file.ToArray();
    }

    // `now`: the file it has. That stays where the new picture looks the same.
    static string Save(Store store, BitmapSource picture, string prefix, string? now = null)
    {
        var bytes = Png(picture);
        var name = NameOf(prefix, bytes, ".png");
        var path = Path.Combine(store.IconDirectory, name);
        if (now != null && now != name && now.StartsWith(prefix) &&
            Files.Read(Path.Combine(store.IconDirectory, now)) is { } before && LookAlike(before, bytes))
            return now;
        if (!File.Exists(path)) Files.Write(path, bytes);
        return name;
    }

    // Whether nobody could tell these two PNG files apart. Windows does not hand out the icon of a directory the same to the
    // last bit each time, and a pin is not to be made anew for that.
    public static bool LookAlike(byte[] one, byte[] other)
    {
        static byte[] Pixels(byte[] png, out int wide)
        {
            var picture = new FormatConvertedBitmap(BitmapFrame.Create(new MemoryStream(png), BitmapCreateOptions.None, BitmapCacheOption.OnLoad),
                PixelFormats.Pbgra32, null, 0);
            wide = picture.PixelWidth;
            var pixels = new byte[wide * 4 * picture.PixelHeight];
            picture.CopyPixels(pixels, wide * 4, 0);
            return pixels;
        }
        try
        {
            byte[] a = Pixels(one, out var wide), b = Pixels(other, out var wideToo);
            if (wide != wideToo || a.Length != b.Length) return false;
            for (int i = 0; i < a.Length; i++)
                if (Math.Abs(a[i] - b[i]) > 6) return false;
            return true;
        }
        catch (Exception e) when (e is NotSupportedException or FileFormatException or IOException or ArgumentException) { return false; }  // no picture
    }

    static BitmapSource Paint(int size, Action<DrawingContext> paint)
    {
        var visual = new DrawingVisual();
        using (var drawing = visual.RenderOpen()) paint(drawing);
        var bitmap = new RenderTargetBitmap(size, size, 96, 96, PixelFormats.Pbgra32);
        bitmap.Render(visual);
        bitmap.Freeze();
        return bitmap;
    }

    // The whole picture, as large as a square allows, in its middle. Drawing it smaller would leave out most of its pixels,
    // whatever quality is asked for (that is for windows, not for pictures made here); a transform counts every one.
    public static BitmapSource Fitted(BitmapSource picture, int size)
    {
        var whole = new FormatConvertedBitmap(picture, PixelFormats.Pbgra32, null, 0);  // so that what is transparent has no colour to give
        if (picture.PixelWidth == size && picture.PixelHeight == size) return Still(whole);
        var scale = Math.Min(size / (double)picture.PixelWidth, size / (double)picture.PixelHeight);
        double width = Math.Max(1, Math.Round(picture.PixelWidth * scale)), height = Math.Max(1, Math.Round(picture.PixelHeight * scale));
        var scaled = Still(new TransformedBitmap(whole, new ScaleTransform(width / picture.PixelWidth, height / picture.PixelHeight)));
        // At whole pixels, or it would be blurred again.
        return Paint(size, drawing => drawing.DrawImage(scaled,
            new Rect((size - scaled.PixelWidth) / 2, (size - scaled.PixelHeight) / 2, scaled.PixelWidth, scaled.PixelHeight)));
    }

    static BitmapSource Still(BitmapSource picture)
    {
        picture.Freeze();
        return picture;
    }

    // What is kept of a picture of the user's: a square, and no larger than the picture is, or making it small again would blur it.
    public static BitmapSource Taken(BitmapSource picture) =>
        Fitted(picture, Math.Min(PictureSize, Math.Max(picture.PixelWidth, picture.PixelHeight)));

    static BitmapSource? Chosen(Store store, Node folder, int size)
    {
        if (string.IsNullOrEmpty(folder.Picture)) return null;
        var images = Images(Path.Combine(store.IconDirectory, folder.Picture));
        // The one of this size, or else the next larger; the largest where all are smaller.
        var best = images.Where(image => image.PixelWidth >= size).MinBy(image => image.PixelWidth) ?? images.MaxBy(image => image.PixelWidth);
        return best == null ? null : Fitted(best, size);
    }

    // What has been chosen, by file: those are named after their content, and a pin is drawn in many sizes.
    static readonly Dictionary<string, List<BitmapSource>> Kept = new(StringComparer.OrdinalIgnoreCase);

    static List<BitmapSource> Images(string file)
    {
        if (Kept.TryGetValue(file, out var images)) return images;
        images = file.EndsWith(".ico", StringComparison.OrdinalIgnoreCase) ? ShellInterop.ImagesOf(file, 0)
            : Library.LoadPicture(file) is { } picture ? new() { picture } : new();
        if (images.Count > 0) Kept[file] = images;  // else it may be there another time
        return images;
    }

    // What stands for an entry inside a folder's picture. A subfolder of the usual kind is shown by
    // the first picture found in it: a tile of tiles is unreadable at taskbar size, and a folder that
    // holds only folders would otherwise be four blank squares.
    static BitmapSource? Face(Store store, Node node) =>
        !node.IsFolder ? node.Image as BitmapSource
        : !node.IsLive && (node.IconStyle is null or FromApps) ? node.Items!.Select(n => Face(store, n)).FirstOrDefault(image => image != null)
        : Bare(store, node, 64, node.IconStyle);  // too small there for anything on it

    // Whether an overlay has a colour to choose, and how wide its line can be: that is in pixels of the taskbar at 100 %.
    public static bool HasColor(string? overlay) => overlay is ArrowSign or GridSign or Frame or Plate;
    public static (int Least, int Most, int Usual)? Widths(string? overlay) => overlay switch { Frame => (1, 5, 2), Plate => (0, 5, 1), _ => null };

    public static Color ColorOf(OverlayLook look) => ColorIn(look.Color) ?? look.Kind switch
    {
        Frame => Color.FromRgb(0x8E, 0x94, 0xA0),
        Plate => Color.FromRgb(0x3A, 0x3D, 0x46),
        _ => Color.FromRgb(0x58, 0x65, 0x7A),  // seen on a dark taskbar as well as on a light one
    };

    public static string Written(Color color) => $"#{color.R:X2}{color.G:X2}{color.B:X2}";

    static Color? ColorIn(string? written) => written is { Length: 7 } && written[0] == '#' &&
        uint.TryParse(written.AsSpan(1), NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out var rgb)
            ? Color.FromRgb((byte)(rgb >> 16), (byte)(rgb >> 8), (byte)rgb) : null;

    // What is seen on this colour.
    static Color InkOn(Color color) => color.R * 0.299 + color.G * 0.587 + color.B * 0.114 > 160 ? Color.FromRgb(0x2B, 0x2E, 0x36) : Color.FromRgb(255, 255, 255);

    static void DrawPlate(DrawingContext drawing, int size) => drawing.DrawRoundedRectangle(new SolidColorBrush(Color.FromArgb(235, 0x3A, 0x3D, 0x46)),
        new Pen(new SolidColorBrush(Color.FromArgb(90, 255, 255, 255)), Math.Max(1.0, size / 64.0)),
        Rect.Inflate(new Rect(0, 0, size, size), -size * 0.02, -size * 0.02), size * 0.22, size * 0.22);

    // The picture with its overlay; `picture` makes it in the size there is room for. All at whole pixels, as it has few of them on
    // the taskbar.
    static BitmapSource With(OverlayLook? look, int size, Func<int, BitmapSource> picture)
    {
        if (look == null) return picture(size);
        var (overlay, color) = (look.Kind, ColorOf(look));
        var line = Widths(overlay) is { } widths ? Math.Clamp(look.Width ?? widths.Usual, widths.Least, widths.Most) : 0;
        if (line > 0) line = Math.Max(1, (int)Math.Round(size * line / 24.0));
        // A line along the edge, inside of it.
        void Around(DrawingContext drawing, Color of) => drawing.DrawRoundedRectangle(null, new Pen(new SolidColorBrush(of), line),
            Rect.Inflate(new Rect(0, 0, size, size), -line / 2.0, -line / 2.0), size * 0.2, size * 0.2);
        void Inside(DrawingContext drawing, int edge) =>
            drawing.DrawImage(picture(size - 2 * edge), new Rect(edge, edge, size - 2 * edge, size - 2 * edge));
        switch (overlay)
        {
            case Plate:
                return Paint(size, drawing =>
                {
                    var fill = new SolidColorBrush(color) { Opacity = ColorIn(look.Color) == null ? 0.92 : 1 };
                    drawing.DrawRoundedRectangle(fill, null, new Rect(0, 0, size, size), size * 0.22, size * 0.22);
                    var ink = InkOn(color);
                    if (line > 0) Around(drawing, Color.FromArgb(80, ink.R, ink.G, ink.B));
                    Inside(drawing, line + Math.Max(1, (int)Math.Round(size * 0.1)));
                });
            case Frame:
                return Paint(size, drawing =>
                {
                    Around(drawing, color);
                    Inside(drawing, line + Math.Max(1, (int)Math.Round(size / 14.0)));
                });
            case FolderSign or ArrowSign or GridSign:
                // In the lower left, as Windows marks a shortcut: many programs have a sign of their own in the lower right.
                return Paint(size, drawing =>
                {
                    int side = Math.Max(8, (int)Math.Round(size * 0.25) * 2), space = Math.Max(1, (int)Math.Round(size / 24.0));
                    var place = new Rect(0, size - side, side, side);
                    var shape = SignShape(overlay, place);
                    // The picture keeps a little away from it, so that it stands out on any.
                    var around = shape.GetWidenedPathGeometry(new Pen(Brushes.Black, 2 * space) { LineJoin = PenLineJoin.Round });
                    drawing.PushClip(Geometry.Combine(Geometry.Combine(new RectangleGeometry(new Rect(0, 0, size, size)), shape, GeometryCombineMode.Exclude, null),
                        around, GeometryCombineMode.Exclude, null));
                    drawing.DrawImage(picture(size), new Rect(0, 0, size, size));
                    drawing.Pop();
                    DrawSign(drawing, overlay, place, shape, color);
                });
            default: return picture(size);
        }
    }

    static Geometry SignShape(string sign, Rect at)
    {
        if (sign == ArrowSign) return new EllipseGeometry(at);
        if (sign == GridSign) return new RectangleGeometry(at, at.Width * 0.22, at.Width * 0.22);
        // A folder: its tab, and the rest of it a little lower.
        double Part(double share) => Math.Round(at.Width * share);
        double round = at.Width * 0.09;
        return Geometry.Combine(new RectangleGeometry(new Rect(at.X, at.Y + Part(0.08), Part(0.46), Part(0.5)), round, round),
            new RectangleGeometry(new Rect(at.X, at.Y + Part(0.2), at.Width, Part(0.92) - Part(0.2)), round, round), GeometryCombineMode.Union, null);
    }

    static void DrawSign(DrawingContext drawing, string sign, Rect at, Geometry shape, Color color)
    {
        var paper = new SolidColorBrush(color);
        var ink = new SolidColorBrush(InkOn(color));
        int side = (int)at.Width;
        switch (sign)
        {
            case FolderSign:
                drawing.DrawGeometry(new SolidColorBrush(Color.FromRgb(0xDB, 0x97, 0x1B)), null, shape);
                double top = Math.Round(side * 0.36), round = side * 0.09;
                drawing.DrawRoundedRectangle(new SolidColorBrush(Color.FromRgb(0xFF, 0xCE, 0x55)), null,
                    new Rect(at.X, at.Y + top, side, Math.Round(side * 0.92) - top), round, round);
                break;
            case ArrowSign:
                drawing.DrawGeometry(paper, null, shape);
                var arrow = new StreamGeometry();
                using (var line = arrow.Open())
                {
                    line.BeginFigure(new Point(at.X + side * 0.27, at.Y + side * 0.6), false, false);
                    line.LineTo(new Point(at.X + side * 0.5, at.Y + side * 0.37), true, true);
                    line.LineTo(new Point(at.X + side * 0.73, at.Y + side * 0.6), true, true);
                }
                drawing.DrawGeometry(null, new Pen(ink, Math.Max(1.4, side * 0.13)) { StartLineCap = PenLineCap.Round, EndLineCap = PenLineCap.Round, LineJoin = PenLineJoin.Round }, arrow);
                break;
            case GridSign:
                drawing.DrawGeometry(paper, null, shape);
                int cell = Math.Max(2, (int)Math.Round(side * 0.25)), gap = Math.Max(1, (int)Math.Round((side - 2 * cell) * 0.3));
                gap += (side - 2 * cell - gap) % 2;
                int edge = (side - 2 * cell - gap) / 2;
                for (int i = 0; i < 4; i++)
                    drawing.DrawRoundedRectangle(ink, null, new Rect(at.X + edge + i % 2 * (cell + gap), at.Y + edge + i / 2 * (cell + gap), cell, cell), cell * 0.2, cell * 0.2);
                break;
        }
    }

    // A rounded tile showing the first four things in the folder.
    static BitmapSource Tile(Store store, Node folder, int size) => Paint(size, drawing =>
    {
        DrawPlate(drawing, size);
        // In whole pixels: a picture between two is blurred.
        int pad = (int)Math.Round(size * 0.13), gap = Math.Max(1, (int)Math.Round(size * 0.07));
        gap += (size - 2 * pad - gap) % 2;
        int side = (size - 2 * pad - gap) / 2;
        var items = folder.Items!;
        for (int i = 0; i < items.Count && i < 4; i++)
        {
            var cell = new Rect(pad + i % 2 * (side + gap), pad + i / 2 * (side + gap), side, side);
            var image = Face(store, items[i]);
            if (image != null) drawing.DrawImage(Fitted(image, side), cell);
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

    // The folder's initials for a window, following its name as that is typed.
    public static Binding InitialsOf(Node folder, int size, OverlayLook? overlay = null) =>
        new(nameof(Node.Name)) { Source = folder, Mode = BindingMode.OneWay, Converter = new Letters(overlay), ConverterParameter = size };

    sealed class Letters(OverlayLook? overlay) : IValueConverter
    {
        public object Convert(object value, Type target, object parameter, CultureInfo culture) =>
            With(overlay, (int)parameter, side => Lettered((string)value, side));
        public object ConvertBack(object value, Type target, object parameter, CultureInfo culture) => Binding.DoNothing;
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
