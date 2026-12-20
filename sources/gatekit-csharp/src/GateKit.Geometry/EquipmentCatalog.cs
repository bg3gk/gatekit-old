using System.Text.Json;
using GateKit.Home;
using GateKit.Json;

namespace Geometry;

static class EquipmentCatalog
{
    sealed record Template(string Id, string Name, string Parent, string Stat, string Visual);

    public static void Write(string database, string output)
    {
        using var db = HomeDatabase.OpenReadOnly(database);
        var templates = new Dictionary<string, Template>(StringComparer.OrdinalIgnoreCase);
        using (var command = db.CreateCommand())
        {
            command.CommandText = """
                SELECT uuid, ifnull(name,''), ifnull(parent,''), ifnull(stats,''), ifnull(visual,'')
                FROM templates WHERE lower(type) = 'item' ORDER BY uuid
                """;
            using var reader = command.ExecuteReader();
            while (reader.Read())
            {
                var row = new Template(reader.GetString(0), reader.GetString(1), reader.GetString(2),
                    reader.GetString(3), reader.GetString(4));
                templates.Add(row.Id, row);
            }
        }
        var stats = new Dictionary<string, string>(StringComparer.Ordinal);
        using (var command = db.CreateCommand())
        {
            command.CommandText = "SELECT DISTINCT name, type FROM stats WHERE type IN ('Armor','Weapon')";
            using var reader = command.ExecuteReader();
            while (reader.Read()) stats[reader.GetString(0)] = reader.GetString(1);
        }
        var variants = new Dictionary<string, Dictionary<string, SortedSet<string>>>(StringComparer.OrdinalIgnoreCase);
        using (var command = db.CreateCommand())
        {
            command.CommandText = """
                SELECT o.id, o.key, n.name, a.value
                FROM attrs a JOIN names n ON n.id=a.attr_id JOIN objects o ON o.id=a.object_id
                WHERE n.name IN ('Equipment/Visuals/Object.MapKey','Equipment/Visuals/Object/MapValue.Object')
                    AND o.key IS NOT NULL AND a.value IS NOT NULL
                ORDER BY o.id, a.rowid
                """;
            using var reader = command.ExecuteReader();
            long objectId = -1;
            string? body = null;
            while (reader.Read())
            {
                if (objectId != reader.GetInt64(0))
                {
                    objectId = reader.GetInt64(0);
                    body = null;
                }
                var id = reader.GetString(1);
                if (!templates.ContainsKey(id)) continue;
                var value = reader.GetString(3);
                if (reader.GetString(2) == "Equipment/Visuals/Object.MapKey")
                {
                    body = value;
                    continue;
                }
                if (body == null || !Guid.TryParse(value, out var guid) || guid == Guid.Empty) continue;
                if (!variants.TryGetValue(id, out var byBody))
                    variants[id] = byBody = new(StringComparer.Ordinal);
                if (!byBody.TryGetValue(body, out var visuals))
                    byBody[body] = visuals = new(StringComparer.Ordinal);
                visuals.Add(value);
            }
        }

        var rows = new List<object>();
        foreach (var item in templates.Values)
        {
            var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            string stat = "", inventoryVisual = "";
            var byBody = new SortedDictionary<string, SortedSet<string>>(StringComparer.Ordinal);
            for (Template? parent = item; parent != null && seen.Add(parent.Id); parent = templates.GetValueOrDefault(parent.Parent))
            {
                if (stat.Length == 0) stat = parent.Stat;
                if (inventoryVisual.Length == 0) inventoryVisual = parent.Visual;
                if (!variants.TryGetValue(parent.Id, out var inherited)) continue;
                foreach (var (body, visuals) in inherited) byBody.TryAdd(body, visuals);
            }
            if (!stats.TryGetValue(stat, out var kind)) continue;
            rows.Add(new { template = item.Id, name = item.Name, stat, kind, inventoryVisual, wornVisualsByBody = byBody });
        }
        File.WriteAllText(output, JsonText.Format(JsonSerializer.SerializeToNode(new { version = 1, items = rows })!));
    }
}
