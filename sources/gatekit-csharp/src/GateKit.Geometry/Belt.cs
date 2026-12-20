using System.Numerics;
using System.Text.Json;
namespace Geometry;

static class Belt
{
    static string[] Landmarks(Resources resources,JsonElement row)
    {
        if(row.TryGetProperty("beltLandmarks",out var configured))
            return configured.EnumerateArray().Select(value=>value.GetString()!).ToArray();
        var useSockets=resources.Joints.ContainsKey("Dummy_Sheath_Hip_L") && resources.Joints.ContainsKey("Dummy_Sheath_Hip_R");
        return [useSockets?"Dummy_Sheath_Hip_L":"Hip_L",useSockets?"Dummy_Sheath_Hip_R":"Hip_R","Spine1_M","Root_M"];
    }
    public static object Measure(List<Piece> parts, Resources resources, JsonElement row, float height = 0, float min = -.2f, float max = .12f, JsonElement? config = null)
    {
        string[] names = Landmarks(resources,row);
        var joints = resources.Joints; Vector3 origin = (joints[names[0]] + joints[names[1]]) / 2, up = Vector3.Normalize(joints[names[2]] - joints[names[3]]);
        var garments = parts.Where(p => p.Kind is "cloth" or "body-or-armour").Where(p => p.Torso.Count > 0).Select(p => (p.Name, tree: new Tree(p.Torso))).ToArray(); List<object> result = [];
        foreach (var group in parts.Where(p => p.Kind == "consumable").GroupBy(p => p.Bone))
        {
            var (points, _) = Measures.Samples(group.SelectMany(p => p.Faces).ToList(), 2400);
            for (int i = 0; i < points.Length; i++) points[i] += up * height;
            var mean = points.Aggregate(Vector3.Zero, (v, p) => v + p) / points.Length; var radial = mean - origin - up * height; var outward = Vector3.Normalize(radial - Vector3.Dot(radial, up) * up); var side = Vector3.Cross(up, outward);
            var heights = points.Select(p => Vector3.Dot(p, up)); float bottom = Measures.Q(heights, .45), top = Measures.Q(heights, .85), deep = Measures.Q(points.Select(p => Vector3.Dot(p, outward)), .3);
            var mount = points.Where(p => Vector3.Dot(p, up) >= bottom && Vector3.Dot(p, up) <= top && Vector3.Dot(p, outward) <= deep).ToArray();
            List<float> gaps = []; var supporting = new Dictionary<string, int>(); var normal = Vector3.Zero;
            foreach (var p in mount)
            {
                float last = min; Vector3 nearest = Vector3.Zero; string? target = null; foreach (var g in garments)
                {
                    List<(float t, Vector3 normal)> hits = []; g.tree.Rays(p, outward, last, max, hits); foreach (var h in hits) if (h.t > last) { last = h.t; nearest = Vector3.Normalize(h.normal); target = g.Name; }
                }
                if (target != null) { gaps.Add(-100 * last); supporting[target] = supporting.GetValueOrDefault(target) + 1; normal += Vector3.Dot(nearest, outward) < 0 ? -nearest : nearest; }
            }
            var quant = gaps.Count > 0 ? new[] { Measures.Q(gaps, .1), Measures.Q(gaps, .5), Measures.Q(gaps, .9) } : null;
            double[,] cov = new double[3, 3]; foreach (var p in points) { var v = p - mean; for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) cov[i, j] += v[i] * v[j]; }
            var (values, axes) = Principal(cov); var surf = normal.LengthSquared() > 1e-12 ? Vector3.Normalize(normal) : Vector3.Zero;
            double Angle(Vector3 u, Vector3 v) => Math.Acos(Math.Clamp(Math.Abs(Vector3.Dot(u, v)), 0, 1)) * 180 / Math.PI;
            result.Add(new { slot = group.Key, mesh = group.First().Name, inwardSamples = mount.Length, hits = gaps.Count, signedGapCmP10MedianP90 = quant, suggestedInwardShiftCm = quant == null || config == null ? (float?)null : Math.Min(quant[1] - config.Value.GetProperty("desiredGapCm").GetSingle(), quant[0] + config.Value.GetProperty("allowedInnerCm").GetSingle()), supportingSurfaces = supporting, outwardWorld = Resources.Arr(outward), garmentNormalWorld = Resources.Arr(surf), widthAcrossBeltCm = 100 * (points.Max(p => Vector3.Dot(p, side)) - points.Min(p => Vector3.Dot(p, side))), longAxisToUpDeg = Angle(axes[2], up), flatFaceToGarmentDeg = values[0] < .35 * values[1] && surf != Vector3.Zero ? (double?)Angle(axes[0], surf) : null });
        }
        return result;
    }
    public static object Dimensions(List<Piece> parts, Resources r, JsonElement row, string? wickPath)
    {
        var catalog = wickPath == null ? new Dictionary<string, JsonElement>() : JsonSerializer.Deserialize<Dictionary<string, JsonElement>>(File.ReadAllText(wickPath))!;
        string[] n = Landmarks(r,row);
        Vector3 origin = (r.Joints[n[0]] + r.Joints[n[1]]) / 2, up = Vector3.Normalize(r.Joints[n[2]] - r.Joints[n[3]]); List<object> rows = [];
        foreach (var p in parts.Where(p => p.Kind == "consumable"))
        {
            var part = row.GetProperty("parts").EnumerateArray().First(t => t.GetProperty("bone").GetString() == p.Bone); var rot = part.GetProperty("q"); var q = Quaternion.Inverse(new Quaternion(rot[0].GetSingle(), rot[1].GetSingle(), rot[2].GetSingle(), rot[3].GetSingle())); var pos = Resources.Vec(part.GetProperty("p"));
            var v = p.Faces.SelectMany(t => new[] { t.A, t.B, t.C }).Distinct().ToArray(); var skin = new List<Vector3>(); var local = new List<Vector3>(); var id = part.GetProperty("id").GetString()!;
            Vector3 lo = new(float.PositiveInfinity), hi = new(float.NegativeInfinity); if (catalog.TryGetValue(id, out var shell)) { lo = Resources.Vec(shell.GetProperty("wickBounds")[0]) - new Vector3(1e-5f); hi = Resources.Vec(shell.GetProperty("wickBounds")[1]) + new Vector3(1e-5f); }
            foreach (var point in v) { var xyz = Vector3.Transform(point - pos, q) / p.Scale; if (catalog.ContainsKey(id) && xyz.X >= lo.X && xyz.Y >= lo.Y && xyz.Z >= lo.Z && xyz.X <= hi.X && xyz.Y <= hi.Y && xyz.Z <= hi.Z) continue; skin.Add(point); local.Add(xyz * p.Scale); }
            var span = local.Aggregate(Vector3.Max) - local.Aggregate(Vector3.Min); float Top(Vector3 x) => 100 * Vector3.Dot(x - origin, up);
            rows.Add(new { slot = p.Slot, visual = p.Name, bodySpanCm = 100 * Math.Max(span.X, Math.Max(span.Y, span.Z)), bodyCenterAbovePelvisCm = (skin.Max(Top) + skin.Min(Top)) / 2, fuseAboveBodyCm = v.Max(Top) - skin.Max(Top) });
        }
        return rows;
    }
    public static object Fit(List<Piece> parts, Resources r, JsonElement row, JsonElement config)
    {
        var weights = config.GetProperty("score"); float Weight(string field) => weights.GetProperty(field).GetSingle();
        var limits = config.GetProperty("fitRayMetres");
        var trials = new List<(float h, float score, float?[] gaps)>();
        foreach (var h in config.GetProperty("heights").EnumerateArray().Select(x => x.GetSingle()))
        {
            var slots = JsonSerializer.SerializeToElement(Measure(parts, r, row, h, limits[0].GetSingle(), limits[1].GetSingle(), config)); if (slots.GetArrayLength() != config.GetProperty("fitSlotCount").GetInt32()) throw new InvalidDataException("Visible item count differs from configured fit slots");
            var penalties = new List<float>(); var gaps = new List<float?>(); foreach (var item in slots.EnumerateArray())
            {
                var q = item.GetProperty("signedGapCmP10MedianP90"); if (q.ValueKind == JsonValueKind.Null) { penalties.Add(Weight("missing")); gaps.Add(null); continue; }
                float frac = (float)item.GetProperty("hits").GetInt32() / Math.Max(1, item.GetProperty("inwardSamples").GetInt32()); gaps.Add(q[1].GetSingle());
                penalties.Add(Weight("partial") * (1 - frac) + Math.Min(Weight("maxSpread"), Weight("spread") * (q[2].GetSingle() - q[0].GetSingle())) + Weight("median") * Math.Abs(q[1].GetSingle()));
            }
            var valid = gaps.Where(x => x.HasValue).Select(x => x!.Value).ToArray(); float irregular = valid.Zip(valid.Skip(1), (v, w) => Math.Abs(v - w)).DefaultIfEmpty().Max();
            float score = penalties.Max() + Weight("average") * penalties.Average() + Weight("height") * Math.Abs(h) + Math.Max(0, irregular - Weight("neighborDifference")) * Weight("neighbor") + Math.Max(0, valid.DefaultIfEmpty().Max() - Weight("retreat")) * Weight("retreatWeight");
            trials.Add((h, score, gaps.ToArray())); if (h == 0 && score <= config.GetProperty("acceptableScore").GetSingle()) break;
        }
        var best = trials.MinBy(t => t.score); var supported = best.gaps.Where(v => v.HasValue).Select(v => v!.Value).ToArray(); if (supported.Length == 0) throw new InvalidDataException("Missing torso support");
        var median = Measures.Q(supported, .5); return new { rig = row.GetProperty("rig"), height = best.h, adjust = best.gaps.Select(v => (config.GetProperty("fitTargetCm").GetSingle() - (v ?? median)) / 100), trials = trials.Select(t => new { height = t.h, score = t.score, gaps = t.gaps }) };
    }
    static (double[], Vector3[]) Principal(double[,] m)
    {
        double[,] v = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } }; for (int k = 0; k < 30; k++)
        {
            int p = 0, q = 1; foreach (var (i, j) in new[] { (0, 2), (1, 2) }) if (Math.Abs(m[i, j]) > Math.Abs(m[p, q])) (p, q) = (i, j);
            if (Math.Abs(m[p, q]) < 1e-12) break;
            double phi = .5 * Math.Atan2(2 * m[p, q], m[q, q] - m[p, p]), c = Math.Cos(phi), s = Math.Sin(phi);
            for (int i = 0; i < 3; i++) { double x = m[i, p], y = m[i, q]; m[i, p] = c * x - s * y; m[i, q] = s * x + c * y; }
            for (int i = 0; i < 3; i++) { double x = m[p, i], y = m[q, i]; m[p, i] = c * x - s * y; m[q, i] = s * x + c * y; x = v[i, p]; y = v[i, q]; v[i, p] = c * x - s * y; v[i, q] = s * x + c * y; }
        }
        int[] sorted = Enumerable.Range(0, 3).OrderBy(i => m[i, i]).ToArray(); return (sorted.Select(i => m[i, i]).ToArray(), sorted.Select(i => new Vector3((float)v[0, i], (float)v[1, i], (float)v[2, i])).ToArray());
    }
}


