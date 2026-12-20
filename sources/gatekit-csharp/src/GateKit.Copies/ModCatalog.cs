using System.Text.Json;
using System.Xml.Linq;
using LSLib.LS;

namespace GateKit.Copies;

public sealed record ModManifest(string? Logo, string? Banner, string? About, string[]? LoadBefore, string[]? LoadAfter);

public sealed record PackagedMod(BridgeMod Module, string Author, string Description, string PublishHandle,
    string[] Conflicts, ModManifest Manifest, string? Logo, string? Banner, string? About,
    IReadOnlyDictionary<string, string> Media);

public static class ModCatalog
{
    public static readonly JsonSerializerOptions Json = new(JsonSerializerDefaults.Web);

    public static IReadOnlyList<PackagedMod> Read(string folder, string? assets = null, TextWriter? log = null)
    {
        var mods = new Dictionary<string, PackagedMod>(StringComparer.OrdinalIgnoreCase);
        if (!Directory.Exists(folder)) return [];
        foreach (var pak in Directory.EnumerateFiles(folder, "*.pak").Order(StringComparer.OrdinalIgnoreCase))
        {
            try
            {
                using var package = new PackageReader().Read(pak);
                var entries = package.Files.Where(entry => !entry.IsDeletion())
                    .ToDictionary(entry => entry.Name.Replace('\\', '/'), StringComparer.OrdinalIgnoreCase);
                string? ReadText(string? path)
                {
                    if (path == null || !entries.TryGetValue(path, out var entry) || entry.Size() > 2 * 1024 * 1024) return null;
                    using var stream = entry.CreateContentReader();
                    if (stream.Length > 2 * 1024 * 1024) return null;
                    using var reader = new StreamReader(stream);
                    return reader.ReadToEnd();
                }

                foreach (var prefix in entries.Keys.Where(path => path.StartsWith("Mods/", StringComparison.OrdinalIgnoreCase)
                    && path.EndsWith("/meta.lsx", StringComparison.OrdinalIgnoreCase) && path.Count(c => c == '/') == 2)
                    .Select(path => path[..^"meta.lsx".Length]))
                {
                    var xml = XDocument.Parse(ReadText(prefix + "meta.lsx") ?? "");
                    XElement? Node(string id) => xml.Descendants("node").FirstOrDefault(e => (string?)e.Attribute("id") == id);
                    string Attr(XElement? node, string id) => (string?)node?.Elements("attribute")
                        .FirstOrDefault(e => (string?)e.Attribute("id") == id)?.Attribute("value") ?? "";
                    string[] Relations(string node) => Node(node)?.Descendants("node")
                        .Select(e => Attr(e, "UUID")).Where(u => Guid.TryParse(u, out _)).ToArray() ?? [];
                    var info = Node("ModuleInfo");
                    if (!Guid.TryParse(Attr(info, "UUID"), out var id) || Attr(info, "Folder") is not { Length: > 0 } name) continue;
                    var version = Attr(info, "Version64");
                    var mod = new BridgeMod(pak, name, id.ToString(), Attr(info, "Name"),
                        version.Length > 0 ? version : "36028797018963968", Relations("Dependencies"));
                    var manifest = new ModManifest(null, null, null, null, null);
                    try
                    {
                        if (ReadText(prefix + "GateKit.json") is { } json)
                            manifest = JsonSerializer.Deserialize<ModManifest>(json, Json) ?? manifest;
                    }
                    catch (JsonException e) { log?.WriteLine($"{mod.Folder}/GateKit.json: {e.Message}"); }
                    string? image(string? path)
                    {
                        if (assets == null || !Relative(path) || !entries.TryGetValue(prefix + path, out var entry)) return null;
                        var extension = Path.GetExtension(path)!.ToLowerInvariant();
                        if (extension is not (".png" or ".jpg" or ".jpeg" or ".dds" or ".tga" or ".bmp")
                            || entry.Size() > 16 * 1024 * 1024) return null;
                        using var stream = entry.CreateContentReader();
                        if (stream.Length > 16 * 1024 * 1024) return null;
                        using var buffer = new MemoryStream();
                        stream.CopyTo(buffer);
                        var bytes = buffer.ToArray();
                        var output = Path.Combine(assets, Convert.ToHexStringLower(System.Security.Cryptography.SHA256.HashData(bytes)) + extension);
                        Directory.CreateDirectory(assets);
                        if (!File.Exists(output)) File.WriteAllBytes(output, bytes);
                        return output;
                    }
                    var about = Relative(manifest.About) ? ReadText(prefix + manifest.About) : null;
                    var media = new Dictionary<string, string>(StringComparer.Ordinal);
                    if (about != null && assets != null)
                    {
                        foreach (System.Text.RegularExpressions.Match match in System.Text.RegularExpressions.Regex.Matches(
                            about, @"!\[[^\]]+\]\(([^\s)]+)\)"))
                        {
                            var path = match.Groups[1].Value;
                            if (!media.ContainsKey(path) && image(path) is { } cached) media.Add(path, cached);
                        }
                    }
                    mods.TryAdd(mod.Uuid, new PackagedMod(mod, Attr(info, "Author"), Attr(info, "Description"),
                        Attr(info, "PublishHandle"), Relations("Conflicts"), manifest,
                        image(manifest.Logo) ?? image("thumbnail.png") ?? image("thumbnail.jpg"), image(manifest.Banner),
                        about, media));
                }
            }
            catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException
                or System.Xml.XmlException or NotAPackageException or ArgumentException)
            {
                log?.WriteLine($"{Path.GetFileName(pak)}: {e.Message}");
            }
        }
        return [.. mods.Values];
    }

    private static bool Relative(string? path) => !string.IsNullOrWhiteSpace(path)
        && !path.Contains('\\') && !path.Contains(':')
        && path.Split('/').All(part => part.Length > 0 && part is not ("." or ".."));
}
