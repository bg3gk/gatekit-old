using System.Numerics;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using GateKit.Json;

namespace Geometry;

static class EquipmentClearance
{
    const float MaximumOffset = 0.12f;
    const float OffsetStep = 0.005f;
    const float NearSurface = 0.045f;
    const float HiddenAllowance = 0.35f;
    const int SampleCount = 256;
    internal sealed record PoseAdjustment(float[] inPlaneShift, float rollDegrees, float clearance, float hiddenFraction);
    internal sealed record SlotResult(string slot, float clearance, bool saturated,
        float initialHiddenFraction, float fittedHiddenFraction, string[] limitingSurfaces, PoseAdjustment? adjustment);
    internal sealed record Result(string[] missingMeshes, string[] unmeasuredCloth, int capturedClothMeshes, List<SlotResult> slots);
    static string SlotKey(string slot) => slot.StartsWith("belt", StringComparison.OrdinalIgnoreCase)
        ? slot.ToLowerInvariant() : slot;

    public static Result Measure(List<Piece> parts, Resources resources, JsonElement directions, bool suggestPose = false)
    {
        var garments = parts.Where(p => p.Kind is "body-or-armour" or "cloth").ToArray();
        var surfaces = garments.SelectMany(p => p.Faces).ToArray();
        if (surfaces.Length == 0) throw new InvalidDataException("Capture has no body or garment geometry.");

        var surface = new Tree(surfaces);
        var geometry = garments.Select(p => (p.Name, Surface: new Tree(p.Faces),
            Closed: Measures.Boundary(p.Faces) == 0)).ToArray();
        var solids = geometry.Where(p => p.Closed).Select(p => p.Surface).ToArray();
        var rows = new List<SlotResult>();
        foreach (var item in parts.Where(p => p.Kind is "weapon" or "shield" or "consumable")
            .GroupBy(p => p.Slot ?? p.Bone))
        {
            if (!directions.TryGetProperty(item.Key, out var axis))
                throw new InvalidDataException($"Missing outward direction for {item.Key}.");
            var outward = Resources.Vec(axis);
            if (!float.IsFinite(outward.LengthSquared()) || outward.LengthSquared() < 1e-6f)
                throw new InvalidDataException($"Invalid outward direction for {item.Key}.");
            outward = Vector3.Normalize(outward);

            var faces = item.SelectMany(p => p.Faces).ToList();
            if (faces.Count == 0) continue;
            var (points, area) = Measures.Samples(faces, SampleCount);
            if (area <= 0 || !float.IsFinite(area))
                throw new InvalidDataException($"Invalid surface area for {item.Key}.");

            var itemSurface = new Tree(faces);
            var hits = new List<(float t, Vector3 normal)>();
            var outer = points.Where(point => !Blocked(itemSurface, point, float.PositiveInfinity)).ToArray();
            if (outer.Length == 0)
                throw new InvalidDataException($"Cannot sample outward surface for {item.Key}.");
            var anchor = item.First().Anchor;

            bool Blocked(Tree mesh, Vector3 point, float range)
            {
                hits.Clear();
                mesh.Rays(point, outward, 0.0005f, range, hits);
                return hits.Count > 0;
            }

            float HiddenFraction(float offset, Tree mesh, IReadOnlyList<Tree> closedMeshes,
                Vector3 lateral = default, float roll = 0)
            {
                var shift = lateral + outward * offset;
                var rotation = Quaternion.CreateFromAxisAngle(outward, roll * MathF.PI / 180);
                var hidden = 0;
                foreach (var sample in outer)
                {
                    var point = (roll == 0 ? sample : anchor + Vector3.Transform(sample - anchor, rotation)) + shift;
                    if (Blocked(mesh, point, NearSurface) || closedMeshes.Any(solid => solid.Inside(point))) hidden++;
                }
                return (float)hidden / outer.Length;
            }

            // Test the visible side of the item at each candidate position.
            // Nearby cloth can cover the item even when its surface is open.
            var initialHidden = HiddenFraction(0, surface, solids);
            var fittedHidden = initialHidden;
            var steps = (int)MathF.Round(MaximumOffset / OffsetStep);
            var candidate = 0;
            while (fittedHidden > HiddenAllowance && candidate < steps)
                fittedHidden = HiddenFraction(++candidate * OffsetStep, surface, solids);
            var saturated = fittedHidden > HiddenAllowance;
            var limitingSurfaces = saturated ? geometry
                .Where(p => HiddenFraction(MaximumOffset, p.Surface, p.Closed ? [p.Surface] : []) > .05f)
                .Select(p => p.Name).Distinct(StringComparer.Ordinal).Order(StringComparer.Ordinal).ToArray() : [];
            var clearance = candidate * OffsetStep;
            PoseAdjustment? adjustment = null;
            if (suggestPose && candidate > 0)
            {
                var reference = Math.Abs(outward.Y) < .97f ? Vector3.UnitY : Vector3.UnitZ;
                var side = Vector3.Normalize(Vector3.Cross(reference, outward));
                var up = Vector3.Cross(outward, side);
                var best = clearance;
                var moves = new[] { Vector3.Zero, side * .015f, side * -.015f, up * .012f, up * -.012f };
                foreach (var move in moves)
                foreach (var roll in new[] { 0f, -7f, 7f })
                {
                    if (move == Vector3.Zero && roll == 0) continue;
                    var cost = .35f * move.Length() + .001f * Math.Abs(roll);
                    for (var step = 0; step <= 7 && step * OffsetStep + cost < best; step++)
                    {
                        var depth = step * OffsetStep;
                        var hidden = HiddenFraction(depth, surface, solids, move, roll);
                        if (hidden > HiddenAllowance) continue;
                        best = depth + cost;
                        adjustment = new(Resources.Arr(move), roll, depth, hidden);
                        break;
                    }
                }
            }
            rows.Add(new(SlotKey(item.Key), clearance, saturated, initialHidden, fittedHidden, limitingSurfaces, adjustment));
        }
        return new(resources.Missing.ToArray(), resources.UnmeasuredCloth.Order(StringComparer.Ordinal).ToArray(),
            resources.CapturedClothMeshes, rows);
    }

