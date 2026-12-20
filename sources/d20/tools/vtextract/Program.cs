// find <gtsDir> <gtex>          which tile set holds the texture, and the page files its full-size tiles are in
// extract <gts> <gtex> <outDir>  the texture's layers (at the finest level that exists) as DDS
using LSLib.VirtualTextures;

if (args[0] == "find")
{
    foreach (var gts in Directory.EnumerateFiles(args[1], "*.gts"))
    {
        var set = new VirtualTileSet(gts);
        var tex = set.FourCCMetadata.ExtractTextureMetadata().FirstOrDefault(t => t.Name == args[2]);
        if (tex == null) continue;
        Console.WriteLine($"{gts}: {tex.Width}x{tex.Height} at {tex.X},{tex.Y}; layers {set.TileSetLayers.Length}, levels {set.TileSetLevels.Length}");
        var tlW = set.Header.TileWidth - set.Header.TileBorder * 2;
        var tlH = set.Header.TileHeight - set.Header.TileBorder * 2;
        var pages = new HashSet<string>();
        GTSFlatTileInfo info = new();
        for (var level = 0; level < set.TileSetLevels.Length; level++)
        {
            var lv = 1 << level;
            for (var layer = 0; layer < set.TileSetLayers.Length; layer++)
                for (var y = tex.Y / tlH / lv; y <= (tex.Y + tex.Height - 1) / tlH / lv; y++)
                    for (var x = tex.X / tlW / lv; x <= (tex.X + tex.Width - 1) / tlW / lv; x++)
                        if (set.GetTileInfo(level, layer, x, y, ref info)) pages.Add(set.PageFileInfos[info.PageFileIndex].FileName);
            if (pages.Count > 0) { Console.WriteLine($"level {level}: " + string.Join(" ", pages)); break; }
        }
    }
}
else if (args[0] == "extract")
{
    var set = new VirtualTileSet(args[1]);
    var tex = set.FourCCMetadata.ExtractTextureMetadata().First(t => t.Name == args[2]);
    Directory.CreateDirectory(args[3]);
    for (var layer = 0; layer < set.TileSetLayers.Length; layer++)
    {
        BC5Image img = null;
        var level = 0;
        do { img = set.ExtractTexture(level, layer, tex); level++; } while (img == null && level < set.TileSetLevels.Length);
        if (img == null) { Console.WriteLine($"layer {layer}: none"); continue; }
        var path = Path.Combine(args[3], $"{tex.Name}_{layer}.dds");
        img.SaveDDS(path);
        Console.WriteLine($"{path}: {img.Width}x{img.Height} (level {level - 1})");
    }
}
