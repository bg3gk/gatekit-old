using System.Buffers.Binary;
using System.Globalization;
using System.Text.Json;

namespace Geometry;

/// <summary>Measures uncompressed FrameShare samples before video tone mapping or resizing.</summary>
static class PresentDetail
{
    record Region(string Name, int X, int Y, int W, int H);
    static Dictionary<string, long> Row(string[] names, string values) =>
        names.Zip(values.Split(',')).ToDictionary(p => p.First, p => long.Parse(p.Second, CultureInfo.InvariantCulture));

    public static void Measure(string capture, string regionFile, string output)
    {
        var header = File.ReadAllLines(Path.Combine(capture, "mirror.csv"));
        var info = Row(header[0].Split(','), header[1]);
        int width = checked((int)info["width"]), height = checked((int)info["height"]);
        int format = checked((int)info["format"]);
        if (format is not (24 or 28 or 29 or 87 or 91)) throw new InvalidDataException($"Unsupported DXGI pixel format {format}");
        using var defs = JsonDocument.Parse(File.ReadAllBytes(regionFile));
        var regions = defs.RootElement.EnumerateObject().Select(p =>
        {
            var a = p.Value.EnumerateArray().Select(n => n.GetInt32()).ToArray();
            if (a.Length != 4 || a[0] < 1 || a[1] < 1 || a[2] < 1 || a[3] < 1 || a[0] + a[2] >= width || a[1] + a[3] >= height)
                throw new InvalidDataException($"Invalid region {p.Name}");
            return new Region(p.Name, a[0], a[1], a[2], a[3]);
        }).ToArray();
        using var input = File.OpenRead(Path.Combine(capture, "pixels.raw"));
        using var frames = File.OpenText(Path.Combine(capture, "frames.csv"));
        using var result = File.CreateText(output);
        result.WriteLine("index,present,frameQpc,previousPresentDelta,region,meanLuma,meanAbsoluteLumaLaplacian");
        var names = frames.ReadLine()!.Split(',');
        var pixels = new byte[checked(width * height * 4)];
        long previous = -1;
        double L(int offset)
        {
            if (format == 24)
            {
                uint pixel = BinaryPrimitives.ReadUInt32LittleEndian(pixels.AsSpan(offset, 4));
                return ((pixel & 1023) * .2126 + ((pixel >> 10) & 1023) * .7152 + ((pixel >> 20) & 1023) * .0722) * 255 / 1023;
            }
            bool rgba = format is 28 or 29;
            return pixels[offset + (rgba ? 0 : 2)] * .2126 + pixels[offset + 1] * .7152 + pixels[offset + (rgba ? 2 : 0)] * .0722;
        }
        while (frames.ReadLine() is { } line)
        {
            var frame = Row(names, line);
            input.ReadExactly(pixels);
            foreach (var r in regions)
            {
                double sum = 0, edges = 0;
                for (int y = r.Y; y < r.Y + r.H; y++)
                    for (int x = r.X; x < r.X + r.W; x++)
                    {
                        int i = (y * width + x) * 4;
                        double center = L(i);
                        sum += center;
                        edges += Math.Abs(4 * center - L(i - 4) - L(i + 4) - L(i - width * 4) - L(i + width * 4));
                    }
                var area = r.W * r.H;
                string name = "\"" + r.Name.Replace("\"", "\"\"") + "\"";
                result.WriteLine(FormattableString.Invariant($"{frame["index"]},{frame["presents"]},{frame["frameQpc"]},{(previous < 0 ? 0 : frame["presents"] - previous)},{name},{sum / area:F5},{edges / area:F5}"));
            }
            previous = frame["presents"];
        }
        if (input.Position != input.Length) throw new InvalidDataException("Unexpected bytes after the final FrameShare sample");
    }
}
