using System.Security.Cryptography;
using GateKit.Copies;
using LSLib.LS;

namespace GateKit.Mods;

public static class ModPack
{
    public static int Verify(string folder, string pak)
    {
        if (!Directory.Exists(folder) || !File.Exists(pak)) throw new ModsException("Both a mod source folder and its .pak must exist");
        try { return VerifyContents(folder, pak); }
        catch (Exception e) when (e is not ModsException and not OutOfMemoryException)
        {
            throw new ModsException($"Cannot compare {pak} with {folder}: {e.Message}");
        }
    }

    private static int VerifyContents(string folder, string pak)
    {
        var expected = LSLibPacker.SourceFiles(folder).ToDictionary(pair => pair.Entry, pair => pair.File, StringComparer.Ordinal);
        var count = expected.Count;
        using var package = new PackageReader().Read(pak);
        foreach (var entry in package.Files)
        {
            var name = entry.Name.Replace('\\', '/');
            if (entry.IsDeletion() || !expected.Remove(name, out var file)) throw new ModsException($"Unexpected package entry: {name}");
            using var actual = entry.CreateContentReader();
            using var source = File.OpenRead(file);
            if (!SHA256.HashData(source).AsSpan().SequenceEqual(SHA256.HashData(actual))) throw new ModsException($"File differs: {name}");
        }
        if (expected.Count != 0) throw new ModsException($"Missing package entry: {expected.Keys.First()}");
        return count;
    }

    public static (string Path, string Sha256) Write(string source, string output, bool replace = false)
    {
        var root = Path.GetFullPath(source);
        var path = Path.GetFullPath(output);
        if (!Directory.Exists(Path.Combine(root, "Mods"))) throw new ModsException($"No Mods directory in {root}");
        if (!Path.GetExtension(path).Equals(".pak", StringComparison.OrdinalIgnoreCase)) throw new ModsException("Output must end in .pak");
        var relative = Path.GetRelativePath(root, path);
        if (!Path.IsPathRooted(relative) && !relative.StartsWith(".." + Path.DirectorySeparatorChar, StringComparison.Ordinal))
            throw new ModsException("Choose an output outside the source tree");
        if (!replace && File.Exists(path)) throw new ModsException($"Package already exists: {path} (use --replace to overwrite)");
        var temp = Path.Combine(Path.GetDirectoryName(path)!, $".{Guid.NewGuid():N}.pak");
        try
        {
            new LSLibPacker().Pack(root, temp);
            string hash;
            using (var stream = File.OpenRead(temp)) hash = Convert.ToHexString(SHA256.HashData(stream));
            File.Move(temp, path, replace);
            return (path, hash);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or CopyException)
        {
            throw new ModsException($"Cannot build {path}: {e.Message}");
        }
        finally { if (File.Exists(temp)) File.Delete(temp); }
    }
}
