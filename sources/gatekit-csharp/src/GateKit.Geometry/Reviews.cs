using System.Numerics;
using System.Text.Json;
using GateKit.Platform;
namespace Geometry;

static class Reviews
{
    static JsonElement Read(string path) => JsonDocument.Parse(File.ReadAllText(path)).RootElement;
    public static object Verify(string directory, JsonElement profile)
    {
        string back = profile.TryGetProperty("backView", out var v) ? v.GetString()! : "back-gameplay";
        string[] views = profile.TryGetProperty("frameViews", out var fv) ? fv.EnumerateArray().Select(x => x.GetString()!).ToArray() : [back, "rear-three-quarter", "left", "right"];
        var policies = profile.TryGetProperty("mounts", out var mounts) ? mounts.EnumerateArray().ToArray() : [];
        var cases = new List<object>(); var errors = new List<string>(); int pngCount = 0; var dims = new HashSet<string>();
        foreach (var rear in Directory.GetFiles(directory, "*-" + back + ".png").Order())
        {
            string name = Path.GetFileName(rear)[..^(back.Length + 5)], stem = Path.Combine(directory, name);
            var row = Read(stem + ".json"); var actual = new Dictionary<string, string>(); bool negative = profile.TryGetProperty("overviewFixture", out var ov) && row.TryGetProperty("fixture", out var f) && f.GetString() == ov.GetString();
            var listed = new HashSet<string>();
            if (row.TryGetProperty("weaponSlots", out var slots)) foreach (var policy in policies)
            {
                string rig = policy.GetProperty("itemRig").GetString()!;
                foreach (var part in row.GetProperty("attachments").EnumerateArray())
                {
                    if (!part.TryGetProperty("weaponRig", out var id) || id.GetString() != rig || part.GetProperty("sceneIndex").GetInt32() < 0) continue;
                    int index = part.GetProperty("sceneIndex").GetInt32();
                    var found = slots.EnumerateObject().Where(e => e.Value.GetProperty("sceneIndices").EnumerateArray().Any(i => i.GetInt32() == index)).Select(e => e.Name).ToArray();
                    if (found.Length != 1) { errors.Add(name + ": nonunique slot " + index); continue; }
                    string slot = found[0], bone = part.GetProperty("bone").GetString()!; actual[slot] = bone;
                    if (policy.GetProperty("slots").TryGetProperty(slot, out var expected) && !bone.Split("_from_")[0].Contains(expected.GetString()!, StringComparison.Ordinal)) errors.Add(name + ": " + bone);
                }
                if (!negative) foreach (var rule in policy.GetProperty("expect").EnumerateArray())
                {
                    string kit = name.Split('-', 2).Last(); if (!rule.GetProperty("kits").EnumerateArray().Any(k => k.GetString() == kit)) continue;
                    foreach (var slot in rule.GetProperty("slots").EnumerateArray()) if (!actual.ContainsKey(slot.GetString()!)) errors.Add(name + ": missing " + slot.GetString());
                }
            }
            foreach (var view in negative ? new[] { back } : views) { var path = stem + "-" + view + ".png"; if (!File.Exists(path)) { errors.Add("Missing " + path); continue; } listed.Add(view); var img = ImageReader.Read(File.ReadAllBytes(path)); dims.Add(img.Width + "x" + img.Height); pngCount++; }
            bool walk = File.Exists(stem + "-walking.png"); if (walk) { ImageReader.Read(File.ReadAllBytes(stem + "-walking.png")); pngCount++; var info = Read(stem + "-walking-meta.json"); if (info.GetProperty("travelled").GetDouble() <= 0) errors.Add(name + ": no motion"); }
            if (!negative)
            {
                var cam = Read(stem + "-camera.json"); var behind = cam.EnumerateArray().First(v => v.GetProperty("view").GetString() == back);
                if (behind.TryGetProperty("actorYaw", out var yaw) && behind.GetProperty("camera").TryGetProperty("looking", out var looking))
                {
                    double angle = (looking.GetDouble() - yaw.GetDouble()) % 360; if (angle < 0) angle += 360; double pitch = behind.GetProperty("camera").GetProperty("pitch").GetDouble(); if (profile.TryGetProperty("backYaw", out var by) && Math.Abs(angle - by.GetDouble()) > profile.GetProperty("yawTolerance").GetDouble() || profile.TryGetProperty("pitchRange", out var pr) && (pitch < pr[0].GetDouble() || pitch > pr[1].GetDouble())) errors.Add(name + ": gameplay camera");
                }
            }
            cases.Add(new { name, views = listed, actual, walk });
        }
        if (cases.Count == 0) errors.Add("No photographed cases");
        return new { cases, decodedPng = pngCount, dimensions = dims, errors, ok = errors.Count == 0 };
    }
    public static object Alignment(string directory)
    {
        List<object> matches = []; foreach (var path in Directory.GetFiles(directory, "*-alignment.json").Order())
        {
            string name = Path.GetFileName(path)[..^"-alignment.json".Length]; var image = ImageReader.Read(File.ReadAllBytes(Path.Combine(directory, name + "-isolated.png")));
            foreach (var part in Read(path).EnumerateArray())
            {
                var a = part.GetProperty("original"); var b = part.GetProperty("current"); var aq = a.GetProperty("q"); var bq = b.GetProperty("q");
                Quaternion ReadQ(JsonElement q) => Quaternion.Normalize(new(q[0].GetSingle(), q[1].GetSingle(), q[2].GetSingle(), q[3].GetSingle()));
                float mm = 1000 * Vector3.Distance(Resources.Vec(a.GetProperty("p")), Resources.Vec(b.GetProperty("p")));
                double degrees = 2 * 180 / Math.PI * Math.Acos(Math.Clamp(Math.Abs(Quaternion.Dot(ReadQ(aq), ReadQ(bq))), 0, 1));
                Vector2 Pixel(JsonElement p) => new(p.GetProperty("screen").GetProperty("u").GetSingle() * image.Width, p.GetProperty("screen").GetProperty("v").GetSingle() * image.Height);
                float pixels = Vector2.Distance(Pixel(a), Pixel(b)); matches.Add(new { capture = name, pixels, mm, degrees, aligned = pixels <= 1.5 && mm <= 2 && degrees <= .15 });
            }
        }
        return matches;
    }
    public static object Spine(List<Piece> parts, Resources r, JsonElement subject)
    {
        var joints = r.Joints; var lower = (joints["Dummy_Sheath_Lower_L"] + joints["Dummy_Sheath_Lower_R"]) / 2; var upper = (joints["Dummy_Sheath_Upper_L"] + joints["Dummy_Sheath_Upper_R"]) / 2;
        var y = Vector3.Normalize(upper - lower); var left = joints["Dummy_Sheath_Upper_L"] - joints["Dummy_Sheath_Upper_R"]; var x = Vector3.Normalize(left - Vector3.Dot(left, y) * y);
        List<object> rows = []; foreach (var p in parts.Where(p => p.Name.Contains("crossbow", StringComparison.OrdinalIgnoreCase)))
        {
            if (p.Bone.Contains("Hip_")) { rows.Add(new { mesh = p.Name, target = p.Bone, atHip = true }); continue; }
            var item = subject.GetProperty("parts").EnumerateArray().First(i => i.GetProperty("bone").GetString() == p.Bone);
            var q = item.GetProperty("q"); var rot = new Quaternion(q[0].GetSingle(), q[1].GetSingle(), q[2].GetSingle(), q[3].GetSingle());
            var pos = Resources.Vec(item.GetProperty("p")); var scale = Resources.Vec(item.GetProperty("s")); var inv = Quaternion.Inverse(rot);
            var local = p.Faces.SelectMany(t => new[] { t.A, t.B, t.C }).Distinct().Select(v => Vector3.Transform(v - pos, inv) / scale).ToArray();
            float z0 = Measures.Q(local.Select(v => v.Z), .35), z1 = Measures.Q(local.Select(v => v.Z), .65); var rail = local.Where(v => v.Z >= z0 && v.Z <= z1).ToArray();
            var mid = new Vector3(Measures.Q(rail.Select(v => v.X), .5), Measures.Q(rail.Select(v => v.Y), .5), Measures.Q(rail.Select(v => v.Z), .5));
            var dir = Vector3.Transform(-Vector3.UnitZ, rot); var pivot = Vector3.Transform(mid * scale, rot) + pos - lower;
            double dx = Vector3.Dot(dir, x), dy = Vector3.Dot(dir, y), height = Vector3.Distance(upper, lower), angle = Math.Atan2(dx, dy) * 180 / Math.PI;
            var offset = Math.Abs(dy) > 1e-5 ? new[] { .25, .5, .75 }.Select(h => 100 * (Vector3.Dot(pivot, x) + (height * h - Vector3.Dot(pivot, y)) * dx / dy)).ToArray() : [];
            rows.Add(new { mesh = p.Name, target = p.Bone, atHip = false, muzzlePointsUp = dy > 0, angleToSpineDeg = Math.Abs((angle + 270) % 180 - 90), railOffsetCmAtQuarterHalfThreeQuarters = offset });
        }
        return rows;
    }
}

