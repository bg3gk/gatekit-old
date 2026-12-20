using System.Text.Json;
using GateKit.Home;
namespace Geometry;

static class Families
{
    static string[][] Tsv(string f) => File.ReadLines(f).Skip(1).Where(s => s.Length > 0).Select(s => s.Split('\t')).ToArray();
    public static void Run(Resources resources, string database, string coverage, string roster, string activeProfiles, string reasons, string output)
    {
        using var db = HomeDatabase.OpenReadOnly(database); Directory.CreateDirectory(output);
        List<string?[]> Query(string sql) { using var q = db.CreateCommand(); q.CommandText = sql; using var r = q.ExecuteReader(); List<string?[]> rows = []; while (r.Read()) rows.Add(Enumerable.Range(0, r.FieldCount).Select(i => r.IsDBNull(i) ? null : r.GetString(i)).ToArray()); return rows; }
        var known = Tsv(coverage); var byTemplate = known.GroupBy(x => x[1]).ToDictionary(g => g.Key, g => g.Last()[4]); var byModel = known.Where(r => r[2].Length > 0).GroupBy(x => x[2]).ToDictionary(g => g.Key, g => g.Last()[4]);
        var attrs = Query("SELECT o.key,n.name,a.value FROM objects o JOIN attrs a ON a.object_id=o.id JOIN names n ON n.id=a.attr_id WHERE n.name IN ('Race','Tags/Tag.Object','Equipment','VisualTemplate') ORDER BY o.id").Where(x => x[0] != null).ToLookup(x => x[0]!);
        var names = Query("select o.key,o.name from objects o join sources s on s.id=o.source_id where lower(s.path) like '%/tags/%' or lower(s.path) like '%/races/races.lsx'").Where(x => x[0] != null).GroupBy(x => x[0]!).ToDictionary(g => g.Key, g => g.Last()[1]);
        var templates = Query("select uuid,name,parent,visual,stats from templates where type='character'").ToDictionary(r => r[0]!);
        var speech = Query(@"select distinct s.object,d.name from dialog_speakers s join dialogs d on d.id=s.dialog_id where d.shadowed=0 and exists(select 1 from dialog_nodes n join dialog_lines l on l.dialog_id=n.dialog_id and l.node=n.uuid where n.dialog_id=s.dialog_id and n.speaker=s.idx)").Where(x => x[0] != null).ToLookup(x => x[0]!);
        var placed = Query("select uuid,name,template from entities where type='character'");
        var inst = placed.Where(x => x[2] != null).ToLookup(x => x[2]!);
        var forms = new Dictionary<string, Form>();
        Form Resolve(string id, HashSet<string> seen)
        {
            if (forms.TryGetValue(id, out var existing)) return existing;
            if (!templates.TryGetValue(id, out var row) || !seen.Add(id)) return new(null, null, null, null, []);
            var parent = row[2] == null ? new Form(null, null, null, null, []) : Resolve(row[2]!, seen);
            var a = attrs[id]; string? Last(string n) => a.LastOrDefault(p => p[1] == n)?[2];
            var rig = byTemplate.GetValueOrDefault(id); if (string.IsNullOrEmpty(rig)) rig = row[3] == null ? parent.Rig : byModel.GetValueOrDefault(row[3]!);
            var tags = parent.Tags.Concat(a.Where(p => p[1] == "Tags/Tag.Object" && p[2] != null).Select(p => names.GetValueOrDefault(p[2]!) ?? p[2]!)).Distinct().ToArray();
            return forms[id] = new(rig, Last("Equipment") ?? parent.Equipment, row[4] ?? parent.Stats, Last("Race") ?? parent.Race, tags);
        }
        foreach (string id in templates.Keys) Resolve(id, []);
        var rules = JsonDocument.Parse(File.ReadAllText(reasons)).RootElement; var profiles = File.ReadAllText(activeProfiles);
        var byRig = forms.Where(e => !string.IsNullOrEmpty(e.Value.Rig)).ToLookup(e => e.Value.Rig!);
        var summary = new SortedDictionary<string, object>(); var equipment = new SortedDictionary<string, object>();
        var overrides = new Dictionary<string, List<object>>();
        foreach (var actor in placed)
        {
            var a = attrs[actor[0]!]; string? eq = a.LastOrDefault(x => x[1] == "Equipment")?[2]; if (eq == null) continue;
            string? vis = a.LastOrDefault(x => x[1] == "VisualTemplate")?[2]; string? rig = (vis != null ? byModel.GetValueOrDefault(vis) : null) ?? forms.GetValueOrDefault(actor[2] ?? "")?.Rig; if (string.IsNullOrEmpty(rig)) continue;
            if (!overrides.ContainsKey(rig)) overrides[rig] = []; overrides[rig].Add(new { name = actor[1], id = actor[0], template = actor[2], equipment = eq });
        }
        foreach (var row in Tsv(roster))
        {
            string rig = row[0]; var cases = byRig[rig].ToArray(); string? reason = null; bool review = false; if (rules.TryGetProperty(rig, out var rule)) { reason = rule.GetProperty("reason").GetString(); review = rule.GetProperty("review").GetBoolean(); }
            var bones = resources.Bones(rig); string[]? landmarks = null; foreach (var prefix in new[] { "Dummy_Sheath_Hip_", "Hip_" }) { var keys = new[] { prefix + "L", prefix + "R", "Spine1_M", "Root_M" }; if (keys.All(bones.ContainsKey)) { landmarks = keys; break; } }
            var speakers = new Dictionary<string, object>(); foreach (var e in cases) { var src = new[] { new[] { e.Key, templates[e.Key][1], e.Key } }.Concat(inst[e.Key]); foreach (var a in src) { var lines = speech[a[0]!].OrderBy(x => x[1], StringComparer.Ordinal).FirstOrDefault(); if (lines != null) speakers[a[0]!] = new { actor = a[1], id = a[0], dialogue = lines[1] }; } }
            summary[rig] = new { actor = row[3], template = row[4], reason, policy = profiles.Contains(rig, StringComparison.Ordinal) ? "supported" : review ? "special model review" : reason != null ? "anatomical candidate" : "no wearable humanoid torso", landmarks, races = cases.Select(e => e.Value.Race).Where(r => r != null).Select(r => names.GetValueOrDefault(r!) ?? r).Distinct().Order(), tags = cases.SelectMany(e => e.Value.Tags).Distinct().Order(), directSpeakingActors = speakers.Values, templateCount = int.Parse(row[1]) };
            equipment[rig] = new { templates = cases.Select(e => new { rig, name = templates[e.Key][1], id = e.Key, equipment = e.Value.Equipment, stats = e.Value.Stats }), placedEquipment = overrides.GetValueOrDefault(rig) ?? [] };
        }
        var json = new JsonSerializerOptions { WriteIndented = true }; File.WriteAllText(Path.Combine(output, "families.json"), JsonSerializer.Serialize(summary, json)); File.WriteAllText(Path.Combine(output, "vanilla-equipment.json"), JsonSerializer.Serialize(equipment, json));
    }
    record Form(string? Rig, string? Equipment, string? Stats, string? Race, string[] Tags);
}
