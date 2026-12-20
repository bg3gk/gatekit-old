using System.Text.Json;
using System.Text.RegularExpressions;
namespace Geometry;

static class CaptureSet
{
    static readonly string[] Standard = ["back-gameplay", "rear-three-quarter", "left", "right"];
    public static void Collect(string runRoot, string manifest, string output)
    {
        var sourceFile = Path.Combine(output, "sources.json");
        var previous = File.Exists(sourceFile) ? JsonSerializer.Deserialize<Dictionary<string, string>>(File.ReadAllText(sourceFile))! : new Dictionary<string, string>();
        var selected = new SortedDictionary<string, (string dir, string run, string[] views)>();
        var runs = new DirectoryInfo(runRoot);
        if (runs.Name != "runs" || runs.Parent?.Parent == null) throw new ArgumentException("Expected an instance runs directory");
        foreach (var entry in JsonDocument.Parse(File.ReadAllText(manifest)).RootElement.EnumerateArray())
        {
            string instance = entry.TryGetProperty("instance", out var i) ? i.GetString()! : runs.Parent.Name, run = entry.GetProperty("run").GetString()!;
            if (!Regex.IsMatch(instance, "^[a-z0-9][a-z0-9-]*$") || !Regex.IsMatch(run, @"^\d{8}-\d{6}-[A-Za-z0-9][A-Za-z0-9_-]*$")) throw new InvalidDataException("Invalid run source");
            string folder = Path.Combine(runs.Parent.Parent.FullName, instance, "runs", run);
            var views = entry.TryGetProperty("views", out var v) ? v.EnumerateArray().Select(e => e.GetString()!).ToArray() : Standard;
            if (views.Length == 0 || views.Distinct(StringComparer.OrdinalIgnoreCase).Count() != views.Length ||
               views.Any(view => !Regex.IsMatch(view, @"\A[A-Za-z0-9][A-Za-z0-9_-]*\z"))) throw new InvalidDataException("Invalid view set");
            var skip = entry.TryGetProperty("exclude", out var s) ? s.EnumerateArray().Select(e => e.GetString()).ToHashSet() : [];
            foreach (var path in Directory.GetFiles(folder, "*.json"))
            {
                var key = Path.GetFileNameWithoutExtension(path);
                if (skip.Contains(key) || !File.Exists(Path.Combine(folder, key + "-camera.json")) || File.Exists(Path.Combine(folder, key + "-unverified.txt")) || views.Any(v => !File.Exists(Path.Combine(folder, key + "-" + v + ".png")))) continue;
                selected[key] = (folder, run, views);
            }
        }
        if (selected.Count == 0) throw new InvalidDataException("No complete cases in supplied capture manifest");
        Directory.CreateDirectory(output);
        void Copy(string dir, string file)
        {
            var dst = Path.Combine(output, file); var pending = dst + "." + Guid.NewGuid().ToString("N") + ".copying";
            try { File.Copy(Path.Combine(dir, file), pending); File.Move(pending, dst, true); } finally { File.Delete(pending); }
        }
        foreach (var (key, row) in selected)
        {
            Copy(row.dir, key + ".json"); Copy(row.dir, key + "-camera.json"); foreach (var view in row.views) Copy(row.dir, key + "-" + view + ".png");
            foreach (var suffix in new[] { "-walking.png", "-walking-meta.json" }) { string f = key + suffix; if (File.Exists(Path.Combine(row.dir, f))) Copy(row.dir, f); else if (previous.ContainsKey(key)) File.Delete(Path.Combine(output, f)); }
        }
        foreach (var key in previous.Keys.Except(selected.Keys))
        {
            if (Path.GetFileName(key) != key || key.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0) throw new InvalidDataException("Invalid previous manifest key");
            foreach (var suffix in Standard.Select(v => "-" + v + ".png").Concat([".json", "-camera.json", "-walking.png", "-walking-meta.json"])) File.Delete(Path.Combine(output, key + suffix));
        }
        File.WriteAllText(sourceFile, JsonSerializer.Serialize(selected.ToDictionary(e => e.Key, e => e.Value.run), new JsonSerializerOptions { WriteIndented = true }));
    }
}
