using System.Numerics;
using System.Text.Json;
namespace Geometry;

static class ModelAudit
{
    public static object Inspect(Resources r, string id)
    {
        var bind = JsonSerializer.SerializeToElement(new { rig = id, template = id, root = new { p = new[] { 0, 0, 0 }, q = new[] { 0, 0, 0, 1 }, s = new[] { 1, 1, 1 } }, pose = Array.Empty<int>(), parts = Array.Empty<int>() });
        var parts = r.Render(bind); var groups = new List<object>();
        foreach (var piece in parts)
        {
            var mesh = piece.Faces; var indices = new Dictionary<(int, int, int), int>(); List<Vector3> vertices = []; List<int> parent = [];
            int Id(Vector3 v)
            {
                var k = ((int)Math.Round(v.X * 1e6), (int)Math.Round(v.Y * 1e6), (int)Math.Round(v.Z * 1e6)); if (indices.TryGetValue(k, out var index)) return index;
                int n = vertices.Count; indices[k] = n; vertices.Add(v); parent.Add(n); return n;
            }
            int Root(int i) { while (parent[i] != i) { parent[i] = parent[parent[i]]; i = parent[i]; } return i; }
            foreach (var t in mesh) { int a = Id(t.A), b = Id(t.B), c = Id(t.C); parent[Root(b)] = Root(a); parent[Root(c)] = Root(a); }
            int top = Root(Id(vertices.MaxBy(v => v.Y))); var islands = mesh.GroupBy(t => Root(Id(t.A))).Select(g => { var pts = g.SelectMany(t => new[] { t.A, t.B, t.C }).ToArray(); return new { highest = g.Key == top, triangles = g.Count(), min = Resources.Arr(pts.Aggregate(Vector3.Min)), max = Resources.Arr(pts.Aggregate(Vector3.Max)) }; }).ToArray();
            var shell = mesh.Where(t => Root(Id(t.A)) != top).ToList(); object? housing = null; if (shell.Count > 0)
            {
                var sp = shell.SelectMany(t => new[] { t.A, t.B, t.C }).ToArray(); var (samples, _) = Measures.Samples(shell, 6000);
                housing = new { bodyExtent = Resources.Arr(sp.Aggregate(Vector3.Max) - sp.Aggregate(Vector3.Min)), bodyCentre = Resources.Arr(samples.Aggregate(Vector3.Zero, (a, b) => a + b) / samples.Length), bodyTriangles = shell.Count };
            }
            groups.Add(new { piece.Name, triangles = mesh.Count, islands, excludingHighestIsland = housing });
        }
        return new { resource = id, bones = r.Bones(id).ToDictionary(e => e.Key, e => new { index = e.Value.Index, restPosition = Resources.Arr(e.Value.Rest.Translation) }), groups, missing = r.Missing };
    }
}
