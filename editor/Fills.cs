// The orders in which the places of a folder's panel are filled, as config.json has them (src\shell\fill.h), and how they are
// drawn: the way an order goes, from a dot to the tip of an arrow.
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Shapes;

namespace TbfSettings;

public static class Fills
{
    const string Turning = "-turning";
    public static readonly (string Key, string Name)[] All =
    {
        ("right-down", "Left to right, then top to bottom"), ("left-down", "Right to left, then top to bottom"),
        ("right-up", "Left to right, then bottom to top"), ("left-up", "Right to left, then bottom to top"),
        ("down-right", "Top to bottom, then left to right"), ("down-left", "Top to bottom, then right to left"),
        ("up-right", "Bottom to top, then left to right"), ("up-left", "Bottom to top, then right to left"),
    };

    // Which of them, and whether every other line runs back. None, or what is none: as one reads.
    public static (int Which, bool Turns) Read(string? fill, bool rightToLeft)
    {
        var turns = fill?.EndsWith(Turning) == true;
        var which = Array.FindIndex(All, one => one.Key == (turns ? fill![..^Turning.Length] : fill));
        return which < 0 ? (rightToLeft ? 1 : 0, false) : (which, turns);
    }

    public static string Written(int which, bool turns) => All[which].Key + (turns ? Turning : "");

    // Whether the rows, or the items in a column, begin at the bottom.
    public static bool Rises(int which) => All[which].Key.Contains("up");

    // Its left is the screen's left in any language, as in the panel.
    public static FrameworkElement Draw(int which, bool turns)
    {
        const double Wide = 34, Tall = 26, Edge = 4, Head = 4.5;
        var key = All[which].Key;
        var columns = which >= 4;
        Point At(double along, int line)
        {
            var (x, y) = columns ? (line / 2.0, along) : (along, line / 2.0);
            if (key.Contains("left")) x = 1 - x;
            if (key.Contains("up")) y = 1 - y;
            return new Point(Edge + x * (Wide - 2 * Edge), Edge + y * (Tall - 2 * Edge));
        }
        var lines = new GeometryGroup();
        var between = new GeometryGroup();
        Point from = default, tip = default;
        for (var line = 0; line < 3; line++)
        {
            var back = turns && line % 2 == 1;
            var begins = At(back ? 1 : 0, line);
            if (line > 0) between.Children.Add(new LineGeometry(tip, begins));
            (from, tip) = (begins, At(back ? 0 : 1, line));
            lines.Children.Add(new LineGeometry(from, tip));
        }
        var way = tip - from;
        way.Normalize();
        var side = new Vector(-way.Y, way.X);
        lines.Children.Add(new LineGeometry(tip, tip - way * Head + side * Head));
        lines.Children.Add(new LineGeometry(tip, tip - way * Head - side * Head));

        var picture = new Canvas { Width = Wide, Height = Tall, FlowDirection = FlowDirection.LeftToRight };
        Path Stroke(Geometry geometry, double opacity)
        {
            var path = new Path { Data = geometry, StrokeThickness = 1.6, StrokeStartLineCap = PenLineCap.Round, StrokeEndLineCap = PenLineCap.Round, Opacity = opacity };
            path.SetResourceReference(Shape.StrokeProperty, "TextBrush");
            picture.Children.Add(path);
            return path;
        }
        Stroke(between, turns ? 1 : 0.4);
        Stroke(lines, 1);
        var start = Stroke(new EllipseGeometry(At(0, 0), 1.6, 1.6), 1);
        start.SetResourceReference(Shape.FillProperty, "TextBrush");
        return picture;
    }
}
