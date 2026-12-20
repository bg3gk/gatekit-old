// Texture experiment helper: `dotnet run tex.cs -- <command> ...` (.NET 10 SDK, LSLib through GateKit's managed build).
//   pak <modDir> <out.pak> <stageDir> <spec>...   stage a test mod and pack it:
//        copies <modDir> (one holding Mods/D20LoadingIndicator/...), writes each texture of <spec> into
//        Mods/D20LoadingIndicator/GUI/Assets/D20Tex/<name>.DDS, and writes GUI/metadata.lsf listing them all.
//        <spec> = name:width:height:frames:format[:none or :WxH, the metadata left out or given a wrong size]
//          frames 0 = a checker; n = an n x n sprite sheet (row-major, each frame its own hue, a white bar
//          that walks across the frames, round sprites on transparent corners)
//          format bgra (uncompressed 32-bit, legacy DDS header), bc3 (DXT5, legacy header), bc7 (DX10 header,
//          DXGI 98 BC7_UNORM, as the game's own GUI textures; a plain mode-6 encoder, good enough for tests)
//   conv <in.lsf|lsx> <out.lsx|lsf>                convert a resource between LSF and LSX
//   ddsinfo <file.dds>...                          print a DDS header: size, mips, format
// Example (the basic test): pak mod-basic out.pak stage checker:256:256:0:bgra sheet:512:512:4:bgra
#:project ../../../gatekit/external/lslib-core/LSLib.Core.csproj

using System.Text;
using LSLib.LS;
using LSLib.LS.Enums;

switch (args[0])
{
    case "conv":
        // ResourceUtils is not part of GateKit's LSLib.Core build: the readers and writers are.
        var res = Load(args[1]);
        Save(res, args[2]);
        Console.WriteLine($"{args[1]} -> {args[2]}");
        break;
    case "ddsinfo":
        foreach (var f in args.Skip(1)) DdsInfo(f);
        break;
    case "pak":
        StageAndPack(Path.GetFullPath(args[1]), Path.GetFullPath(args[2]), Path.GetFullPath(args[3]), args.Skip(4).ToArray());
        break;
}

static Resource Load(string path)
{
    using var input = File.OpenRead(path);
    if (path.EndsWith(".lsf", StringComparison.OrdinalIgnoreCase)) return new LSFReader(input).Read();
    using var r = new LSXReader(input);
    return r.Read();
}

static void Save(Resource res, string path)
{
    using var output = File.Create(path);
    if (path.EndsWith(".lsf", StringComparison.OrdinalIgnoreCase))
        new LSFWriter(output) { Version = Game.BaldursGate3.LSFVersion(), MetadataFormat = res.MetadataFormat ?? LSFMetadataFormat.None }.Write(res);
    else
        new LSXWriter(output) { Version = Game.BaldursGate3.LSXVersion(), PrettyPrint = true }.Write(res);
}

