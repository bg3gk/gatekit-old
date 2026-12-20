using System.Text.Json.Nodes;
using GateKit.Platform;

namespace GateKit.Testing;

internal static class ImageSeries
{
    // RGB luma over one stable rectangle. Normalized boundaries exclude the right and bottom pixels.
    internal static JsonObject Luminance(string[] paths, double x0, double y0, double x1, double y1)
    {
        if (paths.Length == 0 || !(x0 >= 0 && x0 < x1 && x1 <= 1 && y0 >= 0 && y0 < y1 && y1 <= 1))
            throw new ArgumentException("Expected image paths and a nonempty normalized rectangle");
        double[]? lo = null, hi = null;
        int width = 0, height = 0;
        var means = new List<double>();
        foreach (var path in paths)
        {
            var image = ImageReader.Read(File.ReadAllBytes(path));
            if (lo != null && (image.Width != width || image.Height != height)) throw new InvalidDataException("Image series has differing resolutions");
            (width, height) = (image.Width, image.Height);
            int left = (int)Math.Round(x0 * width), right = (int)Math.Round(x1 * width);
            int top = (int)Math.Round(y0 * height), bottom = (int)Math.Round(y1 * height);
            var n = (right - left) * (bottom - top);
            if (n < 1) throw new ArgumentException("No pixels inside region");
            lo ??= Enumerable.Repeat(double.PositiveInfinity, n).ToArray();
            hi ??= Enumerable.Repeat(double.NegativeInfinity, n).ToArray();
            double sum = 0;
            int i = 0;
            for (int y = top; y < bottom; ++y)
                for (int x = left; x < right; ++x, ++i)
                {
                    int p = 4 * (y * width + x);
                    var luma = .2126 * image.Bgra[p + 2] + .7152 * image.Bgra[p + 1] + .0722 * image.Bgra[p];
                    lo[i] = Math.Min(lo[i], luma);
                    hi[i] = Math.Max(hi[i], luma);
                    sum += luma;
                }
            means.Add(sum / n);
        }
        var spans = hi!.Zip(lo!, (max, min) => max - min).Order().ToArray();
        double rank = .95 * (spans.Length - 1), fraction = rank - (int)rank;
        double p95 = spans[(int)rank] * (1 - fraction) + spans[(int)Math.Ceiling(rank)] * fraction;
        return new JsonObject {
            ["meanLuma"] = Math.Round(means.Average(), 2), ["spanOfFrameMeans"] = Math.Round(means.Max() - means.Min(), 2),
            ["p95PixelTemporalSpan"] = Math.Round(p95, 2), ["pixelsPerFrame"] = spans.Length, ["frames"] = paths.Length
        };
    }
}
