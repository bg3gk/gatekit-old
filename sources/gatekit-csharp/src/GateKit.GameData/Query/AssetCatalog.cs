using System.CommandLine;
using System.Security.Cryptography;
using System.Text.Json;

namespace GateKit.GameData.Query;

internal static class AssetCatalog
{
    public static Command CreateCommand(Option<string> database)
    {
        var output = new Option<string>("--output") { Required = true, Description = "path to Script Extender storage's NotEnoughAssets/catalog.json" };
        var language = new Option<string>("--language") { DefaultValueFactory = _ => "English" };
        var mods = new Option<string[]>("--load-order") { Description = "enabled mod folders in loading order", AllowMultipleArgumentsPerToken = true };
        var command = new Command("asset-catalog", "export indexed assets for Not Enough Assets") { output, language, mods };
        command.SetAction(result =>
        {
            using var db = ReadOnlyDb.Open(result.GetValue(database)!);
            if (db.Rows("SELECT name FROM sqlite_master WHERE name IN ('asset_definitions','asset_localization')").Count != 2)
            {
                Console.Error.WriteLine("Rebuild this index with gatekit data build to export asset definitions.");
                return 1;
            }
            Write(db, result.GetValue(output)!, result.GetValue(language)!, result.GetValue(mods) ?? []);
            return 0;
        });
        return command;
    }

