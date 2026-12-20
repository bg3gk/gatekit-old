using System.Numerics;
using System.Text.Json;
using System.Text.RegularExpressions;
namespace Geometry;

static class SocketFit
{
    public static void Roster(string coverage, string profile, string output)
    {
        var fitted = File.ReadAllText(profile);
        var groups = File.ReadLines(coverage).Skip(1).Select(s => s.Split('\t')).Where(x => x.Length >= 5 && x[4].Length > 0).GroupBy(x => x[4]).OrderByDescending(g => g.Count()).ThenBy(g => g.Key, StringComparer.Ordinal);
        using var writer = new StreamWriter(output); writer.WriteLine("skeleton\ttemplate_count\thas_fit\tactor\ttemplate_uuid\tbody");
        int Rank(string n) => n.Contains("civilian") || n.Contains("commoner") ? 0 : n.StartsWith("base_") ? 1 : n.StartsWith("cine_") || n.StartsWith("quest_") ? 3 : 2;
        foreach (var g in groups)
        {
            var r = g.OrderBy(x => Rank(x[0].ToLowerInvariant())).ThenBy(x => x[0].ToLowerInvariant(), StringComparer.Ordinal).First(); string label = Regex.Replace(r[0].ToLowerInvariant(), "[^a-z0-9_]", "_") + "_" + g.Key[..8];
            writer.WriteLine(string.Join('\t', g.Key, g.Count(), fitted.Contains(g.Key) ? 1 : 0, r[0], r[1], label));
        }
    }
    public static object Solve(Resources r, JsonElement request)
    {
        var parentName = request.GetProperty("parentBone").GetString()!; var parent = r.Bones(request.GetProperty("characterRig").GetString()!)[parentName];
        var source = r.Bones(request.GetProperty("itemRig").GetString()!)[request.GetProperty("sourceBone").GetString()!];
        var normal = Vector3.Normalize(Resources.Vec(request.GetProperty("outward"))); var along = Resources.Vec(request.GetProperty("longAxis")); var z = along - normal * Vector3.Dot(along, normal);
        if (z.LengthSquared() < 1e-10) throw new InvalidDataException("Long axis and normal must be independent"); z = Vector3.Normalize(z); var x = Vector3.Cross(normal, z); var pos = Resources.Vec(request.GetProperty("meshOrigin"));
        var goal = new Matrix4x4(x.X, x.Y, x.Z, 0, normal.X, normal.Y, normal.Z, 0, z.X, z.Y, z.Z, 0, pos.X, pos.Y, pos.Z, 1);
        if (!Matrix4x4.Invert(parent.Rest, out var ip) || !Matrix4x4.Invert(source.Rest, out var isource)) throw new InvalidDataException("Noninvertible bind transform");
        var local = source.Rest * goal * ip; if (!Matrix4x4.Decompose(local, out var scale, out var quat, out var offset)) throw new InvalidDataException("Collapsed bone basis");
        var check = isource * local * parent.Rest;
        return new { parentBone = parentName, parentIndex = parent.Index, sourceBone = request.GetProperty("sourceBone"), rotation = new[] { quat.X, quat.Y, quat.Z, quat.W }, translation = Resources.Arr(offset), scale = Resources.Arr(scale), reprojectedOriginCm = 100 * Vector3.Distance(check.Translation, goal.Translation), space = "actor-local rest pose; validate in a posed capture before use" };
    }
}