    static IEnumerable<(string Directory, JsonElement Job)> ReadJobs(string source)
    {
        var manifests = Directory.Exists(source)
            ? Directory.EnumerateFiles(source, "manifest.json", SearchOption.AllDirectories).Order(StringComparer.Ordinal)
            : new[] { source }.Order(StringComparer.Ordinal);
        foreach (var manifest in manifests)
        {
            var directory = Path.GetDirectoryName(Path.GetFullPath(manifest))!;
            using var document = JsonDocument.Parse(File.ReadAllText(manifest));
            foreach (var job in document.RootElement.EnumerateArray()) yield return (directory, job);
        }
    }

    public static void FitBatch(Resources resources, string source, string output)
    {
        var results = new SortedDictionary<string, (JsonElement Predicate, float Distance, bool Unverified)>(StringComparer.Ordinal);
        var reports = new List<object>();
        foreach (var (directory, job) in ReadJobs(source))
        {
            var path = job.GetProperty("capture").GetString()!;
            if (!job.TryGetProperty("neutralClearance", out var neutral) || neutral.ValueKind != JsonValueKind.True)
                throw new InvalidDataException($"Capture {path} must be measured with garment clearance set to zero.");
            using var capture = JsonDocument.Parse(File.ReadAllText(Path.Combine(directory, path)));
            var directions = job.GetProperty("directions");
            Result measured;
            string? error = null;
            try
            {
                measured = Measure(resources.Render(capture.RootElement), resources, directions);
            }
            catch (InvalidDataException exception)
            {
                measured = new(resources.Missing.ToArray(), resources.UnmeasuredCloth.Order(StringComparer.Ordinal).ToArray(),
                    resources.CapturedClothMeshes, []);
                error = exception.Message;
            }
            var bySlot = measured.slots.ToDictionary(result => result.slot, StringComparer.Ordinal);
            var armour = job.GetProperty("armourVisuals").EnumerateArray()
                .Select(value => value.GetString()!).Distinct().Order(StringComparer.Ordinal).ToArray();
            var posture = job.TryGetProperty("posture", out var state) ? state.GetString() : "standing";
            if (posture is not ("standing" or "sneaking"))
                throw new InvalidDataException($"Capture {path} has an unsupported posture.");
            foreach (var visual in job.GetProperty("visuals").EnumerateObject())
            {
                var slot = SlotKey(visual.Name);
                var when = new Dictionary<string, object>
                {
                    ["skeleton"] = job.GetProperty("skeleton").GetString()!,
                    ["slot"] = slot,
                    ["visual"] = visual.Value.GetString()!,
                    ["drawn"] = false,
                    ["posture"] = posture
                };
                when["armourKey"] = armour.Length == 0 ? "none" : string.Join(",", armour);
                var predicate = JsonSerializer.SerializeToElement(when);
                var key = predicate.GetRawText();
                var previous = results.GetValueOrDefault(key);
                var available = bySlot.TryGetValue(slot, out var result);
                var unverified = previous.Unverified || !available || result!.saturated
                    || measured.missingMeshes.Length > 0 || measured.unmeasuredCloth.Length > 0;
                results[key] = (predicate, Math.Max(previous.Distance, result?.clearance ?? 0), unverified);
            }
            reports.Add(new { capture = path, measured, error });
        }
        var rules = results.Where(entry => !entry.Value.Unverified).Select(entry => new
        {
            id = "auto-clearance-" + Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(entry.Key))),
            when = entry.Value.Predicate,
            set = new { clearance = entry.Value.Distance }
        }).ToArray();
        File.WriteAllText(Path.Combine(output, "clearance-rules.json"), JsonText.Format(JsonSerializer.SerializeToNode(new { version = 1, rules })!));
        File.WriteAllText(Path.Combine(output, "clearance-report.json"), JsonText.Format(JsonSerializer.SerializeToNode(new
        {
            allManifestCasesFitted = results.Count > 0 && rules.Length == results.Count,
            fitted = rules.Length,
            unverified = results.Values.Where(row => row.Unverified).Select(row => row.Predicate),
            captures = reports
        })!));
    }
}
