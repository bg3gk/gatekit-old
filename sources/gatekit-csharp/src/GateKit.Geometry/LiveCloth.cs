using System.Numerics;
using System.Text.Json;

namespace Geometry;

static class LiveCloth
{
    public static string MeshFamily(string name)
    {
        var suffix = name.LastIndexOf("_LOD", StringComparison.OrdinalIgnoreCase);
        return suffix >= 0 && int.TryParse(name.AsSpan(suffix + 4), out _) ? name[..suffix] : name;
    }

    public static Dictionary<string, Dictionary<string, List<Triangle>>> Read(JsonElement capture)
    {
        var resources = new Dictionary<string, Dictionary<string, List<Triangle>>>(StringComparer.OrdinalIgnoreCase);
        if (!capture.TryGetProperty("cloth", out var meshes)) return resources;
        foreach (var mesh in meshes.EnumerateArray())
        {
            var id = mesh.GetProperty("visual").GetString()!;
            var name = mesh.GetProperty("meshName").GetString()!;
            if (!mesh.TryGetProperty("indices", out var indexArray)) continue;

            var m = mesh.GetProperty("worldTransform").EnumerateArray().Select(value => value.GetSingle()).ToArray();
            if (m.Length != 16 || m.Any(value => !float.IsFinite(value)))
                throw new InvalidDataException($"Cloth mesh {name} has an invalid world transform.");
            // Lua matrices store four columns. System.Numerics transforms row vectors.
            var transform = new Matrix4x4(m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7],
                m[8], m[9], m[10], m[11], m[12], m[13], m[14], m[15]);
            var positions = mesh.GetProperty("positions").EnumerateArray()
                .Select(point => Vector3.Transform(Resources.Vec(point), transform)).ToArray();
            var indices = indexArray.EnumerateArray().Select(value => value.GetInt32()).ToArray();
            if (positions.Length != mesh.GetProperty("vertexCount").GetInt32()
                || positions.Any(p => !float.IsFinite(p.X) || !float.IsFinite(p.Y) || !float.IsFinite(p.Z))
                || indices.Length == 0 || indices.Length % 3 != 0
                || indices.Any(index => (uint)index >= (uint)positions.Length))
                throw new InvalidDataException($"Cloth mesh {name} has invalid vertex or index data.");

            var faces = new List<Triangle>(indices.Length / 3);
            for (var i = 0; i < indices.Length; i += 3)
            {
                var triangle = new Triangle(positions[indices[i]], positions[indices[i + 1]], positions[indices[i + 2]]);
                if (triangle.Normal.LengthSquared() >= 1e-18f) faces.Add(triangle);
            }
            if (faces.Count == 0) throw new InvalidDataException($"Cloth mesh {name} has no nondegenerate faces.");
            if (!resources.TryGetValue(id, out var byName))
                resources[id] = byName = new(StringComparer.OrdinalIgnoreCase);
            if (!byName.TryAdd(MeshFamily(name), faces))
                throw new InvalidDataException($"Cloth mesh {name} appears twice for visual {id}.");
        }
        return resources;
    }
}