static void StageAndPack(string modDir, string pak, string stage, string[] specs)
{
    if (Directory.Exists(stage)) Directory.Delete(stage, true);
    foreach (var f in Directory.EnumerateFiles(modDir, "*", SearchOption.AllDirectories))
    {
        var dst = Path.Combine(stage, Path.GetRelativePath(modDir, f));
        Directory.CreateDirectory(Path.GetDirectoryName(dst)!);
        File.Copy(f, dst);
    }
    var gui = Path.Combine(stage, "Mods", "D20LoadingIndicator", "GUI");
    var assets = Path.Combine(gui, "Assets", "D20Tex");
    Directory.CreateDirectory(assets);

    // GUI/metadata.lsf: the shape of the game's own (DiceSet01.pak, Mods/DiceSet_01/GUI/metadata.lsf). One
    // "Object" per texture: MapKey is its path under GUI/ with the extension .png (the file is .DDS), and
    // w, h (int16) and mipcount (int8) describe it.
    var lsx = new StringBuilder();
    lsx.Append("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<save>\n<version major=\"4\" minor=\"0\" revision=\"9\" build=\"319\" lslib_meta=\"v1,bswap_guids\" />\n");
    lsx.Append("<region id=\"config\"><node id=\"config\"><children><node id=\"entries\"><children>\n");
    foreach (var spec in specs)
    {
        var p = spec.Split(':');
        string name = p[0], fmt = p[4];
        int w = int.Parse(p[1]), h = int.Parse(p[2]), frames = int.Parse(p[3]);
        WriteDds(Path.Combine(assets, name + ".DDS"), w, h, frames, fmt);
        // An optional sixth field tests the metadata itself: "none" leaves the texture out of it, "WxH" lists a wrong size.
        if (p.Length > 5 && p[5] == "none") continue;
        if (p.Length > 5) { var m = p[5].Split('x'); w = int.Parse(m[0]); h = int.Parse(m[1]); }
        lsx.Append($"<node id=\"Object\"><attribute id=\"MapKey\" type=\"FixedString\" value=\"Assets/D20Tex/{name}.png\" /><children>");
        lsx.Append($"<node id=\"entries\"><attribute id=\"h\" type=\"int16\" value=\"{h}\" /><attribute id=\"mipcount\" type=\"int8\" value=\"1\" /><attribute id=\"w\" type=\"int16\" value=\"{w}\" /></node>");
        lsx.Append("</children></node>\n");
    }
    lsx.Append("</children></node></children></node></region>\n</save>\n");
    var lsxPath = Path.Combine(Path.GetDirectoryName(stage)!, "metadata.lsx");
    File.WriteAllText(lsxPath, lsx.ToString());
    Save(Load(lsxPath), Path.Combine(gui, "metadata.lsf"));
    Pack(stage, pak);
}

static void Pack(string source, string pak)
{
    var build = new PackageBuildData { Version = PackageVersion.V18, Compression = CompressionMethod.LZ4, CompressionLevel = LSCompressionLevel.Fast, Priority = 0, Hash = false };
    foreach (var file in Directory.EnumerateFiles(source, "*", SearchOption.AllDirectories).Order(StringComparer.Ordinal))
        build.Files.Add(PackageBuildInputFile.CreateFromFilesystem(file, Path.GetRelativePath(source, file).Replace('\\', '/')));
    if (File.Exists(pak)) File.Delete(pak);
    using (var writer = PackageWriterFactory.Create(build, pak)) writer.Write();
    Console.WriteLine($"{pak} ({new FileInfo(pak).Length} bytes, {build.Files.Count} files)");
}

static void DdsInfo(string f)
{
    var b = new byte[148];
    using (var s = File.OpenRead(f)) s.ReadExactly(b, 0, (int)Math.Min(148, s.Length));
    int U(int o) => BitConverter.ToInt32(b, o);
    var fourcc = Encoding.ASCII.GetString(b, 84, 4);
    var line = $"{Path.GetFileName(f)}: {new FileInfo(f).Length} bytes, {U(16)}x{U(12)}, flags {U(8):x}, pitch {U(20)}, mips {U(28)}, pf flags {U(80):x}, fourcc '{fourcc}', bits {U(88)}, masks {U(92):x} {U(96):x} {U(100):x} {U(104):x}, caps {U(108):x}";
    if (fourcc == "DX10") line += $", dxgi {U(128)}, dim {U(132)}, misc {U(136)}, arr {U(140)}, misc2 {U(144)}";
    Console.WriteLine(line);
}

// The picture, RGBA per pixel.
static (byte R, byte G, byte B, byte A) Pixel(int x, int y, int w, int h, int frames)
{
    if (frames == 0)
    {
        var on = ((x / 32) + (y / 32)) % 2 == 0;
        return on ? ((byte)255, (byte)0, (byte)255, (byte)255) : ((byte)(x * 255 / w), (byte)(y * 255 / h), (byte)0, (byte)255);
    }
    int cw = w / frames, ch = h / frames, cx = x / cw, cy = y / ch, n = cy * frames + cx, lx = x % cw, ly = y % ch;
    var (r, g, b) = Hsv(n * 360.0 / (frames * frames));
    var bar = (int)(cw * (n + 0.5) / (frames * frames));
    if (Math.Abs(lx - bar) < Math.Max(1, cw / 16)) (r, g, b) = (255, 255, 255);
    if (lx < 2 || ly < 2) (r, g, b) = (0, 0, 0);
    double dx = lx - cw / 2.0, dy = ly - ch / 2.0;
    return (r, g, b, dx * dx + dy * dy > cw / 2.0 * (cw / 2.0) ? (byte)0 : (byte)255);
}

