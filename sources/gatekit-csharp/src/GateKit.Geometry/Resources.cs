using System.Diagnostics;
using System.Globalization;
using System.Numerics;
using System.Text.Json;
using System.Xml.Linq;
using GateKit.GameData.Packages;
using GateKit.Home;
using Microsoft.Data.Sqlite;

namespace Geometry;

record Bone(int Index, Matrix4x4 Rest);
record Triangle(Vector3 A, Vector3 B, Vector3 C)
{
    public Vector3 Min => Vector3.Min(A, Vector3.Min(B, C));
    public Vector3 Max => Vector3.Max(A, Vector3.Max(B, C));
    public Vector3 Normal => Vector3.Cross(B - A, C - A);
}
record Piece(string Name, string Kind, string Bone, string? Slot, Vector3 Anchor, Vector3 Scale, List<Triangle> Faces, List<Triangle> Torso);
class Resources(string cache, string database, string data, string converter, string? runtime, JsonElement profile) : IDisposable
{
    readonly SqliteConnection db = HomeDatabase.OpenReadOnly(database);
    readonly Dictionary<string, (string name, XDocument? xml)> assets = [];
    readonly HashSet<string> visualContainers = new(StringComparer.Ordinal);
    readonly Dictionary<string, Dictionary<string, Bone>> skeletons = [];
    static IEnumerable<XElement> Nodes(XContainer n, string s) => n.Elements().Where(x => x.Name.LocalName == s);
    static XElement N(XContainer n, string s) => Nodes(n, s).First();
    static string Attr(XElement n, string k) => (string?)n.Attribute(k) ?? "";
    static string[] Words(string s) => s.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries);
    static float[] Floats(string s) => Words(s).Select(v => float.Parse(v, CultureInfo.InvariantCulture)).ToArray();
    static int[] Ints(string s) => Words(s).Select(int.Parse).ToArray();
    static Matrix4x4 Matrix(float[] v, int i) => Matrix4x4.Transpose(new(v[i], v[i + 1], v[i + 2], v[i + 3], v[i + 4], v[i + 5], v[i + 6], v[i + 7], v[i + 8], v[i + 9], v[i + 10], v[i + 11], v[i + 12], v[i + 13], v[i + 14], v[i + 15]));
    public static Vector3 Vec(JsonElement p) => new(p[0].GetSingle(), p[1].GetSingle(), p[2].GetSingle());
    public static float[] Arr(Vector3 v) => [v.X, v.Y, v.Z];
    static Matrix4x4 Transform(JsonElement p)
    {
        var q = p.GetProperty("q"); return Matrix4x4.CreateScale(Vec(p.GetProperty("s"))) * Matrix4x4.CreateFromQuaternion(new(q[0].GetSingle(), q[1].GetSingle(), q[2].GetSingle(), q[3].GetSingle())) * Matrix4x4.CreateTranslation(Vec(p.GetProperty("p")));
    }
    static Matrix4x4[] Pose(JsonElement p) => p.EnumerateArray().Select(b => b.EnumerateArray().Select(x => x.GetSingle()).ToArray()).Select(a => new Matrix4x4(a[0], a[1], a[2], 0, a[3], a[4], a[5], 0, a[6], a[7], a[8], 0, a[9], a[10], a[11], 1)).ToArray();
    (string, XDocument?) Read(string id)
    {
        if (assets.TryGetValue(id, out var cached)) return cached;
        using var q = db.CreateCommand();
        q.CommandText = "SELECT n.name,a.value FROM objects o JOIN attrs a ON a.object_id=o.id JOIN names n ON n.id=a.attr_id WHERE o.key=$id AND n.name IN ('Name','SourceFile','BlueprintInstanceResourceID') AND a.value IS NOT NULL ORDER BY o.id";
        q.Parameters.AddWithValue("$id", id);
        var attrs = new Dictionary<string, string>(); using (var r = q.ExecuteReader()) while (r.Read()) attrs[r.GetString(0)] = r.GetString(1);
        var name = attrs.GetValueOrDefault("Name", id);
        if (!attrs.TryGetValue("SourceFile", out var path) || !path.EndsWith(".gr2", StringComparison.OrdinalIgnoreCase))
        {
            if (Guid.TryParse(attrs.GetValueOrDefault("BlueprintInstanceResourceID"), out var blueprint) && blueprint != Guid.Empty)
                visualContainers.Add(id);
            return assets[id] = (name, null);
        }
        Directory.CreateDirectory(cache); var dae = Path.Combine(cache, id + ".dae");

        if (!File.Exists(dae))
        {
            q.CommandText = "SELECT package FROM files WHERE path=$path ORDER BY id DESC LIMIT 1"; q.Parameters.AddWithValue("$path", path);
            var pack = (string?)q.ExecuteScalar() ?? throw new FileNotFoundException(path);
            using var packages = new GamePackages(data);
            var entry = packages.Open(packages.Find([])[pack]).Files.Last(f => f.Name.Replace('\\', '/') == path.Replace('\\', '/') && !f.IsDeletion());
            string temp = Directory.CreateTempSubdirectory().FullName;
            try
            {
                string raw = Path.Combine(temp, "mesh.gr2"), converted = Path.Combine(temp, "mesh.dae"); File.WriteAllBytes(raw, GamePackages.ReadAll(entry));
                var cli = new ProcessStartInfo(converter) { UseShellExecute = false };
                foreach (var arg in new[] { "-g", "bg3", "-a", "convert-model", "-s", raw, "-d", converted }) cli.ArgumentList.Add(arg);
                if (runtime != null) cli.Environment["DOTNET_ROOT"] = runtime;
                using var proc = Process.Start(cli)!; proc.WaitForExit(); if (proc.ExitCode != 0) throw new IOException("Cannot convert " + id);
                try { File.Move(converted, dae); } catch (IOException) when (File.Exists(dae)) { }
            }
            finally { Directory.Delete(temp, true); }
        }
        return assets[id] = (name, XDocument.Load(dae));
    }
    public object PosedBones(JsonElement capture, string prefix)
    {
        var rig = capture.GetProperty("rig").GetString()!;
        var pose = Pose(capture.GetProperty("pose"));
        var bones = new SortedDictionary<string, object>(StringComparer.Ordinal);
        foreach (var (name, bone) in Bones(rig))
        {
            if (!name.StartsWith(prefix, StringComparison.Ordinal) || (uint)bone.Index >= (uint)pose.Length) continue;
            var matrix = pose[bone.Index];
            if (matrix.GetDeterminant() <= 1e-8f || !Matrix4x4.Decompose(matrix, out var scale, out var rotation, out var origin)) continue;
            bones.Add(name, new { index = bone.Index, translation = Arr(origin), scale = Arr(scale),
                rotation = new[] { rotation.X, rotation.Y, rotation.Z, rotation.W } });
        }
        if (bones.Count == 0) throw new InvalidDataException($"No valid bone with prefix '{prefix}' in {rig}");
        return new { rig, space = "actor-local posed skeleton", bones };
    }

    public Dictionary<string, Bone> Bones(string id)
    {
        if (skeletons.TryGetValue(id, out var found)) return found;
        var map = new Dictionary<string, Bone>();
        void Walk(XElement node, Matrix4x4 parent)
        {
            var element = Nodes(node, "matrix").FirstOrDefault(); if (element == null) return;
            var m = Matrix(Floats(element.Value), 0) * parent;
            var index = node.Elements().Where(t => t.Name.LocalName == "extra").SelectMany(t => t.Descendants()).FirstOrDefault(t => t.Name.LocalName == "BoneIndex");
            if (index != null) map[Attr(node, "name")] = new(int.Parse(index.Value), m);
            foreach (var child in Nodes(node, "node")) Walk(child, m);
        }
        var doc = Read(id).Item2; if (doc != null) foreach (var scene in doc.Descendants().Where(s => s.Name.LocalName == "visual_scene")) foreach (var node in Nodes(scene, "node")) Walk(node, Matrix4x4.Identity);
        return skeletons[id] = map;
    }
    public List<string> Missing = new();
    public HashSet<string> UnmeasuredCloth { get; } = new(StringComparer.Ordinal);
    public int CapturedClothMeshes { get; private set; }
    public Dictionary<string, Vector3> Joints = new();
    public List<Piece> Render(JsonElement row)
    {
        Missing.Clear(); UnmeasuredCloth.Clear(); Joints.Clear(); CapturedClothMeshes = 0;
        var liveCloth = LiveCloth.Read(row);
        var parts = row.GetProperty("parts").EnumerateArray().ToList(); var root = row.GetProperty("root");
        var rootT = Transform(root); var rootBones = Bones(row.GetProperty("rig").GetString()!); var pose = Pose(row.GetProperty("pose"));
        foreach (var (name, b) in rootBones) if (b.Index < pose.Length) Joints[name] = Vector3.Transform(pose[b.Index].Translation, rootT);
        var template = row.GetProperty("template").GetString()!;
        if (!parts.Any(p => p.GetProperty("id").GetString() == template)) parts.Add(JsonSerializer.SerializeToElement(new { id = template, bone = "" }));
        List<Piece> result = [];
        foreach (var p in parts)
        {
            string id = p.GetProperty("id").GetString()!, bone = p.GetProperty("bone").GetString()!;
            var (name, xml) = Read(id);
            if (xml == null)
            {
                if (!visualContainers.Contains(id)) Missing.Add(id);
                continue;
            }
            var matrix = bone.Length == 0 ? rootT : Transform(p); var maps = rootBones; var bones = pose;
            if (bone.Length > 0) { maps = []; bones = []; if (p.TryGetProperty("childRig", out var cr) && p.TryGetProperty("childPose", out var cp)) { maps = Bones(cr.GetString()!); bones = Pose(cp); } }
            string kind = TypeOf(name); string? slot = null;
            if (p.TryGetProperty("equipment", out var eq) && eq.ValueKind == JsonValueKind.Object) { slot = eq.GetProperty("slot").GetString(); kind = eq.TryGetProperty("visualRole", out var role) ? role.GetString()! : eq.TryGetProperty("kind", out var k) && k.GetString() == "BeltItem" ? "consumable" : name.Contains("shield", StringComparison.OrdinalIgnoreCase) ? "shield" : "weapon"; }
            else if ((bone.Contains("Sheath") || bone.Contains("Hand")) && (name.StartsWith("WPN") || name.StartsWith("ARM_Shield"))) kind = name.Contains("Shield") ? "shield" : "weapon";
            var controller = xml.Descendants().Where(x => x.Name.LocalName == "skin").ToDictionary(s => Attr(s, "source").TrimStart('#'));
            List<Triangle> faces = [], torso = [];
            var liveMeshes = liveCloth.GetValueOrDefault(id);
            var usedCloth = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (var geom in xml.Descendants().Where(x => x.Name.LocalName == "geometry"))
            {
                string gn = Attr(geom, "name");
                if (gn.Contains("LOD")) continue;
                if (gn.EndsWith("_Cloth_Mesh", StringComparison.OrdinalIgnoreCase))
                {
                    var prefix = gn[..^"_Cloth_Mesh".Length];
                    if (liveMeshes == null || (!liveMeshes.ContainsKey(prefix) && !liveMeshes.ContainsKey(prefix + "_Mesh")))
                        UnmeasuredCloth.Add(id);
                    continue;
                }
                if (liveMeshes != null && liveMeshes.TryGetValue(gn, out var clothFaces))
                {
                    usedCloth.Add(gn);
                    CapturedClothMeshes++;
                    faces.AddRange(clothFaces);
                    torso.AddRange(clothFaces);
                    continue;
                }
                var mesh = N(geom, "mesh"); var posInput = Nodes(N(mesh, "vertices"), "input").FirstOrDefault(v => Attr(v, "semantic") == "POSITION"); if (posInput == null) continue;
                var source = Nodes(mesh, "source").First(x => Attr(x, "id") == Attr(posInput, "source")[1..]);
                var all = Floats(source.Elements().First().Value); var verts = new Vector3[all.Length / 3]; var limbs = new float[verts.Length];
                for (int i = 0; i < verts.Length; i++) verts[i] = new(all[3 * i], all[3 * i + 1], all[3 * i + 2]);
                if (maps.Count > 0 && controller.TryGetValue(Attr(geom, "id"), out var skin))
                {
                    var src = Nodes(skin, "source").ToDictionary(x => Attr(x, "id"), x => x.Elements().First().Value);
                    var joints = Nodes(N(skin, "joints"), "input").ToDictionary(x => Attr(x, "semantic"), x => src[Attr(x, "source")[1..]]);
                    var names = Words(joints["JOINT"]); var bind = Floats(joints["INV_BIND_MATRIX"]); var transform = new Matrix4x4[names.Length];
                    for (int j = 0; j < names.Length; j++) transform[j] = maps.TryGetValue(names[j], out var b) && b.Index < bones.Length ? Matrix(bind, 16 * j) * bones[b.Index] : Matrix4x4.Identity;
                    var weights = N(skin, "vertex_weights"); var inputs = Nodes(weights, "input").ToDictionary(x => Attr(x, "semantic")); var w = Floats(src[Attr(inputs["WEIGHT"], "source")[1..]]);
                    int jo = int.Parse(Attr(inputs["JOINT"], "offset")), wo = int.Parse(Attr(inputs["WEIGHT"], "offset")), stride = 1 + inputs.Values.Max(x => int.Parse(Attr(x, "offset")));
                    var idx = Ints(N(weights, "v").Value); var counts = Ints(N(weights, "vcount").Value); int offset = 0;
                    for (int i = 0; i < verts.Length; i++) { var v = Vector3.Zero; for (int j = 0; j < counts[i]; j++, offset += stride) { var joint = idx[offset + jo]; var weight = w[idx[offset + wo]]; v += weight * Vector3.Transform(verts[i], transform[joint]); if (IsLimb(names[joint])) limbs[i] += weight; } verts[i] = v; }
                }
                for (int i = 0; i < verts.Length; i++) verts[i] = Vector3.Transform(verts[i], matrix);
                foreach (var group in Nodes(mesh, "triangles"))
                {
                    var inputs = Nodes(group, "input"); int n = 1 + inputs.Max(x => int.Parse(Attr(x, "offset"))), v = int.Parse(Attr(inputs.First(x => Attr(x, "semantic") == "VERTEX"), "offset"));
                    var idx = Ints(N(group, "p").Value); for (int i = v; i < idx.Length; i += 3 * n) { int a = idx[i], b = idx[i + n], c = idx[i + 2 * n]; var tri = new Triangle(verts[a], verts[b], verts[c]); if (tri.Normal.LengthSquared() < 1e-18f) continue; faces.Add(tri); if (!IsLimb(bone) && limbs[a] + limbs[b] + limbs[c] < 1.5) torso.Add(tri); }
                }
            }
            if (liveMeshes != null && usedCloth.Count != liveMeshes.Count) UnmeasuredCloth.Add(id);
            if (faces.Count > 0)
            {
                var anchor = matrix.Translation; if (p.TryGetProperty("source", out var marker) && maps.TryGetValue(marker.GetString() ?? "", out var b)) anchor = Vector3.Transform(b.Rest.Translation, matrix);
                result.Add(new(name, kind, bone, slot, anchor, Vec((bone.Length == 0 ? root : p).GetProperty("s")), faces, torso));
            }
        }
        return result;
    }
    static bool IsLimb(string n) => System.Text.RegularExpressions.Regex.IsMatch(n, "shoulder|clavicle|forearm|upperarm|arm_[lr]|elbow|wrist|hand|finger|thumb|index|middle|pinky|ring|wing|scapula|^hip_[lr]|thigh|calf|knee|ankle|foot|toe", System.Text.RegularExpressions.RegexOptions.IgnoreCase);
    string TypeOf(string name)
    {
        var words = name.ToUpperInvariant().Split('_');
        if (profile.TryGetProperty("roleNameRules", out var rules))
        {
            foreach (var rule in rules.EnumerateArray())
            {
                var required = rule.GetProperty("containsAll").EnumerateArray().Select(term => term.GetString()!);
                if (required.All(word => words.Contains(word, StringComparer.OrdinalIgnoreCase))) return rule.GetProperty("role").GetString()!;
            }
        }
        if (words.Intersect(["FX", "VFX", "FXBASE"]).Any()) return "effect";
        if (words.Intersect(["HAIR", "HAIRSTYLE", "FUR", "FEATHER", "FEATHERS"]).Any()) return "hair";
        if (words.Intersect(["CLOAK", "CAPE", "ROBE", "CLOTH", "SKIRT", "PANTS", "SHIRT", "TROUSERS"]).Any()) return "cloth";
        if (words.Intersect(["LEAF", "LEAVES", "FOLIAGE"]).Any()) return "foliage";
        return "body-or-armour";
    }
    public void Dispose() => db.Dispose();
}



