using System.Security.Cryptography;
using LSLib.LS;
using LSLib.LS.Enums;

namespace GateKit.Copies;

/// <summary>Prepare a separate save for resource-only controls, preserving all payloads except module declarations.</summary>
public static class SaveFixture
{
    static IEnumerable<Node> Nodes(Node parent)
    {
        yield return parent;
        foreach (var child in parent.Children.Values.SelectMany(list => list))
            foreach (var node in Nodes(child)) yield return node;
    }

    static List<Node> Modules(Resource resource) => resource.Regions.Values.SelectMany(Nodes)
        .Single(n => n.Name == "ModuleSettings").Children["Mods"].Single().Children["ModuleShortDesc"];

    static Resource ReadMetadata(string path)
    {
        using var input = File.OpenRead(path);
        using var reader = new LSFReader(input);
        return reader.Read();
    }

    static Resource ReadSaveMetadata(string source)
    {
        using var package = new PackageReader().Read(source);
        var metadata = package.Files.Single(entry => entry.Name == "meta.lsf" && !entry.IsDeletion());
        using var content = metadata.CreateContentReader();
        using var reader = new LSFReader(content);
        return reader.Read();
    }

    public static object ReadIdentity(string source)
    {
        var root = ReadSaveMetadata(source).Regions["MetaData"];
        var attributes = root.Children["MetaData"].Single().Attributes;
        string? Field(string key) => attributes.TryGetValue(key, out var attribute) ? attribute.Value?.ToString() : null;
        return new { GameID = Field("GameID"), GameSessionID = Field("GameSessionID"), SaveGameID = Field("SaveGameID") };
    }

    public static string[] ReadModuleFolders(string source)
    {
        return Modules(ReadSaveMetadata(source)).Select(module => module.Attributes["Folder"].Value.ToString()
            ?? throw new InvalidDataException("Save module has no folder")).ToArray();
    }

    public static object Create(string source, string output, IEnumerable<string> modules)
    {
        var wanted = modules.ToHashSet(StringComparer.Ordinal);
        if (wanted.Count == 0 || File.Exists(output)) throw new IOException("Provide retained module names and a new output save");
        var directory = Directory.CreateTempSubdirectory("gatekit-save-");
        var parent = Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(output))!);
        var temporary = Path.Combine(parent.FullName, "." + Guid.NewGuid() + ".lsv");
        try
        {
            using var original = new PackageReader().Read(source);
            if (original.Version != PackageVersion.V18) throw new InvalidDataException("Only BG3 LSPK v18 saves are supported");
            var build = new PackageBuildData { Version = PackageVersion.V18, Compression = CompressionMethod.LZ4,
                CompressionLevel = LSCompressionLevel.Fast, Hash = true };
            var hashes = new Dictionary<string, string>(StringComparer.Ordinal);
            var originalMembers = new Dictionary<string, string>(StringComparer.Ordinal);
            bool changed = false;
            // BG3's save checksum follows its ordered member listing, not the reader's on-disk descriptor order.
            foreach (var entry in original.Files.OrderBy(f => f.Name, StringComparer.InvariantCulture))
            {
                if (entry.IsDeletion()) throw new InvalidDataException("Unexpected deleted save member");
                var disk = Path.Combine(directory.FullName, hashes.Count + ".data");
                using (var stream = entry.CreateContentReader())
                using (var file = File.Create(disk))
                {
                    stream.CopyTo(file);
                }
                originalMembers.Add(entry.Name, disk);
                if (entry.Name == "meta.lsf")
                {
                    var resource = ReadMetadata(disk);
                    var mods = Modules(resource);
                    string Folder(Node n) => (string)n.Attributes["Folder"].Value;
                    if (!wanted.IsSubsetOf(mods.Select(Folder))) throw new InvalidDataException("A requested module was absent from the source save");
                    if (mods.RemoveAll(n => !wanted.Contains(Folder(n))) != 0)
                    {
                        disk += ".modified";
                        using var outputMetadata = File.Create(disk);
                        new LSFWriter(outputMetadata) { MetadataFormat = resource.MetadataFormat ?? LSFMetadataFormat.None }.Write(resource);
                    }
                    var checkedMods = Modules(ReadMetadata(disk));
                    if (!wanted.SetEquals(checkedMods.Select(Folder))) throw new InvalidDataException("Saved module list differs");
                    changed = true;
                }
                using var data = File.OpenRead(disk);
                hashes.Add(entry.Name, Convert.ToHexString(SHA256.HashData(data)));
                build.Files.Add(PackageBuildInputFile.CreateFromFilesystem(disk, entry.Name));
            }
            if (!changed) throw new InvalidDataException("Save has no meta.lsf");
            var physical = original.Files.Select(f => f.Name).ToArray();
            var orders = new IEnumerable<string>[] { physical.Order(StringComparer.Ordinal), physical.Order(StringComparer.InvariantCulture),
                physical.Order(StringComparer.OrdinalIgnoreCase), physical };
            var verifiedOrder = orders.FirstOrDefault(order => ArchiveHash(order, originalMembers).SequenceEqual(original.Metadata.Md5))
                ?? throw new InvalidDataException("The save's stored checksum does not match its original members");
            var writes = build.Files.ToDictionary(f => f.Path, StringComparer.Ordinal);
            build.Files.Clear();
            foreach (var member in verifiedOrder) build.Files.Add(writes[member]);
            using (var writer = PackageWriterFactory.Create(build, temporary)) writer.Write();
            using (var verify = new PackageReader().Read(temporary))
            {
                if (verify.Files.Count != hashes.Count) throw new InvalidDataException("Save member count changed");
                foreach (var entry in verify.Files)
                {
                    using var data = entry.CreateContentReader();
                    if (Convert.ToHexString(SHA256.HashData(data)) != hashes[entry.Name]) throw new InvalidDataException($"Save member differs: {entry.Name}");
                }
            }
            File.Move(temporary, output);
            using var finished = File.OpenRead(output);
            return new { file = output, SHA256 = Convert.ToHexString(SHA256.HashData(finished)), retainedModules = wanted.Order(), entries = hashes };
        }
        finally
        {
            if (File.Exists(temporary)) File.Delete(temporary);
            directory.Delete(true);
        }
    }

    static byte[] ArchiveHash(IEnumerable<string> order, Dictionary<string,string> members)
    {
        using var digest = IncrementalHash.CreateHash(HashAlgorithmName.MD5);
        var buffer = new byte[65536];
        foreach (var name in order)
        {
            using var file = File.OpenRead(members[name]);
            int n;
            while ((n = file.Read(buffer)) != 0) digest.AppendData(buffer, 0, n);
        }
        return digest.GetHashAndReset().Select(x => unchecked((byte)(x + 1))).ToArray();
    }
}
