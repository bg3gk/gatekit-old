using System.Text.Json;
using GateKit.Platform;

namespace Geometry;

static class Sharpness
{
    static IEnumerable<object> Regions(string path, JsonElement regions)
    {
        var image = ImageReader.Read(File.ReadAllBytes(path));
        double Luma(int x, int y)
        {
            int offset = 4 * (y * image.Width + x);
            return .2126 * image.Bgra[offset + 2] + .7152 * image.Bgra[offset + 1] + .0722 * image.Bgra[offset];
        }

        foreach (var region in regions.EnumerateObject())
        {
            var rect = region.Value.EnumerateArray().Select(value => value.GetInt32()).ToArray();
            if (rect.Length != 4 || rect[0] < 1 || rect[1] < 1 || rect[2] <= 0 || rect[3] <= 0 ||
                (long)rect[0] + rect[2] >= image.Width || (long)rect[1] + rect[3] >= image.Height)
                throw new InvalidDataException($"Region {region.Name} exceeds the native frame.");

            double sum = 0;
            for (int y = rect[1]; y < rect[1] + rect[3]; y++)
            for (int x = rect[0]; x < rect[0] + rect[2]; x++)
                sum += Math.Abs(4 * Luma(x, y) - Luma(x - 1, y) - Luma(x + 1, y) - Luma(x, y - 1) - Luma(x, y + 1));
            yield return new { file = Path.GetFileName(path), region = region.Name, rect,
                meanAbsoluteLumaLaplacian = Math.Round(sum / ((double)rect[2] * rect[3]), 4) };
        }
    }

    static void Write(string path, IEnumerable<object> rows) =>
        File.WriteAllText(path, JsonSerializer.Serialize(rows, new JsonSerializerOptions { WriteIndented = true }));

    public static void Measure(string image, string regions, string output)
    {
        using var config = JsonDocument.Parse(File.ReadAllText(regions));
        Write(output, Regions(image, config.RootElement));
    }

    public static void Measure(string dir)
    {
        using var config = JsonDocument.Parse(File.ReadAllText(Path.Combine(dir, "regions.json")));
        var samples = from entry in config.RootElement.EnumerateObject()
                      from suffix in new[] { "-before", "-before-repeat", "", "-repeat" }
                      from row in Regions(Path.Combine(dir, entry.Name + suffix + ".png"), entry.Value)
                      select row;
        Write(Path.Combine(dir, "sharpness.json"), samples);
    }
}
