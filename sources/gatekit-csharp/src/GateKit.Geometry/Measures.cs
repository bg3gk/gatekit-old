using System.Numerics;
namespace Geometry;

class Bounds
{
    public Vector3 Lo = new(float.PositiveInfinity), Hi = new(float.NegativeInfinity);
    public void Add(Triangle t) { Lo = Vector3.Min(Lo, t.Min); Hi = Vector3.Max(Hi, t.Max); }
    public bool Overlap(Vector3 lo, Vector3 hi) => lo.X <= Hi.X && hi.X >= Lo.X && lo.Y <= Hi.Y && hi.Y >= Lo.Y && lo.Z <= Hi.Z && hi.Z >= Lo.Z;
    public float Dist2(Vector3 p) => Vector3.DistanceSquared(p, Vector3.Clamp(p, Lo, Hi));
    public bool Ray(Vector3 p, Vector3 d, float min, float max)
    {
        for (int i = 0; i < 3; i++)
        {
            if (Math.Abs(d[i]) < 1e-9) { if (p[i] < Lo[i] || p[i] > Hi[i]) return false; continue; }
            var l = (Lo[i] - p[i]) / d[i]; var h = (Hi[i] - p[i]) / d[i]; min = Math.Max(min, Math.Min(l, h)); max = Math.Min(max, Math.Max(l, h)); if (min > max) return false;
        }
        return true;
    }
}
class Tree
{
    public Bounds Box = new();
    readonly Triangle[] data; readonly int first, count; readonly Tree? a, b;
    public Tree(IEnumerable<Triangle> triangles) : this(triangles.ToArray(), 0, -1) { }
    Tree(Triangle[] t, int start, int length)
    {
        data = t; first = start; count = length < 0 ? t.Length : length; for (int i = first; i < first + count; i++) Box.Add(t[i]);
        if (count <= 12) return; var extent = Box.Hi - Box.Lo; var axis = extent.X > extent.Y ? 0 : 1; if (extent.Z > extent[axis]) axis = 2;
        Array.Sort(t, first, count, Comparer<Triangle>.Create((m, n) => (m.A[axis] + m.B[axis] + m.C[axis]).CompareTo(n.A[axis] + n.B[axis] + n.C[axis])));
        int take = count / 2; a = new(t, first, take); b = new(t, first + take, count - take);
    }
    public void Intersect(Triangle tri, Action<Vector3, Vector3> add)
    {
        if (!Box.Overlap(tri.Min, tri.Max)) return;
        if (a != null) { a.Intersect(tri, add); b!.Intersect(tri, add); return; }
        Span<Vector3> points = stackalloc Vector3[6];
        for (int i = first; i < first + count; i++)
        {
            int n = 0; Edges(tri, data[i], points, ref n); Edges(data[i], tri, points, ref n);
            if (n < 2) continue; float longest = 4e-10f; int end = -1; for (int j = 1; j < n; j++) { float dist = Vector3.DistanceSquared(points[0], points[j]); if (dist > longest) { longest = dist; end = j; } }
            if (end >= 0) add(points[0], points[end]);
        }
    }
    static void Edges(Triangle q, Triangle t, Span<Vector3> points, ref int n)
    {
        foreach (var (i, j) in new[] { (q.A, q.B), (q.B, q.C), (q.C, q.A) }) if (Hit(i, j - i, t, out float k) && k >= -1e-7f && k <= 1.0000001f) points[n++] = i + k * (j - i);
    }
    static bool Hit(Vector3 p, Vector3 d, Triangle t, out float k)
    {
        var e = t.B - t.A; var f = t.C - t.A; var h = Vector3.Cross(d, f); var det = Vector3.Dot(e, h); k = 0;
        if (Math.Abs(det) < 1e-11f) return false; var s = p - t.A; var u = Vector3.Dot(s, h) / det; if (u < -.000001f || u > 1.000001f) return false;
        var q = Vector3.Cross(s, e); var v = Vector3.Dot(d, q) / det; if (v < -.000001f || u + v > 1.000001f) return false; k = Vector3.Dot(f, q) / det; return true;
    }
    public void Rays(Vector3 p, Vector3 d, float min, float max, List<(float t, Vector3 normal)> hits)
    {
        if (!Box.Ray(p, d, min, max)) return; if (a != null) { a.Rays(p, d, min, max, hits); b!.Rays(p, d, min, max, hits); return; }
        for (int i = first; i < first + count; i++) if (Hit(p, d, data[i], out var t) && t > min && t < max) hits.Add((t, data[i].Normal));
    }
    public bool Inside(Vector3 p)
    {
        if (!Box.Overlap(p, p)) return false; int votes = 0;
        foreach (var axis in new[] { Vector3.UnitX, Vector3.UnitY, Vector3.UnitZ })
        {
            List<(float t, Vector3 normal)> hits = []; Rays(p, axis, float.NegativeInfinity, float.PositiveInfinity, hits); hits.Sort((x, y) => x.t.CompareTo(y.t)); int front = 0, behind = 0; float last = float.NegativeInfinity;
            foreach (var h in hits) if (h.t - last > 1e-5f) { if (h.t > 0) front++; else behind++; last = h.t; }
            if (front % 2 != 0 && behind % 2 != 0) votes++;
        }
        return votes >= 2;
    }
    public void Nearest(Vector3 p, ref float best)
    {
        if (Box.Dist2(p) >= best) return;
        if (a != null) { if (a.Box.Dist2(p) < b!.Box.Dist2(p)) { a.Nearest(p, ref best); b.Nearest(p, ref best); } else { b.Nearest(p, ref best); a.Nearest(p, ref best); } return; }
        for (int i = first; i < first + count; i++) best = Math.Min(best, NearTriangle(p, data[i]));
    }
    static float NearTriangle(Vector3 p, Triangle t)
    {
        var ab = t.B - t.A; var ac = t.C - t.A; var ap = p - t.A;
        float a = Vector3.Dot(ab, ap), b = Vector3.Dot(ac, ap); if (a <= 0 && b <= 0) return ap.LengthSquared();
        var bp = p - t.B; float c = Vector3.Dot(ab, bp), d = Vector3.Dot(ac, bp); if (c >= 0 && d <= c) return bp.LengthSquared();
        float vc = a * d - c * b; if (vc <= 0 && a >= 0 && c <= 0) return Vector3.DistanceSquared(p, t.A + a / (a - c) * ab);
        var cp = p - t.C; float e = Vector3.Dot(ab, cp), f = Vector3.Dot(ac, cp); if (f >= 0 && e <= f) return cp.LengthSquared();
        float vb = e * b - a * f; if (vb <= 0 && b >= 0 && f <= 0) return Vector3.DistanceSquared(p, t.A + b / (b - f) * ac);
        float va = c * f - e * d; if (va <= 0 && d - c >= 0 && e - f >= 0) return Vector3.DistanceSquared(p, t.B + (d - c) / (d - c + e - f) * (t.C - t.B));
        return Vector3.DistanceSquared(p, t.A + (vb * ab + vc * ac) / (va + vb + vc));
    }
}
static class Measures
{
    public static float Q(IEnumerable<float> s, double q) { var a = s.Order().ToArray(); var i = (a.Length - 1) * q; return a[(int)i] + (a[(int)Math.Ceiling(i)] - a[(int)i]) * (float)(i % 1); }
    public static (Vector3[] points, float area) Samples(List<Triangle> tris, int n)
    {
        var rng = new Random(941); float total = 0; var acc = tris.Select(t => total += t.Normal.Length() * .5f).ToArray(); var p = new Vector3[n];
        for (int i = 0; i < n; i++)
        {
            float x = (float)rng.NextDouble() * total; int j = Array.BinarySearch(acc, x); if (j < 0) j = ~j; var tri = tris[Math.Min(j, tris.Count - 1)];
            float u = MathF.Sqrt((float)rng.NextDouble()), v = (float)rng.NextDouble(); p[i] = (1 - u) * tri.A + u * ((1 - v) * tri.B + v * tri.C);
        }
        return (p, total);
    }
    public static int Boundary(List<Triangle> ts)
    {
        static (int, int, int) Id(Vector3 p) => ((int)MathF.Round(p.X * 1e5f), (int)MathF.Round(p.Y * 1e5f), (int)MathF.Round(p.Z * 1e5f));
        var es = new Dictionary<((int, int, int), (int, int, int)), int>(); foreach (var t in ts) { var a = Id(t.A); var b = Id(t.B); var c = Id(t.C); foreach (var (i, j) in new[] { (a, b), (b, c), (c, a) }) { var k = i.CompareTo(j) <= 0 ? (i, j) : (j, i); es[k] = es.GetValueOrDefault(k) + 1; } }
        return es.Values.Count(v => v == 1);
    }
    public static object Contacts(List<Piece> parts, Resources res, out List<object> lines)
    {
        lines = []; var trees = parts.ToDictionary(p => p, p => new Tree(p.Faces)); var edges = parts.ToDictionary(p => p, p => Boundary(p.Faces)); List<object> result = [];
        var body = new Tree(parts.Where(p => p.Kind is "body-or-armour" or "cloth").SelectMany(p => p.Faces));
        foreach (var item in parts.Where(p => p.Kind is "weapon" or "shield" or "consumable"))
        {
            var (points, area) = Samples(item.Faces, 2600); var depth = new float[points.Length]; var contacts = new Dictionary<string, object>();
            foreach (var target in parts.Where(p => p != item))
            {
                var tr = trees[target]; if (!tr.Box.Overlap(trees[item].Box.Lo, trees[item].Box.Hi)) continue;
                List<float[][]> segments = []; float length = 0; foreach (var t in item.Faces) tr.Intersect(t, (a, b) => { length += 100 * Vector3.Distance(a, b); segments.Add([Resources.Arr(a), Resources.Arr(b)]); });
                bool solid = target.Kind is not ("hair" or "effect" or "foliage") && !(target.Kind == "cloth" && edges[target] > 0);
                var inward = new float[points.Length]; int inside = 0;
                if (solid) for (int i = 0; i < points.Length; i++) if (tr.Inside(points[i])) { inside++; float best = float.PositiveInfinity; tr.Nearest(points[i], ref best); inward[i] = MathF.Sqrt(best); depth[i] = Math.Max(depth[i], inward[i]); }
                if (inside + segments.Count == 0) continue; var label = target.Name + "@" + target.Bone;
                contacts[label] = new { kind = target.Kind, openEdges = edges[target], volumeTest = solid, crossingSegments = segments.Count, lineCm = length, estimatedInsideAreaCm2 = 10000 * area * inside / points.Length, areaOver2cmCm2 = area * 10000 * inward.Count(x => x > .02f) / points.Length, over2cmPct = 100d * inward.Count(x => x > .02f) / points.Length, over5cmPct = 100d * inward.Count(x => x > .05f) / points.Length, maxDepthCm = 100 * inward.Max() };
                if (segments.Count > 0) lines.Add(new { item = item.Name, slot = item.Slot, mount = item.Bone, obstacle = target.Name, kind = target.Kind, segments });
            }
            float Distance(Vector3 p) { float best = float.PositiveInfinity; body.Nearest(p, ref best); return MathF.Sqrt(best) * 100; }
            var near = points.OrderBy(p => Vector3.DistanceSquared(p, item.Anchor)).Take(points.Length / 16).Select(Distance).ToArray();
            result.Add(new { item = item.Name, mount = item.Bone, slot = item.Slot, scale = Resources.Arr(item.Scale), anchorWorld = Resources.Arr(item.Anchor), mountAreaBodyDistanceP05Cm = Q(near, .05), mountAreaBodyDistanceMedianCm = Q(near, .5), wholeItemBodyDistanceP05Cm = Q(points.Select(Distance), .05), sampleCount = points.Length, surfaceAreaCm2 = area * 10000, over2cmPct = 100d * depth.Count(d => d > .02f) / points.Length, over5cmPct = 100d * depth.Count(d => d > .05f) / points.Length, contacts });
        }
        return new { missingMeshes = res.Missing, items = result };
    }
}

