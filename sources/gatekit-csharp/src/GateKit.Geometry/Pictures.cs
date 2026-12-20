using System.Net;
using System.Text.Json;
using GateKit.Platform;
namespace Geometry;

static class Pictures
{
    public static void Sheet(string manifest, string output)
    {
        var root = JsonDocument.Parse(File.ReadAllText(manifest)).RootElement; int columns = root.GetProperty("columns").GetInt32(), width = root.GetProperty("tileWidth").GetInt32(), height = root.GetProperty("tileHeight").GetInt32();
        var tiles = root.GetProperty("tiles").EnumerateArray().ToArray(); if (columns < 1 || width < 1 || height < 1 || tiles.Length == 0) throw new ArgumentException("Invalid tile layout");
        int w = checked(width * columns), h = checked(height * ((tiles.Length + columns - 1) / columns)); var pixels = new byte[checked(4 * w * h)];
        var baseDir = Path.GetDirectoryName(Path.GetFullPath(manifest))!; List<string> captions = [];
        for (int i = 0; i < tiles.Length; i++)
        {
            var t = tiles[i]; var path = Path.GetFullPath(t.GetProperty("file").GetString()!, baseDir); var image = ImageReader.Read(File.ReadAllBytes(path));
            var roi = t.TryGetProperty("crop", out var j) ? j.EnumerateArray().Select(a => a.GetInt32()).ToArray() : [0, 0, image.Width, image.Height];
            if (roi.Length != 4 || roi[0] < 0 || roi[1] < 0 || roi[2] <= 0 || roi[3] <= 0 || roi[0] + roi[2] > image.Width || roi[1] + roi[3] > image.Height) throw new ArgumentException("Invalid crop for " + path);
            float scale = Math.Min((float)width / roi[2], (float)height / roi[3]); int dw = (int)Math.Round(roi[2] * scale), dh = (int)Math.Round(roi[3] * scale);
            int cx = (i % columns) * width + (width - dw) / 2, cy = (i / columns) * height + (height - dh) / 2;
            for (int y = 0; y < dh; y++) for (int x = 0; x < dw; x++) { int src = 4 * ((roi[1] + y * roi[3] / dh) * image.Width + roi[0] + x * roi[2] / dw); Buffer.BlockCopy(image.Bgra, src, pixels, 4 * ((cy + y) * w + cx + x), 4); }
            captions.Add(WebUtility.HtmlEncode(t.TryGetProperty("caption", out var title) ? title.GetString() ?? "" : Path.GetFileName(path)));
        }
        ImageFiles.Save(new Screenshot(w, h, pixels), output);
        File.WriteAllText(Path.ChangeExtension(output, "html"), "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'><img style='max-width:100%' src='" + WebUtility.HtmlEncode(Path.GetFileName(output)) + "'><ol><li>" + string.Join("</li><li>", captions) + "</li></ol>");
    }
    public static void Silhouette(string input, string output)
    {
        var config = JsonDocument.Parse(File.ReadAllText(input)).RootElement; var dir = Path.GetDirectoryName(Path.GetFullPath(input))!;
        var imgs = new[] { "assembled", "withoutItem", "itemOnly", "background" }.Select(k => ImageReader.Read(File.ReadAllBytes(Path.GetFullPath(config.GetProperty(k).GetString()!, dir)))).ToArray(); var image = imgs[0];
        if (imgs.Any(i => i.Width != image.Width || i.Height != image.Height)) throw new InvalidDataException("Frame dimensions do not match");
        var crop = config.TryGetProperty("box", out var rect) ? rect.EnumerateArray().Select(x => x.GetInt32()).ToArray() : new[] { 0, 0, image.Width, image.Height };
        var colour = config.TryGetProperty("colour", out var color) ? color.EnumerateArray().Select(x => x.GetByte()).ToArray() : new byte[] { 203, 255, 0 };
        if (crop.Length != 4 || crop[0] < 0 || crop[1] < 0 || crop[2] > image.Width || crop[3] > image.Height || crop[2] <= crop[0] || crop[3] <= crop[1]) throw new ArgumentOutOfRangeException("box");
        int w = crop[2] - crop[0], h = crop[3] - crop[1]; var full = new byte[w * h]; var observed = new byte[w * h]; var pic = new byte[w * h * 4];
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++)
        {
            int src = 4 * ((crop[1] + y) * image.Width + x + crop[0]), i = y * w + x;
            for (int k = 0; k < 3; k++) { full[i] = Math.Max(full[i], (byte)Math.Abs(imgs[2].Bgra[src + k] - imgs[3].Bgra[src + k])); observed[i] = Math.Max(observed[i], (byte)Math.Abs(image.Bgra[src + k] - imgs[1].Bgra[src + k])); pic[4 * i + k] = (byte)(.55 * image.Bgra[src + k]); }
        }
        var rows = new Dictionary<int, object>(); foreach (int threshold in new[] { 8, 16, 24 })
        {
            int refCount = 0, inner = 0, seen = 0, seenInner = 0, outside = 0;
            for (int j = 0; j < full.Length; j++)
            {
                bool refPixel = full[j] >= threshold, visible = observed[j] >= threshold; int x = j % w, y = j / w;
                bool middle = refPixel && x > 0 && x < w - 1 && y > 0 && y < h - 1 && full[j - 1] >= threshold && full[j + 1] >= threshold && full[j - w] >= threshold && full[j + w] >= threshold;
                if (refPixel) refCount++; if (middle) inner++; if (visible && refPixel) seen++; if (visible && middle) seenInner++; if (visible && !refPixel) outside++;
                if (threshold != 16 || !refPixel) continue;
                if (visible) { for (int c = 0; c < 3; c++) pic[4 * j + c] = colour[2 - c]; }
                else if (!middle && (x + y) % 10 < 5) { pic[4 * j] = 40; pic[4 * j + 1] = 220; pic[4 * j + 2] = 255; }
            }
            if (inner < 30) throw new InvalidDataException("Reference has fewer than 30 interior pixels");
            rows[threshold] = new { referencePx = refCount, interiorPx = inner, visibleInteriorFraction = (double)seenInner / inner, visibleSilhouetteFraction = (double)seen / refCount, changedOutsideSilhouettePx = outside };
        }
        Directory.CreateDirectory(output); ImageFiles.Save(new Screenshot(w, h, pic), Path.Combine(output, "silhouette.png")); File.WriteAllText(Path.Combine(output, "silhouette.json"), JsonSerializer.Serialize(rows, new JsonSerializerOptions { WriteIndented = true }));
    }
}

