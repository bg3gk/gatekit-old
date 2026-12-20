using System.Text.Json;
using System.Text.RegularExpressions;
using GateKit.Home;
namespace Geometry;

static class AssetSurvey
{
    static readonly Regex Consumable = new(@"(?:^|_)(Potion|Scroll|Poison|Grenade|Elixir|Bomb)(?:_|$)", RegexOptions.IgnoreCase);
    public static void List(string dbPath, string familyData, string coverage, string output)
    {
        using var db = HomeDatabase.OpenReadOnly(dbPath); Directory.CreateDirectory(output);
        List<string?[]> Q(string sql, string? key = null)
        {
            using var command = db.CreateCommand(); command.CommandText = sql; if (key != null) command.Parameters.AddWithValue("$id", key);
            var output = new List<string?[]>(); using var cursor = command.ExecuteReader(); while (cursor.Read()) output.Add(Enumerable.Range(0, cursor.FieldCount).Select(i => cursor.IsDBNull(i) ? null : cursor.GetString(i)).ToArray()); return output;
        }
        void Save(string name, object value) => File.WriteAllText(Path.Combine(output, name), JsonSerializer.Serialize(value, new JsonSerializerOptions { WriteIndented = true }));
        var tables = new Dictionary<string, string[]>(); var equipment = new Dictionary<string, string[]>();
        foreach (var text in Q("select t.path,x.content from texts t join texts_fts x on x.rowid=t.id where lower(t.path) like '%/generated/equipment.txt' or lower(t.path) like '%/treasuretable.txt' order by t.id"))
        {
            bool loot = text[0]!.EndsWith("treasuretable.txt", StringComparison.OrdinalIgnoreCase);
            foreach (var def in Regex.Split(text[1]!, loot ? "(?im)^new treasuretable \"" : "(?im)^new equipment \"").Skip(1))
            {
                int cut = def.IndexOf('"'); if (cut < 1) continue;
                (loot ? tables : equipment)[def[..cut]] = Regex.Matches(def[(cut + 1)..], loot ? "(?im)^object category \"([^\"]+)\"" : "(?im)^add equipment entry \"([^\"]+)\"").Select(m => m.Groups[1].Value).ToArray();
            }
        }
        var families = JsonDocument.Parse(File.ReadAllText(familyData)).RootElement; var direct = new Dictionary<string, object>();
        foreach (var family in families.EnumerateObject())
        {
            var sources = family.Value; List<object> hits = []; foreach (var origin in sources.EnumerateObject()) foreach (var entry in origin.Value.EnumerateArray())
            {
                if (!entry.TryGetProperty("equipment", out var value) || value.ValueKind != JsonValueKind.String || !equipment.TryGetValue(value.GetString()!, out var eq)) continue;
                var interesting = eq.Where(s => Consumable.IsMatch(s)).ToArray(); if (interesting.Length > 0) hits.Add(new { source = origin.Name, entity = entry.GetProperty("name"), template = entry.TryGetProperty("template", out var t) ? t : entry.GetProperty("id"), equipment = value, items = interesting });
            }
            direct[family.Name] = new { templates = sources.GetProperty("templates").GetArrayLength(), placedOverrides = sources.GetProperty("placedEquipment").GetArrayLength(), directConsumables = hits };
        }
        Save("vanilla.json", direct);
        var templateRows = Q("select uuid,name,parent,stats,visual,type from templates"); var templates = templateRows.ToDictionary(r => r[0]!);
        var attributes = Q("select o.key,n.name,a.value from objects o join attrs a on a.object_id=o.id join names n on n.id=a.attr_id where n.name in ('InventoryList/InventoryItem.Object','Treasures/TreasureItem.Object','TradeTreasures/TreasureItem.Object') order by o.id").Where(x => x[0] != null).ToLookup(x => x[0]!);
        var cache = new Dictionary<string, string[]?>(); string[]? PathTo(string key)
        {
            if (cache.TryGetValue(key, out var found)) return found; var work = new Queue<(string, string[])>(); work.Enqueue((key, [key])); HashSet<string> seen = [];
            while (work.TryDequeue(out var n)) { if (!seen.Add(n.Item1) || !tables.TryGetValue(n.Item1, out var vals)) continue; foreach (var v in vals) { string id = v.StartsWith("I_") || v.StartsWith("T_") ? v[2..] : v; if ((v.StartsWith("I_") || !tables.ContainsKey(id)) && Consumable.IsMatch(id)) return cache[key] = [.. n.Item2, v]; if (tables.ContainsKey(id)) work.Enqueue((id, [.. n.Item2, id])); } }
            return cache[key] = null;
        }
        var lootResult = new Dictionary<string, object>();
        foreach (var group in File.ReadLines(coverage).Skip(1).Select(s => s.Split('\t')).Where(r => r.Length >= 5 && r[4].Length > 0).GroupBy(r => r[4]))
        {
            int count = 0, trade = 0; var examples = new Dictionary<string, object>();
            foreach (var row in group)
            {
                var fields = new Dictionary<string, IEnumerable<string>>(); var uid = row[1]; HashSet<string> visited = [];
                while (uid != null && visited.Add(uid) && templates.TryGetValue(uid, out var t)) { foreach (var a in attributes[uid].GroupBy(x => x[1]!)) fields.TryAdd(a.Key, a.Select(x => x[2]!).Distinct().Order()); uid = t[2]; }
                bool hasLoot = false, hasTrade = false; foreach (var (field, values) in fields) { foreach (var v in values) { var path = PathTo(v); if (path == null) continue; if (field.StartsWith("Trade")) hasTrade = true; else hasLoot = true; examples.TryAdd(field, new { actor = row[0], template = row[1], path }); break; } }
                if (hasLoot) count++; if (hasTrade) trade++;
            }
            lootResult[group.Key] = new { templates = group.Count(), templatesWithLoot = count, templatesWithTrade = trade, examples };
        }
        Save("loot-paths.json", lootResult);
        var itemRows = templateRows.Where(t => t[5]?.Equals("item", StringComparison.OrdinalIgnoreCase) == true).ToArray();
        var visuals = new Dictionary<string, List<string>>(); var grenades = new Dictionary<string, List<object>>();
        foreach (var t in itemRows)
        {
            string? visual = null; bool grenade = false; var id = t[0]; HashSet<string> seen = [];
            while (id != null && seen.Add(id) && templates.TryGetValue(id, out var u)) { visual ??= string.IsNullOrWhiteSpace(u[4]) ? null : u[4]; grenade |= Regex.IsMatch((u[1] ?? "") + " " + (u[3] ?? ""), @"(?:^GRN_|grenade|smoke.?powder|bomb|brilliantretort)", RegexOptions.IgnoreCase); id = u[2]; }
            if (visual == null) continue; if (!visuals.TryGetValue(visual, out var vs)) visuals[visual] = vs = []; vs.Add(t[1]!); if (grenade) { if (!grenades.ContainsKey(visual)) grenades[visual] = []; grenades[visual].Add(new { id = t[0], name = t[1], stats = t[3] }); }
        }
        Save("grenade-models.json", grenades);
        var effectAttrs = Q("select o.key,o.name,s.path,s.package,n.name,a.value from objects o join sources s on s.id=o.source_id join attrs a on a.object_id=o.id join names n on n.id=a.attr_id where n.name in ('Attachments.UUID','SourceFile','Looping','Dependencies/DependentResource.Object') order by o.id,a.rowid").Where(x => x[0] != null).ToLookup(x => x[0]!);
        var effects = new Dictionary<string, object>(); List<object> linked = [];
        foreach (var (id, names) in visuals)
        {
            List<string> found = []; foreach (string effect in effectAttrs[id].Where(r => r[4] == "Attachments.UUID").Select(r => r[5]!).Distinct())
            {
                var attr = effectAttrs[effect]; var src = attr.FirstOrDefault(r => r[4] == "SourceFile" && r[5]!.EndsWith(".lsfx", StringComparison.OrdinalIgnoreCase)); if (src == null) continue; found.Add(effect); if (effects.ContainsKey(effect)) continue;
                var overlays = new Dictionary<string, string>(); foreach (var dep in attr.Where(r => r[4] == "Dependencies/DependentResource.Object")) foreach (var entry in Q("select distinct name from objects where key=$id and name glob 'VFX_OverlayMaterial*'", dep[5])) overlays[dep[5]!] = entry[0]!;
                effects[effect] = new { name = src[1], bank = src[2], package = src[3], source = src[5], overlays, looping = attr.Any(r => r[4] == "Looping" && r[5] == "True") };
            }
            if (found.Count > 0) linked.Add(new { visual = id, templates = names.Distinct().Order(), effects = found });
        }
        Save("item-effects.json", new { indexedItems = itemRows.Length, resolvedVisuals = visuals.Count, visuals = linked, effects });
    }
}