static (byte, byte, byte) Hsv(double h)
{
    double c = 1, xx = 1 - Math.Abs(h / 60 % 2 - 1);
    var (r, g, b) = h < 60 ? (c, xx, 0.0) : h < 120 ? (xx, c, 0.0) : h < 180 ? (0.0, c, xx) : h < 240 ? (0.0, xx, c) : h < 300 ? (xx, 0.0, c) : (c, 0.0, xx);
    return ((byte)(r * 255), (byte)(g * 255), (byte)(b * 255));
}

static void WriteDds(string path, int w, int h, int frames, string fmt)
{
    using var o = new BinaryWriter(new BufferedStream(File.Create(path), 1 << 20));
    var blocks = ((w + 3) / 4) * ((h + 3) / 4);
    o.Write(0x20534444); // "DDS "
    o.Write(124);
    // flags: caps, height, width, pixelformat + pitch (uncompressed) or linear size (compressed)
    o.Write(0x1 | 0x2 | 0x4 | 0x1000 | (fmt == "bgra" ? 0x8 : 0x80000));
    o.Write(h); o.Write(w); o.Write(fmt == "bgra" ? w * 4 : blocks * 16); o.Write(0); o.Write(1);
    for (var i = 0; i < 11; i++) o.Write(0);
    o.Write(32);
    if (fmt == "bgra") { o.Write(0x41); o.Write(0); o.Write(32); o.Write(0x00ff0000); o.Write(0x0000ff00); o.Write(0x000000ff); o.Write(unchecked((int)0xff000000)); }
    else { o.Write(0x4); o.Write(Encoding.ASCII.GetBytes(fmt == "bc3" ? "DXT5" : "DX10")); for (var i = 0; i < 5; i++) o.Write(0); }
    o.Write(0x1000); o.Write(0); o.Write(0); o.Write(0); o.Write(0);
    if (fmt == "bc7") { o.Write(98); o.Write(3); o.Write(0); o.Write(1); o.Write(0); } // BC7_UNORM, 2D, 1 element

    if (fmt == "bgra")
    {
        var row = new byte[w * 4];
        for (var y = 0; y < h; y++)
        {
            for (var x = 0; x < w; x++) { var (r, g, b, a) = Pixel(x, y, w, h, frames); row[x * 4] = b; row[x * 4 + 1] = g; row[x * 4 + 2] = r; row[x * 4 + 3] = a; }
            o.Write(row);
        }
    }
    else
    {
        var px = new (byte R, byte G, byte B, byte A)[16];
        var block = new byte[16];
        for (var by = 0; by < (h + 3) / 4; by++)
            for (var bx = 0; bx < (w + 3) / 4; bx++)
            {
                for (var i = 0; i < 16; i++) px[i] = Pixel(Math.Min(bx * 4 + i % 4, w - 1), Math.Min(by * 4 + i / 4, h - 1), w, h, frames);
                if (fmt == "bc3") Bc3(px, block); else Bc7Mode6(px, block);
                o.Write(block);
            }
    }
    Console.WriteLine($"{path}: {w}x{h} {fmt}, {o.BaseStream.Position} bytes");
}

