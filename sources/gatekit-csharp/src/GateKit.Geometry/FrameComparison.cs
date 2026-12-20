using System.Text.Json;
using GateKit.Platform;

namespace Geometry;

internal static class FrameComparison
{
    internal static void Compare(string candidatePath, string referencePath, string configPath, string outputPath)
    {
        var candidate = ImageReader.Read(File.ReadAllBytes(candidatePath));
        var reference = ImageReader.Read(File.ReadAllBytes(referencePath));
        using var configuration = JsonDocument.Parse(File.ReadAllText(configPath));
        var config = configuration.RootElement;
        int width = config.GetProperty("width").GetInt32();
        int height = config.GetProperty("height").GetInt32();
        var normalized = candidate.Width != reference.Width || candidate.Height != reference.Height;
        (int X, int Y) Origin(Screenshot image)
        {
            int pad = image.Width - width;
            int top = image.Height - height - pad / 2;
            if (width <= 0 || height <= 0 || pad < 0 || pad % 2 != 0 || top < 0 ||
                pad / 2 > config.GetProperty("maxSideBorder").GetInt32() ||
                top > config.GetProperty("maxTopBorder").GetInt32())
                throw new InvalidDataException($"Unexpected viewport {image.Width}x{image.Height}");
            return (pad / 2, top);
        }
        var a = Origin(candidate);
        var b = Origin(reference);
        var errors = new SortedDictionary<string,double>();
        foreach (var entry in config.GetProperty("regions").EnumerateObject())
        {
            var rect = entry.Value.EnumerateArray().Select(v => v.GetDouble()).ToArray();
            if (rect.Length != 4 || rect.Any(v => !double.IsFinite(v) || v < 0 || v > 1) ||
                rect[0] >= rect[2] || rect[1] >= rect[3])
                throw new InvalidDataException($"Invalid normalized region {entry.Name}");
            int left = (int)(width * rect[0]), right = (int)(width * rect[2]);
            int top = (int)(height * rect[1]), bottom = (int)(height * rect[3]);
            if (right <= left || bottom <= top) throw new InvalidDataException("Empty sample region");
            double error = 0;
            List<(double A, double B)> values = [];
            int block = normalized ? 5 : 1;
            for (int y = top; y < bottom; y += block)
            for (int x = left; x < right; x += block)
            {
                double sumA = 0, sumB = 0;
                int count = 0;
                for (int dy = y; dy < Math.Min(y + block, bottom); dy++)
                for (int dx = x; dx < Math.Min(x + block, right); dx++)
                {
                    int i = 4 * ((a.Y + dy) * candidate.Width + a.X + dx);
                    int j = 4 * ((b.Y + dy) * reference.Width + b.X + dx);
                    if (normalized)
                    {
                        sumA += Luma(candidate.Bgra, i);
                        sumB += Luma(reference.Bgra, j);
                    }
                    else for (int c = 0; c < 3; c++)
                        error += Math.Abs(candidate.Bgra[i+c] - reference.Bgra[j+c]) / 3.0;
                    count++;
                }
                if (normalized) values.Add((sumA / count, sumB / count));
            }
            errors.Add(entry.Name, Math.Round(normalized ? StructuralError(values) :
                error / ((right - left) * (bottom - top)), 3));
        }
        File.WriteAllText(outputPath, JsonSerializer.Serialize(new { width, height, normalized, errors }));
    }

    private static double Luma(byte[] pixels, int i) =>
        .114 * pixels[i] + .587 * pixels[i+1] + .299 * pixels[i+2];

    private static double StructuralError(List<(double A, double B)> p)
    {
        double a = p.Average(v => v.A), b = p.Average(v => v.B);
        double sa = Math.Sqrt(p.Average(v => Math.Pow(v.A - a, 2)));
        double sb = Math.Sqrt(p.Average(v => Math.Pow(v.B - b, 2)));
        if (Math.Min(sa, sb) < 1) return p.Average(v => Math.Abs(v.A - v.B));
        double correlation = p.Average(v => (v.A - a) * (v.B - b)) / (sa * sb);
        return Math.Max(p.Average(v => Math.Abs((v.A - a) * sb / sa + b - v.B)), 64 * (1 - correlation));
    }
}
