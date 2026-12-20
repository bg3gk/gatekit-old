using System.Numerics;
using System.Text.Json;

namespace Geometry;

static class ShieldCrossings
{
    const int SampleCount = 1024;
    const float SurfaceTolerance = 0.001f;

    public static object Measure(List<Piece> parts, JsonElement directions)
    {
        var shields = parts.Where(part => part.Kind == "shield").GroupBy(part => part.Slot ?? part.Bone);
        var weapons = parts.Where(part => part.Kind == "weapon").GroupBy(part => part.Slot ?? part.Bone);
        var rows = new List<object>();
        foreach (var shield in shields)
        {
            if (!directions.TryGetProperty(shield.Key, out var axis))
                throw new InvalidDataException($"Missing outward direction for shield {shield.Key}.");
            var normal = Resources.Vec(axis);
            if (!float.IsFinite(normal.LengthSquared()) || normal.LengthSquared() < 1e-6f)
                throw new InvalidDataException($"Invalid outward direction for shield {shield.Key}.");
            normal = Vector3.Normalize(normal);
            var surface = new Tree(shield.SelectMany(part => part.Faces));
            var intersections = new List<(float t, Vector3 normal)>();
            foreach (var weapon in weapons)
            {
                var (samples, _) = Measures.Samples(weapon.SelectMany(part => part.Faces).ToList(), SampleCount);
                var inside = 0;
                var beyond = 0;
                var farthest = 0f;
                var nearestBehind = float.PositiveInfinity;
                var rearOverlap = 0f;
                foreach (var point in samples)
                {
                    intersections.Clear();
                    surface.Rays(point, -normal, SurfaceTolerance, float.PositiveInfinity, intersections);
                    var backward = intersections.Count > 0 ? intersections.Min(hit => hit.t) : 0f;
                    if (backward > 0)
                        rearOverlap = MathF.Max(rearOverlap, intersections.Max(hit => hit.t));
                    intersections.Clear();
                    surface.Rays(point, normal, SurfaceTolerance, float.PositiveInfinity, intersections);
                    if (backward == 0)
                    {
                        if (intersections.Count > 0)
                            nearestBehind = MathF.Min(nearestBehind, intersections.Min(hit => hit.t));
                    }
                    else if (intersections.Count > 0)
                    {
                        inside++;
                    }
                    else
                    {
                        beyond++;
                        farthest = MathF.Max(farthest, backward);
                    }
                }
                rows.Add(new { shield = shield.Key, weapon = weapon.Key, inside, beyond,
                    tested = samples.Length, farthestOutwardMetres = farthest,
                    nearestBehindMetres = float.IsFinite(nearestBehind) ? (float?)nearestBehind : null,
                    maximumRearOverlapMetres = rearOverlap });
            }
        }
        return rows;
    }
}