// BC3 (DXT5): alpha block (a0 > a1: eight levels) + colour block (c0 > c1: four colours), bounding-box endpoints.
static void Bc3((byte R, byte G, byte B, byte A)[] px, byte[] o)
{
    Array.Clear(o);
    byte amax = px.Max(p => p.A), amin = px.Min(p => p.A);
    o[0] = amax; o[1] = amin;
    ulong abits = 0;
    if (amax > amin)
        for (var i = 0; i < 16; i++)
        {
            // levels: 0 = a0, 1 = a1, 2..7 = (6-k)/7 a0 + (k-1)/7 a1 for k=2..7
            var best = 0; var bestd = int.MaxValue;
            for (var k = 0; k < 8; k++)
            {
                var v = k == 0 ? amax : k == 1 ? amin : ((8 - k) * amax + (k - 1) * amin) / 7;
                var d = Math.Abs(v - px[i].A);
                if (d < bestd) { bestd = d; best = k; }
            }
            abits |= (ulong)best << (3 * i);
        }
    for (var i = 0; i < 6; i++) o[2 + i] = (byte)(abits >> (8 * i));
    int R0 = px.Max(p => p.R), G0 = px.Max(p => p.G), B0 = px.Max(p => p.B), R1 = px.Min(p => p.R), G1 = px.Min(p => p.G), B1 = px.Min(p => p.B);
    ushort c0 = (ushort)((R0 >> 3) << 11 | (G0 >> 2) << 5 | B0 >> 3), c1 = (ushort)((R1 >> 3) << 11 | (G1 >> 2) << 5 | B1 >> 3);
    uint cbits = 0;
    if (c0 != c1)
    {
        if (c0 < c1) { (c0, c1) = (c1, c0); }
        var e = new[] { Unpack565(c0), Unpack565(c1) };
        var pal = new (int R, int G, int B)[] { e[0], e[1], ((2 * e[0].R + e[1].R) / 3, (2 * e[0].G + e[1].G) / 3, (2 * e[0].B + e[1].B) / 3), ((e[0].R + 2 * e[1].R) / 3, (e[0].G + 2 * e[1].G) / 3, (e[0].B + 2 * e[1].B) / 3) };
        for (var i = 0; i < 16; i++)
        {
            var best = 0; var bestd = int.MaxValue;
            for (var k = 0; k < 4; k++) { int dr = pal[k].R - px[i].R, dg = pal[k].G - px[i].G, db = pal[k].B - px[i].B; var d = dr * dr + dg * dg + db * db; if (d < bestd) { bestd = d; best = k; } }
            cbits |= (uint)best << (2 * i);
        }
    }
    BitConverter.TryWriteBytes(o.AsSpan(8), c0); BitConverter.TryWriteBytes(o.AsSpan(10), c1); BitConverter.TryWriteBytes(o.AsSpan(12), cbits);
}

static (int R, int G, int B) Unpack565(ushort c) => (((c >> 11) & 31) * 255 / 31, ((c >> 5) & 63) * 255 / 63, (c & 31) * 255 / 31);

// BC7 mode 6: one subset, RGBA endpoints of 7 bits + a p-bit each, 4-bit indices; bounding-box endpoints.
static void Bc7Mode6((byte R, byte G, byte B, byte A)[] px, byte[] o)
{
    int[] lo = [px.Min(p => p.R), px.Min(p => p.G), px.Min(p => p.B), px.Min(p => p.A)];
    int[] hi = [px.Max(p => p.R), px.Max(p => p.G), px.Max(p => p.B), px.Max(p => p.A)];
    int[] e0 = lo.Select(v => v >> 1).ToArray(), e1 = hi.Select(v => v >> 1).ToArray();
    int p0 = 0, p1 = 1;
    int[] W = [0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64];
    int[] E0() => e0.Select(v => v << 1 | p0).ToArray();
    int[] E1() => e1.Select(v => v << 1 | p1).ToArray();
    var idx = new int[16];
    var a = E0(); var b = E1();
    for (var i = 0; i < 16; i++)
    {
        int[] c = [px[i].R, px[i].G, px[i].B, px[i].A];
        var best = 0; var bestd = long.MaxValue;
        for (var k = 0; k < 16; k++)
        {
            long d = 0;
            for (var ch = 0; ch < 4; ch++) { var v = ((64 - W[k]) * a[ch] + W[k] * b[ch] + 32) >> 6; d += (v - c[ch]) * (v - c[ch]); }
            if (d < bestd) { bestd = d; best = k; }
        }
        idx[i] = best;
    }
    if (idx[0] >= 8) { (e0, e1) = (e1, e0); (p0, p1) = (p1, p0); for (var i = 0; i < 16; i++) idx[i] = 15 - idx[i]; }
    UInt128 bits = 0; var pos = 0;
    void Put(int v, int n) { bits |= (UInt128)(uint)v << pos; pos += n; }
    Put(1 << 6, 7); // mode 6
    for (var ch = 0; ch < 4; ch++) { Put(e0[ch], 7); Put(e1[ch], 7); }
    Put(p0, 1); Put(p1, 1);
    Put(idx[0], 3);
    for (var i = 1; i < 16; i++) Put(idx[i], 4);
    for (var i = 0; i < 16; i++) o[i] = (byte)(bits >> (8 * i));
}