    private static void Write(ReadOnlyDb db, string output, string language, IReadOnlyList<string> orderedMods)
    {
        var ranks = FileKinds.ModOrder.Concat(orderedMods).Distinct(StringComparer.OrdinalIgnoreCase)
            .Select((name, index) => (name, index)).ToDictionary(pair => pair.name, pair => pair.index, StringComparer.OrdinalIgnoreCase);
        var activeMods = orderedMods.ToHashSet(StringComparer.OrdinalIgnoreCase);
        var owners = db.Rows("SELECT package, path FROM files WHERE path LIKE 'Mods/%/meta.lsx' ORDER BY path")
            .GroupBy(row => row.S("package")!).ToDictionary(group => group.Key,
                group => group.Select(row => FileKinds.ModOf(row.S("path")!)).Distinct(StringComparer.OrdinalIgnoreCase).ToArray());
        string Owner(Row row)
        {
            var mod = row.S("mod") ?? "";
            var package = row.S("package")!;
            return owners.TryGetValue(package, out var choices) && choices.Length == 1 ? choices[0] : mod;
        }

        var definitions = db.Rows("SELECT * FROM asset_definitions ORDER BY id")
            .Select(row => (Row: row, Owner: Owner(row)))
            .Where(definition => ranks.ContainsKey(definition.Owner) || definition.Owner.Length == 0 ||
                FileKinds.BasePackages.Contains(definition.Row.S("package")) ||
                definition.Row.S("package")!.StartsWith("Patch", StringComparison.OrdinalIgnoreCase))
            .OrderBy(definition => ranks.GetValueOrDefault(definition.Owner, -1))
            .ToLookup(definition => definition.Row.S("uuid")!, StringComparer.OrdinalIgnoreCase);
        var translations = db.Rows("SELECT handle, text FROM loca WHERE lang = ? COLLATE NOCASE AND variant = ''", language)
            .ToDictionary(row => row.S("handle")!, row => row.S("text"));
        var modTranslations = db.Rows("SELECT rowid, package, path, handle, text FROM asset_localization ORDER BY rowid")
            .Select(row => (Row: row, Rank: ranks.GetValueOrDefault(Owner(row), -1)))
            .Where(entry => entry.Rank >= 0 && entry.Row.S("path")!.Split('/').Skip(1)
                .Any(part => string.Equals(Path.GetFileNameWithoutExtension(part), language, StringComparison.OrdinalIgnoreCase)))
            .OrderBy(entry => entry.Rank);
        foreach (var entry in modTranslations)
            translations[entry.Row.S("handle")!] = entry.Row.S("text");
        var statContext = db.Rows("""
            SELECT s.name, s.mod, f.value, s.package FROM stats s JOIN stat_fields f ON f.stat_id = s.id
            WHERE f.field IN ('DisplayName','BookContent','Tooltip','RootTemplate') OR f.field LIKE '%Description'
            ORDER BY s.id
            """).Where(row => ranks.ContainsKey(Owner(row)) || Owner(row).Length == 0)
            .ToLookup(row => row.S("name"));
        var bookKeys = db.Rows("""
            SELECT o.key AS uuid, a.value AS book_id FROM v_attrs a JOIN objects o ON o.id = a.object_id
            WHERE a.attr LIKE '%.BookId' AND o.key IS NOT NULL
            """).ToLookup(row => row.S("uuid"), row => row.S("book_id"));
        var books = db.Rows("""
            SELECT o.key AS book_id, a.value AS handle, o.package, o.mod FROM v_objects o
            JOIN v_attrs a ON a.object_id = o.id
            WHERE o.node = 'TranslatedStringKey' AND a.attr = 'Content' AND o.key IS NOT NULL
            """).Where(row => ranks.ContainsKey(Owner(row))).ToLookup(row => row.S("book_id"), row => row.S("handle"));

        string? Localized(string? value)
        {
            if (value is null) return null;
            return translations.GetValueOrDefault(value.Split(';', 2)[0]) ?? value;
        }

        var assets = definitions.OrderBy(group => group.Key, StringComparer.OrdinalIgnoreCase).Select(group =>
        {
            var (effective, _) = group.Last();
            var related = new List<Row> { effective };
            var visited = new HashSet<string>(StringComparer.OrdinalIgnoreCase) { group.Key };
            while (related[^1].S("template") is { Length: > 0 } parent && visited.Add(parent) &&
                definitions[parent].LastOrDefault().Row is { } parentDefinition)
                related.Add(parentDefinition);
            var stats = related.Select(row => row.S("stats")).FirstOrDefault(value => !string.IsNullOrEmpty(value));
            var context = (effective.S("context") ?? "").Split('\n', StringSplitOptions.RemoveEmptyEntries);
            var displayName = Localized(related.Select(row => row.S("display_handle")).FirstOrDefault(value => !string.IsNullOrEmpty(value)));
            return new
            {
                uuid = group.Key, name = effective.S("name"), type = effective.S("type"),
                template = effective.S("path")!.Contains("/RootTemplates/", StringComparison.OrdinalIgnoreCase) ? null : effective.S("template"),
                displayName, icon = effective.S("icon"), visual = effective.S("visual"),
                source = group.First().Owner,
                overrides = group.Skip(1).Select(definition => definition.Owner)
                    .Concat(statContext[stats].Select(Owner).Where(activeMods.Contains)).Where(owner => owner.Length > 0 &&
                        !string.Equals(owner, group.First().Owner, StringComparison.OrdinalIgnoreCase))
                    .Distinct(StringComparer.OrdinalIgnoreCase).OrderBy(owner => ranks.GetValueOrDefault(owner, -1)),
                searchText = string.Join('\n', context.Concat(statContext[stats].Select(row => row.S("value")))
                    .Concat(related.SelectMany(row => bookKeys[row.S("uuid")]).SelectMany(id => books[id])).Select(Localized)
                    .Append(stats).Append(effective.S("path")).Distinct()),
            };
        });

        var path = Path.GetFullPath(output);
        var directory = Path.GetDirectoryName(path)!;
        var partsName = Path.GetFileNameWithoutExtension(path) + ".parts";
        var partsDirectory = Path.Combine(directory, partsName);
        Directory.CreateDirectory(partsDirectory);
        var parts = new List<string>();
        foreach (var chunk in assets.Chunk(2048))
        {
            var bytes = JsonSerializer.SerializeToUtf8Bytes(new { assets = chunk });
            var name = Convert.ToHexStringLower(SHA256.HashData(bytes)) + ".json";
            var target = Path.Combine(partsDirectory, name);
            if (!File.Exists(target)) WriteAtomically(target, bytes);
            parts.Add(partsName + "/" + name);
        }
        WriteAtomically(path, JsonSerializer.SerializeToUtf8Bytes(new { parts }));
    }

    private static void WriteAtomically(string path, byte[] bytes)
    {
        var temporary = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            File.WriteAllBytes(temporary, bytes);
            File.Move(temporary, path, overwrite: true);
        }
        finally
        {
            File.Delete(temporary);
        }
    }
}
