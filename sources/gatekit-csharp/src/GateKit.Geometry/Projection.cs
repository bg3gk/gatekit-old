using System.Numerics;
using System.Text.Json;
using GateKit.Platform;
namespace Geometry;

static class Projection
{
    static Matrix4x4 Matrix(JsonElement j)
    {
        var v = j.EnumerateArray().SelectMany(e => e.ValueKind == JsonValueKind.Array ? e.EnumerateArray().ToArray() : new[] { e }).ToArray();
        if (v.Length != 16 || v.Any(e => e.ValueKind != JsonValueKind.Number || !float.IsFinite(e.GetSingle()))) throw new InvalidDataException("Invalid game camera matrix; restore a nonzero zoom range and recapture.");
        var x = v.Select(e => e.GetSingle()).ToArray(); return new(x[0], x[1], x[2], x[3], x[4], x[5], x[6], x[7], x[8], x[9], x[10], x[11], x[12], x[13], x[14], x[15]);
    }
    static void Raster(Vector3 a, Vector3 b, Vector3 c, int w, int h, float[] buffer)
    {
        if (a.Z <= 0 || b.Z <= 0 || c.Z <= 0) return;
        var u = b - a; var v = c - a; float det = u.X * v.Y - u.Y * v.X; if (Math.Abs(det) < 1e-7f) return;
        var min = Vector3.Min(a, Vector3.Min(b, c)); var max = Vector3.Max(a, Vector3.Max(b, c));
        for (int y = Math.Max(0, (int)Math.Floor(min.Y)); y <= Math.Min(h - 1, (int)Math.Ceiling(max.Y)); y++) for (int x = Math.Max(0, (int)Math.Floor(min.X)); x <= Math.Min(w - 1, (int)Math.Ceiling(max.X)); x++)
        {
            float px = x + .5f - a.X, py = y + .5f - a.Y, i = (px * v.Y - py * v.X) / det, j = (u.X * py - u.Y * px) / det;
            if (i >= 0 && j >= 0 && i + j <= 1) buffer[y * w + x] = Math.Max(buffer[y * w + x], a.Z + i * u.Z + j * v.Z);
        }
    }
    public static object Draw(List<Piece> parts, List<object> lines, string camera, string frame, string output, JsonElement profile)
    {
        var palette = profile.TryGetProperty("colours", out var configured) ? configured.EnumerateObject().ToDictionary(e => e.Name, e => e.Value.EnumerateArray().Select(v => v.GetByte()).ToArray()) : new Dictionary<string, byte[]>();
        byte[][] fallback = [[235, 255, 0], [0, 240, 255], [253, 50, 228], [60, 255, 65], [255, 163, 24], [199, 119, 255]];
        using var jd = JsonDocument.Parse(File.ReadAllText(camera)); var c = jd.RootElement; var view = Matrix(c.GetProperty("view")); var projection = Matrix(c.GetProperty("projection"));
        if (Math.Abs(projection.GetDeterminant()) < 1e-10) throw new InvalidDataException("Degenerate projection: use a nonzero camera zoom interval");
        var m = view * projection; var img = ImageReader.Read(File.ReadAllBytes(frame)); int w = Math.Min(960, img.Width), h = (int)Math.Round(img.Height * (double)w / img.Width);
        Vector3 Project(Vector3 p) { var t = Vector4.Transform(new Vector4(p, 1), m); return new((t.X / t.W + 1) * w / 2, (1 - t.Y / t.W) * h / 2, 1 / t.W); }
        var raw = new byte[4 * w * h]; for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) Array.Copy(img.Bgra, 4 * (y * img.Height / h * img.Width + x * img.Width / w), raw, 4 * (y * w + x), 4);
        float[] nearest = new float[w * h]; int[] owner = Enumerable.Repeat(-1, w * h).ToArray(); var masks = new Dictionary<int, float[]>();
        for (int i = 0; i < parts.Count; i++)
        {
            var surface = new float[w * h]; var p = parts[i]; foreach (var t in p.Faces) Raster(Project(t.A), Project(t.B), Project(t.C), w, h, surface);
            for (int j = 0; j < surface.Length; j++) if (surface[j] > nearest[j]) { nearest[j] = surface[j]; owner[j] = i; }
            if (p.Slot != null) masks[i] = surface;
        }
        var coloured = (byte[])raw.Clone(); List<object> rows = [];
        foreach (var (i, depth) in masks)
        {
            var part = parts[i]; string? slot = part.Slot; byte[] col = palette.GetValueOrDefault(slot ?? "") ?? fallback[i % fallback.Length];
            var without = Path.Combine(Path.GetDirectoryName(frame)!, Path.GetFileNameWithoutExtension(frame) + "-without-" + slot + ".png");
            var removed = File.Exists(without) ? ImageReader.Read(File.ReadAllBytes(without)) : null;
            if (removed != null && (removed.Width != img.Width || removed.Height != img.Height)) throw new InvalidDataException("Unmatched reference image dimensions");
            int n = 0, visible = 0, changed = 0; var hidden = new Dictionary<string, int>();
            for (int y = 1; y < h - 1; y++) for (int x = 1; x < w - 1; x++)
            {
                int j = y * w + x; if (depth[j] <= 0) continue; n++; if (owner[j] == i) visible++; else if (owner[j] >= 0) { var o = parts[owner[j]]; var key = o.Name + "@" + o.Bone; hidden[key] = hidden.GetValueOrDefault(key) + 1; }
                if (removed != null)
                {
                    int k = 4 * (y * img.Height / h * img.Width + x * img.Width / w); int max = 0; for (int ch = 0; ch < 3; ch++) max = Math.Max(max, Math.Abs(raw[4 * j + ch] - removed.Bgra[k + ch]));
                    if (max >= 16) { changed++; for (int ch = 0; ch < 3; ch++) coloured[4 * j + ch] = (byte)(raw[4 * j + ch] * .25 + col[2 - ch] * .75); continue; }
                }
                if (owner[j] != i && (x + y) / 3 % 2 == 0 && (depth[j - 1] == 0 || depth[j + 1] == 0 || depth[j - w] == 0 || depth[j + w] == 0))
                    for (int ch = 0; ch < 3; ch++) coloured[4 * j + ch] = col[2 - ch];
            }
            rows.Add(new { item = part.Name, slot, pixels = n, visiblePixels = visible, visiblePct = n > 0 ? 100d * visible / n : (double?)null, occludedByPixels = hidden, visibleChangedPixels = removed == null ? (int?)null : changed });
        }
        var overlay = (byte[])raw.Clone(); foreach (var line in JsonSerializer.SerializeToElement(lines).EnumerateArray())
        {
            string kind = line.GetProperty("kind").GetString()!; foreach (var s in line.GetProperty("segments").EnumerateArray())
            {
                var a = Project(Resources.Vec(s[0])); var b = Project(Resources.Vec(s[1])); if (a.Z <= 0 || b.Z <= 0) continue;
                int count = (int)Math.Clamp(Vector3.Distance(a, b) + 1, 1, 4096); for (int i = 0; i <= count; i++)
                {
                    var p = Vector3.Lerp(a, b, (float)i / count); int x = (int)p.X, y = (int)p.Y; if (x < 0 || x >= w || y < 0 || y >= h) continue; int j = 4 * (y * w + x); bool advisory = kind is "effect" or "hair" or "foliage"; overlay[j] = (byte)(advisory ? 255 : 37); overlay[j + 1] = (byte)(advisory ? 128 : 28); overlay[j + 2] = (byte)(advisory ? 173 : 255);
                    if (!advisory) Array.Copy(overlay, j, coloured, j, 3);
                }
            }
        }
        ImageFiles.Save(new Screenshot(w, h, coloured), Path.Combine(output, "visible-colours.png")); ImageFiles.Save(new Screenshot(w, h, overlay), Path.Combine(output, "overlay.png"));
        var errors = new List<float>(); if (c.TryGetProperty("anchors", out var anchors)) foreach (var entry in anchors.EnumerateArray())
        {
            var engine = entry.GetProperty("engine"); if (!engine.TryGetProperty("inFront", out var front) || front.ValueKind != JsonValueKind.True) continue; var p = Project(Resources.Vec(entry.GetProperty("world")));
            errors.Add(Vector2.Distance(new(p.X, p.Y), new(engine.GetProperty("u").GetSingle() * w, engine.GetProperty("v").GetSingle() * h)));
        }
        return new { size = new[] { w, h }, opaqueTriangleProjection = rows, calibrationAnchors = errors.Count, maxEngineProjectionDeltaPx = errors.Count == 0 ? (float?)null : errors.Max() };
    }
}

