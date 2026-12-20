using System.Numerics;
using System.Text.Json;
namespace Geometry;

static class Suspension
{
    public static object Read(List<Piece> parts, Resources res, JsonElement row)
    {
        Vector3 Joint(params string[] names) { foreach (var name in names) if (res.Joints.TryGetValue(name, out var p)) return p; throw new InvalidDataException("No bone from " + string.Join(", ", names)); }
        Vector3 l = Joint("Hip_L", "Dummy_Sheath_Hip_L", "Dummy_Sheath_Lower_L"), r = Joint("Hip_R", "Dummy_Sheath_Hip_R", "Dummy_Sheath_Lower_R"), mid = (l + r) / 2;
        var side = Vector3.Normalize(l - r); var delta = Joint("Spine1_M", "Chest_M", "Dummy_Sheath_Upper_L") - Joint("Root_M", "Dummy_Sheath_Lower_L"); var up = Vector3.Normalize(delta - side * Vector3.Dot(side, delta)); var back = Vector3.Normalize(Vector3.Cross(side, up));
        var body = new Tree(parts.Where(p => p.Kind is "body-or-armour" or "cloth").SelectMany(p => p.Faces)); List<object> result = [];
        foreach (var p in parts.Where(p => p.Name.Contains("Crossbow", StringComparison.OrdinalIgnoreCase) && p.Slot != null))
        {
            var a = row.GetProperty("parts").EnumerateArray().First(x => x.GetProperty("bone").GetString() == p.Bone && x.TryGetProperty("equipment", out var e) && e.ValueKind == JsonValueKind.Object && e.GetProperty("slot").GetString() == p.Slot);
            var q = a.GetProperty("q"); var rotation = Quaternion.Normalize(new Quaternion(q[0].GetSingle(), q[1].GetSingle(), q[2].GetSingle(), q[3].GetSingle())); var M = Vector3.Transform(Vector3.UnitY, rotation); var rail = Vector3.Transform(Vector3.UnitZ, rotation);
            float sign = p.Slot == "RangedOffHand" ? 1 : -1; bool hip = p.Bone.Contains("Hip_"); var refNormal = hip ? side * sign : back;
            var samples = p.Faces.SelectMany(t => new[] { t.A, t.B, t.C }).Distinct().ToArray(); var pos = Resources.Vec(a.GetProperty("p"));
            var values = samples.Select(v => Vector3.Dot(v - pos, rail)).ToArray(); var radii = new List<float>(); var angles = new List<float>();
            for (int i = 0; i < 7; i++)
            {
                float station = Measures.Q(values, .2 + i * .1);
                var near = samples.OrderBy(v => Math.Abs(Vector3.Dot(v - pos, rail) - station)).Take(Math.Max(4, samples.Length / 18)).ToArray(); Vector3 pivot = near.Aggregate(Vector3.Zero, (u, v) => u + v) / near.Length;
                var hits = new List<(float t, Vector3 normal)>(); body.Rays(pivot, refNormal, -.35f, .15f, hits); if (hits.Count == 0) continue;
                var best = hits.MaxBy(h => h.t); radii.Add(-100 * best.t); var n = Vector3.Normalize(best.normal); angles.Add((float)(180 / Math.PI * Math.Acos(Math.Clamp(Math.Abs(Vector3.Dot(n, M)), 0, 1))));
            }
            Vector3 grip = pos;
            if (a.TryGetProperty("childRig", out var id) && res.Bones(id.GetString()!).TryGetValue("Handle_M", out var handle)) grip += Vector3.Transform(handle.Rest.Translation * p.Scale, rotation);
            result.Add(new { mesh = p.Name, slot = p.Slot, target = p.Bone, atHip = hip, side = sign > 0 ? "left" : "right", gripOwnSideCm = 100 * sign * Vector3.Dot(grip - mid, side), stockOwnSideCm = 100 * sign * Vector3.Dot(samples.Aggregate(Vector3.Zero, (u, v) => u + v) / samples.Length - mid, side), upperFaceOutwardCosine = Vector3.Dot(M, refNormal), railOutOfPlaneDeg = 180 / Math.PI * Math.Asin(Math.Clamp(Math.Abs(Vector3.Dot(rail, refNormal)), 0, 1)), measuredStations = radii.Count, localSurfaceAngleDeg = angles.Count > 0 ? (float?)Measures.Q(angles, .5) : null, localSignedGapCm = radii });
        }
        return result;
    }
}

