// The Astral Prism itself, ray-traced from the game's own model and material, on the GPU.
//
//   dotnet run tools/prism.cs -- <Variant> [px] [fps] [spp]
//       <Variant>: AstralPrism, Arcane, Vanilla, Honour (motion and colours from dist/rt/<Variant>.scene.json,
//       written by `dotnet run build.cs -- scene`)
//       -> dist/rt/<Variant>.rgba, <Variant>.webm (a preview over black), <Variant>-sheet.png
//
// The model and its textures are Larian's and are never part of this repository: they are read from
// the installed game, extracted once into dist/prism/ (see docs/prism-model.md for the steps):
//   QUEST_Mysterious_Puzzlebox_A.glb           the artefact (Models.pak, GR2 converted by LSLib's Divine)
//   albedo.dds, normal.dds, physical.dds       its virtual texture's three layers (VirtualTextures, by
//                                              LSLib's VirtualTileSet), as uncompressed RGBA DDS (texconv)
//   pulse.dds                                  its material's pulse mask (VFX_BC4_..._GM_01), the same way
//
// The model has a bone for each of its twenty plates (Box_Face_NN) and each of its twelve spikes
// (Spike_NN). Every frame, each plate's bone is moved as the plate lifts off along its normal and tips
// about an axis of its own, in the rhythm the vector mod uses; the mesh is skinned on the CPU and traced
// on the GPU with the game's material: albedo, normal map, metal and roughness, the pulse mask glowing
// in the variant's colour - brighter while a plate is lifted - and the core inside as a light with true
// shadows whose light leaves through the gaps as rays.
#:package ILGPU@1.5.3
#:package ILGPU.Algorithms@1.5.3
#:property PublishAot=false
#:property AllowUnsafeBlocks=true

using System.Diagnostics;
using System.Globalization;
using System.Numerics;
using System.Text.Json;
using ILGPU;
using ILGPU.Algorithms;
using ILGPU.Runtime;

var repo = Path.GetFullPath(Path.Combine(AppContext.GetData("EntryPointFileDirectoryPath") as string ?? ".", ".."));
if (args.Length > 0 && args[0] == "banner") { Banner(repo); return; }
var id = args.Length > 0 ? args[0] : "AstralPrism";
var px = args.Length > 1 ? int.Parse(args[1], CultureInfo.InvariantCulture) : 256;
var fps = args.Length > 2 ? int.Parse(args[2], CultureInfo.InvariantCulture) : 25;
var spp = args.Length > 3 ? int.Parse(args[3], CultureInfo.InvariantCulture) : 4;
var assets = Path.Combine(repo, "dist", "prism");
var rt = Path.Combine(repo, "dist", "rt");
var model = Model.Load(Path.Combine(assets, "QUEST_Mysterious_Puzzlebox_A.glb"));
var motion = Motion.Load(Path.Combine(rt, id + ".scene.json"));
var look = Look.For(id);
if (look.Motes != "") Motes.Load(assets);

using var context = Context.Create(b => b.Default().EnableAlgorithms().Math(MathMode.Fast32BitOnly));
using var accelerator = context.GetPreferredDevice(preferCPU: false).CreateAccelerator(context);
Console.WriteLine($"{accelerator.Name}; {model.Positions.Length} vertices, {model.Indices.Length / 3} triangles, {model.Joints.Length} bones");
var shadowKernel = accelerator.LoadAutoGroupedStreamKernel<Index2D, Params, ArrayView<Tri>, ArrayView<Bound>, ArrayView<float>>(Kernels.Shadow);
var renderKernel = accelerator.LoadAutoGroupedStreamKernel<Index2D, Params, ArrayView<Tri>, ArrayView<Bound>, ArrayView<float>, ArrayView<int>, ArrayView<float>>(Kernels.Render);

// the four textures, one after another in one buffer: albedo, normal, physical, pulse
var (tw, th, textures) = Textures.Load([.. new[] { "albedo", "normal", "physical", "pulse" }.Select(n => Path.Combine(assets, n + ".dds"))]);
using var texBuffer = accelerator.Allocate1D(textures);

const int ShadowW = 1024, ShadowH = 512;
var count = (int)Math.Round(12.0 * fps);
var raw = Path.Combine(rt, id + ".rgba");
var watch = Stopwatch.StartNew();
using (var output = File.Create(raw))
{
    using var map = accelerator.Allocate1D<float>(ShadowW * ShadowH);
    using var pixels = accelerator.Allocate1D<float>(px * px * 7);
    for (var frame = 0; frame < count; frame++)
    {
        var T = 12.0 + frame / (double)fps;
        var (tris, bounds) = model.Pose(motion, T);
        using var triBuffer = accelerator.Allocate1D(tris);
        using var boundBuffer = accelerator.Allocate1D(bounds);
        var p = look.Params(px, spp, bounds.Length, ShadowW, ShadowH, tw, th, (float)T);
        shadowKernel(new Index2D(ShadowW, ShadowH), p, triBuffer.View, boundBuffer.View, map.View);
        renderKernel(new Index2D(px, px), p, triBuffer.View, boundBuffer.View, map.View, texBuffer.View, pixels.View);
        accelerator.Synchronize();
        var hdr = pixels.GetAsArray1D();
        output.Write(Post.Finish(hdr, px, Post.Breath((float)T), Motes.Draw(look.Motes, T, px, hdr)));
        if (frame % 50 == 0) Console.WriteLine($"frame {frame}/{count}  {watch.Elapsed.TotalSeconds:0.0} s");
    }
}
Console.WriteLine($"{raw}: {count} frames of {px}x{px}, {spp * spp} rays a pixel, {watch.Elapsed.TotalSeconds:0.0} s");
var cols = (int)Math.Ceiling(Math.Sqrt(count));
Run("ffmpeg", ["-y", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "rgba", "-s", $"{px}x{px}", "-r", $"{fps}", "-i", raw,
    "-f", "lavfi", "-i", $"color=c=0x080709:s={px}x{px}:r={fps}", "-filter_complex", "[1][0]overlay=shortest=1",
    "-c:v", "libvpx-vp9", "-b:v", "0", "-crf", "24", "-pix_fmt", "yuv420p", Path.Combine(rt, id + ".webm")]);
Console.WriteLine(Path.Combine(rt, id + ".webm"));

// The four ray-traced loops side by side over the dark, each named under it in its colour in the game's
// bold font (dist/fonts, from render.cs): docs/media/raytraced.webm and raytraced.gif, one 12 s loop.
static void Banner(string repo)
{
    var variants = File.ReadAllLines(Path.Combine(repo, "dist", "variants.tsv")).Select(l => l.Split('\t')).ToArray();
    var arguments = new List<string> { "-y", "-loglevel", "error" };
    var filter = new List<string>();
    var cell = 256; var fps = 25;
    for (var k = 0; k < variants.Length; k++)
    {
        var raw = Path.Combine(repo, "dist", "rt", variants[k][0] + ".rgba");
        var px = (int)Math.Round(Math.Sqrt(new FileInfo(raw).Length / 4.0 / (12 * fps)));
        arguments.AddRange(["-f", "rawvideo", "-pix_fmt", "rgba", "-s", $"{px}x{px}", "-r", $"{fps}", "-i", raw]);
        var name = variants[k][1];
        var colour = variants[k][2].Replace("#", "0x");
        filter.Add($"color=c=0x080709:s={cell}x{cell + 44}:r={fps}[bg{k}];[{k}]scale={cell}:{cell}[d{k}];[bg{k}][d{k}]overlay=0:0:shortest=1," +
            $"drawtext=fontfile=dist/fonts/QuadraatOffcPro-Bold.ttf:text='{name}':fontcolor={colour}:fontsize=30:x=(w-tw)/2:y={cell}+2[c{k}]");
    }
    filter.Add(string.Concat(Enumerable.Range(0, variants.Length).Select(k => $"[c{k}]")) + $"hstack={variants.Length}[out]");
    var media = Path.Combine(repo, "docs", "media");
    var webm = Path.Combine(media, "raytraced.webm");
    var gif = Path.Combine(media, "raytraced.gif");
    Environment.CurrentDirectory = repo;
    Run("ffmpeg", [.. arguments, "-filter_complex", string.Join(";", filter), "-map", "[out]", "-frames:v", $"{12 * fps}",
        "-c:v", "libvpx-vp9", "-b:v", "0", "-crf", "28", "-pix_fmt", "yuv420p", webm]);
    Run("ffmpeg", ["-y", "-loglevel", "error", "-i", webm, "-vf", "fps=20,scale=720:-1:flags=lanczos,split[a][b];[a]palettegen=stats_mode=full[p];[b][p]paletteuse=dither=sierra2_4a", "-loop", "0", gif]);
    foreach (var f in new[] { webm, gif }) Console.WriteLine($"{f}: {new FileInfo(f).Length / 1024} KB");
}

static void Run(string file, string[] arguments)
{
    var start = new ProcessStartInfo(file) { UseShellExecute = false, RedirectStandardError = true };
    foreach (var a in arguments) start.ArgumentList.Add(a);
    using var process = Process.Start(start)!;
    var error = process.StandardError.ReadToEnd();
    process.WaitForExit();
    if (process.ExitCode != 0) throw new InvalidOperationException(file + " failed: " + error);
}

public struct F3
{
    public float X, Y, Z;
    public F3(float x, float y, float z) { X = x; Y = y; Z = z; }
    public static F3 operator +(F3 a, F3 b) => new(a.X + b.X, a.Y + b.Y, a.Z + b.Z);
    public static F3 operator -(F3 a, F3 b) => new(a.X - b.X, a.Y - b.Y, a.Z - b.Z);
    public static F3 operator *(F3 a, float k) => new(a.X * k, a.Y * k, a.Z * k);
    public static F3 Mul(F3 a, F3 b) => new(a.X * b.X, a.Y * b.Y, a.Z * b.Z);
    public static float Dot(F3 a, F3 b) => a.X * b.X + a.Y * b.Y + a.Z * b.Z;
    public static F3 Cross(F3 a, F3 b) => new(a.Y * b.Z - a.Z * b.Y, a.Z * b.X - a.X * b.Z, a.X * b.Y - a.Y * b.X);
    public static F3 Unit(F3 a) => a * (1f / XMath.Sqrt(Dot(a, a) + 1e-20f));
    public static F3 Mix(F3 a, F3 b, float t) => a + (b - a) * t;
    public static F3 From(Vector3 v) => new(v.X, v.Y, v.Z);
}

// A triangle of the posed mesh: corners, normals and tangents per corner, texture coordinates (in X, Y),
// its glow (how far its plate is lifted, 0..1) and whether it is a spike.
public struct Tri { public F3 A, E1, E2, N0, N1, N2, T0, T1, T2, U0, U1, U2; public float Glow; public int Spike; }
public struct Bound { public F3 C; public float R; public int Start, Count; }
public struct Params
{
    public int Px, Spp, Bounds, ShadowW, ShadowH, TexW, TexH;
    public float Distance, CoreRadius, Time, EmitStrength;
    public F3 Light, Core, Hot, Ray, Emit, PlateTint, Crust, SweepColour;
    public int RecolourCrust;
    public float Metal, Polish, Sweep;
}

static class Kernels
{
    public static void Shadow(Index2D i, Params p, ArrayView<Tri> tris, ArrayView<Bound> bounds, ArrayView<float> map)
    {
        var lon = (i.X + 0.5f) / p.ShadowW * 2 * XMath.PI;
        var lat = ((i.Y + 0.5f) / p.ShadowH - 0.5f) * XMath.PI;
        var d = new F3(XMath.Cos(lat) * XMath.Cos(lon), XMath.Sin(lat), XMath.Cos(lat) * XMath.Sin(lon));
        map[i.Y * p.ShadowW + i.X] = Nearest(p, tris, bounds, new F3(0, 0, 0), d, out _, out _, out _);
    }

    // Writes, per pixel, the light (premultiplied by coverage) and the coverage, and apart from it the light
    // that glows (the material's pulse and the core), for the bloom and the rays made after.
    public static void Render(Index2D i, Params p, ArrayView<Tri> tris, ArrayView<Bound> bounds, ArrayView<float> map, ArrayView<int> tex, ArrayView<float> output)
    {
        float r = 0, g = 0, b = 0, a = 0, er = 0, eg = 0, eb = 0;
        for (var sy = 0; sy < p.Spp; sy++)
            for (var sx = 0; sx < p.Spp; sx++)
            {
                var bx = (i.X + (sx + 0.5f) / p.Spp) * 128f / p.Px - 14;
                var by = (i.Y + (sy + 0.5f) / p.Spp) * 128f / p.Px - 14;
                var eye = new F3(0, 0, p.Distance);
                var ray = F3.Unit(new F3(bx - 50, 50 - by, 0) - eye);
                Shade(p, tris, bounds, map, tex, eye, ray, out var cr, out var cg, out var cb, out var ca, out var glow);
                r += cr; g += cg; b += cb; a += ca; er += glow.X; eg += glow.Y; eb += glow.Z;
            }
        var n = (float)(p.Spp * p.Spp);
        var o = (i.Y * p.Px + i.X) * 7;
        output[o] = r / n; output[o + 1] = g / n; output[o + 2] = b / n; output[o + 3] = a / n;
        output[o + 4] = er / n; output[o + 5] = eg / n; output[o + 6] = eb / n;
    }

    // linear light to an 8-bit sRGB-ish value
    static int Byte(float x) => (int)(XMath.Pow(XMath.Clamp(x, 0f, 1f), 1f / 2.2f) * 255f + 0.5f);

    static F3 Sample(Params p, ArrayView<int> tex, int layer, float u, float v)
    {
        u -= XMath.Floor(u); v -= XMath.Floor(v);
        var x = u * p.TexW - 0.5f; var y = v * p.TexH - 0.5f;
        var x0 = (int)XMath.Floor(x); var y0 = (int)XMath.Floor(y);
        var fx = x - x0; var fy = y - y0;
        var c00 = Texel(p, tex, layer, x0, y0); var c10 = Texel(p, tex, layer, x0 + 1, y0);
        var c01 = Texel(p, tex, layer, x0, y0 + 1); var c11 = Texel(p, tex, layer, x0 + 1, y0 + 1);
        return F3.Mix(F3.Mix(c00, c10, fx), F3.Mix(c01, c11, fx), fy);
    }

    static F3 Texel(Params p, ArrayView<int> tex, int layer, int x, int y)
    {
        x = (x % p.TexW + p.TexW) % p.TexW; y = (y % p.TexH + p.TexH) % p.TexH;
        var c = tex[layer * p.TexW * p.TexH + y * p.TexW + x];
        return new F3((c & 255) / 255f, ((c >> 8) & 255) / 255f, ((c >> 16) & 255) / 255f);
    }

    static F3 Linear(F3 c) => new(c.X * c.X, c.Y * c.Y, c.Z * c.Z);

    // The core's heartbeat: its light, the rays it sends out and the material's glow swell and ease
    // together every 3 s (a period that divides the 12 s loop): 0.45 at the lowest, 1 at the peak.
    static float Breath(float t) { var s = XMath.Sin(t * XMath.PI / 3f); return 0.7f + 0.3f * s * s; }

    static void Shade(Params p, ArrayView<Tri> tris, ArrayView<Bound> bounds, ArrayView<float> map, ArrayView<int> tex,
        F3 eye, F3 ray, out float outR, out float outG, out float outB, out float outA, out F3 glowing)
    {
        var t = Nearest(p, tris, bounds, eye, ray, out var hit, out var bu, out var bw);
        glowing = new F3(0, 0, 0);
        var col = new F3(0, 0, 0);
        var alpha = 0f;
        var tc = SphereHit(eye, ray, p.CoreRadius);
        if (tc > 0 && tc < t)
        {
            var h = eye + ray * tc;
            var face = XMath.Abs(F3.Dot(F3.Unit(h), ray));
            col = F3.Mix(p.Core, p.Hot, face * face) * (1.2f + 1.2f * Breath(p.Time));
            glowing = col;
            alpha = 1;
            t = tc;
        }
        else if (hit >= 0)
        {
            var tri = tris[hit];
            var w0 = 1 - bu - bw;
            var pos = eye + ray * t;
            var uv = tri.U0 * w0 + tri.U1 * bu + tri.U2 * bw;
            var nGeo = F3.Unit(tri.N0 * w0 + tri.N1 * bu + tri.N2 * bw);
            var tan = F3.Unit(tri.T0 * w0 + tri.T1 * bu + tri.T2 * bw);
            var back = F3.Dot(nGeo, ray) > 0;
            if (back) nGeo = nGeo * -1;
            var bit = F3.Cross(nGeo, tan);
            var albedo = Linear(Sample(p, tex, 0, uv.X, uv.Y));
            var nm = Sample(p, tex, 1, uv.X, uv.Y) * 2f - new F3(1, 1, 1);
            var phys = Sample(p, tex, 2, uv.X, uv.Y);
            var pulse = Sample(p, tex, 3, uv.X, uv.Y).X;
            var n = back ? nGeo : F3.Unit(tan * nm.X - bit * nm.Y + nGeo * XMath.Max(0.2f, nm.Z));
            var metal = phys.X;
            var rough = XMath.Clamp(phys.Y, 0.08f, 1f);
            var ao = XMath.Clamp(phys.Z, 0.2f, 1f);

            // the variant's colours: the plates' metal tinted, the crust between them recoloured
            var lum = albedo.X * 0.3f + albedo.Y * 0.59f + albedo.Z * 0.11f;
            var sat = XMath.Max(albedo.X, XMath.Max(albedo.Y, albedo.Z)) - XMath.Min(albedo.X, XMath.Min(albedo.Y, albedo.Z));
            var crustness = XMath.Clamp((sat - 0.06f) * 6f, 0f, 1f);
            // a variant may make its plates more metal and more polished than the game's
            metal = XMath.Max(metal, p.Metal * (1 - crustness));
            rough = XMath.Clamp(rough * (1 - (1 - p.Polish) * (1 - crustness)), 0.06f, 1f);
            var plate = F3.Mul(albedo, p.PlateTint);
            var crust = p.RecolourCrust == 1 ? p.Crust * (lum * 2.2f) : albedo;
            albedo = F3.Mix(plate, crust, crustness);

            var view = ray * -1f;
            var diffuse = albedo * ((1 - metal) * XMath.Max(0f, F3.Dot(n, p.Light)));
            var half = F3.Unit(p.Light + view);
            var shin = 2f / (rough * rough * rough * rough + 0.002f);
            var specColour = F3.Mix(new F3(0.04f, 0.04f, 0.04f), albedo, metal);
            var spec = specColour * ((shin + 8) / 25f * XMath.Pow(XMath.Max(0f, F3.Dot(n, half)), shin) * XMath.Max(0f, F3.Dot(n, p.Light)));
            // A dark studio around it, as the metal reflects it: near black, a narrow cool strip light above
            // that draws bright highlights along the plates' rims and bevels, the core's warm light from
            // below. Blackened iron reads dark and polished, never a flat grey.
            var refl = ray - n * (2 * F3.Dot(ray, n));
            var strip = XMath.Clamp((refl.Y - 0.55f) * 6f, 0f, 1f) * XMath.Clamp((0.35f - XMath.Abs(refl.X)) * 4f, 0f, 1f);
            var under = XMath.Clamp(-refl.Y, 0f, 1f);
            var room = new F3(0.012f, 0.011f, 0.013f) + new F3(0.55f, 0.58f, 0.62f) * strip + p.Core * (0.22f * under * under);
            // a tall light passing in front, side to side every 6 s: a glint that runs across the polished plates
            if (p.Sweep > 0)
            {
                var at = XMath.Sin(p.Time * 2 * XMath.PI / 6f) * 1.1f;
                var off = (refl.X - at) / 0.13f;
                room = room + p.SweepColour * (p.Sweep * XMath.Exp(-off * off) * XMath.Clamp(refl.Z * 3f, 0f, 1f));
            }
            var ambient = F3.Mul(albedo, new F3(0.02f, 0.018f, 0.02f) + p.Core * 0.03f) * ((1 - metal) * ao) + F3.Mul(specColour, room) * (metal * ao * (1.25f - rough));
            // the rim: the core's light caught along the silhouette
            var facing = XMath.Max(0f, F3.Dot(n, view));
            var rim = p.Core * (0.18f * XMath.Pow(1 - facing, 6f));
            // the core's light, where it reaches
            var toCore = pos * -1f;
            var dist = XMath.Sqrt(F3.Dot(toCore, toCore));
            var core = XMath.Max(0f, F3.Dot(n, toCore * (1 / dist))) * Lit(p, map, pos) * 7f * Breath(p.Time) / (1 + dist * dist / 1600f);
            // the material's pulse: its mask glowing in the variant's colour, slowly breathing, brighter as the plate lifts
            var breath = Breath(p.Time);
            var emit = p.Emit * (pulse * pulse * pulse * p.EmitStrength * breath * (1 + tri.Glow * 2.5f));
            col = diffuse + spec + ambient + rim + F3.Mul(albedo, p.Core) * core + emit;
            glowing = emit;
            alpha = 1;
        }
        else t = float.MaxValue;

        col = col * alpha;
        SphereSpan(eye, ray, 62, out var t0, out var t1);
        if (t1 > 0)
        {
            var end = XMath.Min(t1, t);
            const int steps = 56;
            var step = (end - t0) / steps;
            var glow = 0f;
            for (var s = 0; s < steps; s++)
            {
                var q = eye + ray * (t0 + (s + 0.5f) * step);
                var d = XMath.Sqrt(F3.Dot(q, q));
                if (d < p.CoreRadius) continue;
                glow += Lit(p, map, q) * step * 0.085f * Breath(p.Time) / (1 + d * d / 600f);
            }
            var dense = XMath.Min(1f, glow * 1.5f);
            var shaft = F3.Mix(p.Core, p.Ray, dense * 0.45f);
            var haze = 1 - XMath.Exp(-glow * 2.2f);
            col = col * (1 - haze * 0.3f) + shaft * haze;
            alpha = alpha + (1 - alpha) * haze;
        }
        outR = col.X; outG = col.Y; outB = col.Z; outA = alpha;
    }

    static float Lit(Params p, ArrayView<float> map, F3 q)
    {
        var d = XMath.Sqrt(F3.Dot(q, q));
        var lat = XMath.Asin(XMath.Clamp(q.Y / d, -1f, 1f));
        var lon = XMath.Atan2(q.Z, q.X);
        if (lon < 0) lon += 2 * XMath.PI;
        var fi = (int)(lon / (2 * XMath.PI) * p.ShadowW);
        var fj = (int)((lat / XMath.PI + 0.5f) * p.ShadowH);
        var sum = 0f;
        for (var di = -2; di <= 2; di++)
            for (var dj = -2; dj <= 2; dj++)
            {
                var ii = (fi + di + p.ShadowW) % p.ShadowW;
                var jj = XMath.Clamp(fj + dj, 0, p.ShadowH - 1);
                sum += map[jj * p.ShadowW + ii] > d - 0.6f ? 1f : 0f;
            }
        return sum / 25f;
    }

    static float Nearest(Params p, ArrayView<Tri> tris, ArrayView<Bound> bounds, F3 o, F3 dir, out int hit, out float hu, out float hw)
    {
        var best = float.MaxValue;
        hit = -1; hu = 0; hw = 0;
        for (var bi = 0; bi < p.Bounds; bi++)
        {
            var bd = bounds[bi];
            var oc = o - bd.C;
            var bq = F3.Dot(oc, dir);
            var cq = F3.Dot(oc, oc) - bd.R * bd.R;
            if (cq > 0 && bq > 0) continue;
            if (bq * bq - cq < 0) continue;
            for (var k = bd.Start; k < bd.Start + bd.Count; k++)
            {
                var t = tris[k];
                var pv = F3.Cross(dir, t.E2);
                var det = F3.Dot(t.E1, pv);
                if (XMath.Abs(det) < 1e-12f) continue;
                var inv = 1 / det;
                var s = o - t.A;
                var u = F3.Dot(s, pv) * inv;
                if (u < 0 || u > 1) continue;
                var qv = F3.Cross(s, t.E1);
                var w = F3.Dot(dir, qv) * inv;
                if (w < 0 || u + w > 1) continue;
                var tt = F3.Dot(t.E2, qv) * inv;
                if (tt > 1e-3f && tt < best) { best = tt; hit = k; hu = u; hw = w; }
            }
        }
        return best;
    }

    static float SphereHit(F3 o, F3 d, float r)
    {
        SphereSpan(o, d, r, out var t0, out var t1);
        return t1 > 0 ? (t0 > 0 ? t0 : t1) : -1;
    }

    static void SphereSpan(F3 o, F3 d, float r, out float t0, out float t1)
    {
        var b = F3.Dot(o, d);
        var c = F3.Dot(o, o) - r * r;
        var disc = b * b - c;
        if (disc < 0) { t0 = -1; t1 = -1; return; }
        var s = XMath.Sqrt(disc);
        t0 = XMath.Max(0f, -b - s);
        t1 = -b + s;
    }
}

// After the trace: what glows is spread into a soft bloom, and drawn out into rays - each glowing point
// streaked outwards, away from the die's centre, so light seems to burst from the cracks and runes,
// longer and brighter as the core's heartbeat swells. Both are added over the traced light; the result
// becomes straight-alpha RGBA bytes.
static class Post
{
    public static float Breath(float t) { var s = MathF.Sin(t * MathF.PI / 3f); return 0.7f + 0.3f * s * s; }

    public static byte[] Finish(float[] hdr, int px, float breath, float[]? extra = null)
    {
        var n = px * px;
        var glow = new float[n * 3];
        for (var i = 0; i < n; i++) { glow[i * 3] = hdr[i * 7 + 4]; glow[i * 3 + 1] = hdr[i * 7 + 5]; glow[i * 3 + 2] = hdr[i * 7 + 6]; }
        if (extra != null) for (var i = 0; i < n * 3; i++) glow[i] += extra[i] * 0.6f;
        var bloom = Blur(glow, px, px * 0.02f);
        var wide = Blur(glow, px, px * 0.06f);
        // the rays: from each pixel, look back towards the centre and gather the glow on the way, fading
        var rays = new float[n * 3];
        var c = px / 2f;
        var reach = 0.55f * (0.75f + 0.5f * breath);
        Parallel.For(0, px, y =>
        {
            for (var x = 0; x < px; x++)
            {
                float r = 0, g = 0, b = 0, w = 0;
                const int samples = 40;
                for (var s = 1; s <= samples; s++)
                {
                    var f = 1 - reach * s / samples;
                    var sx = (int)(c + (x - c) * f);
                    var sy = (int)(c + (y - c) * f);
                    if (sx < 0 || sy < 0 || sx >= px || sy >= px) continue;
                    var decay = MathF.Pow(0.93f, s);
                    var k = (sy * px + sx) * 3;
                    r += glow[k] * decay; g += glow[k + 1] * decay; b += glow[k + 2] * decay; w += decay;
                }
                var o = (y * px + x) * 3;
                rays[o] = r / samples * 2.2f; rays[o + 1] = g / samples * 2.2f; rays[o + 2] = b / samples * 2.2f;
            }
        });
        var bytes = new byte[n * 4];
        for (var i = 0; i < n; i++)
        {
            var a = hdr[i * 7 + 3];
            var r = hdr[i * 7] + (bloom[i * 3] * 0.9f * (1 - hdr[i * 7 + 3] * 0.65f) + wide[i * 3] * 0.5f * (1 - hdr[i * 7 + 3] * 0.8f) + rays[i * 3] * (1 - hdr[i * 7 + 3] * 0.6f)) * breath;
            var g = hdr[i * 7 + 1] + (bloom[i * 3 + 1] * 0.9f * (1 - hdr[i * 7 + 3] * 0.65f) + wide[i * 3 + 1] * 0.5f * (1 - hdr[i * 7 + 3] * 0.8f) + rays[i * 3 + 1] * (1 - hdr[i * 7 + 3] * 0.6f)) * breath;
            var b = hdr[i * 7 + 2] + (bloom[i * 3 + 2] * 0.9f * (1 - hdr[i * 7 + 3] * 0.65f) + wide[i * 3 + 2] * 0.5f * (1 - hdr[i * 7 + 3] * 0.8f) + rays[i * 3 + 2] * (1 - hdr[i * 7 + 3] * 0.6f)) * breath;
            if (extra != null) { r += extra[i * 3]; g += extra[i * 3 + 1]; b += extra[i * 3 + 2]; }
            // light where nothing was drawn covers the background as much as it is bright
            var added = MathF.Max(r - hdr[i * 7], MathF.Max(g - hdr[i * 7 + 1], b - hdr[i * 7 + 2]));
            var alpha = Math.Clamp(a + (1 - a) * Math.Clamp(added * 1.4f, 0, 1), 0, 1);
            var k = alpha > 1e-5f ? 1 / alpha : 0;
            bytes[i * 4] = Byte(r * k); bytes[i * 4 + 1] = Byte(g * k); bytes[i * 4 + 2] = Byte(b * k); bytes[i * 4 + 3] = (byte)(alpha * 255 + 0.5f);
        }
        return bytes;
    }

    static byte Byte(float x) => (byte)(MathF.Pow(Math.Clamp(x, 0, 1), 1 / 2.2f) * 255 + 0.5f);

    // a separable gaussian blur of an RGB image
    static float[] Blur(float[] src, int px, float sigma)
    {
        var radius = (int)MathF.Ceiling(sigma * 3);
        var kernel = Enumerable.Range(-radius, 2 * radius + 1).Select(i => MathF.Exp(-i * i / (2 * sigma * sigma))).ToArray();
        var sum = kernel.Sum();
        for (var i = 0; i < kernel.Length; i++) kernel[i] /= sum;
        var tmp = new float[src.Length];
        var dst = new float[src.Length];
        Parallel.For(0, px, y =>
        {
            for (var x = 0; x < px; x++)
                for (var c = 0; c < 3; c++)
                {
                    var acc = 0f;
                    for (var k = -radius; k <= radius; k++) { var xx = Math.Clamp(x + k, 0, px - 1); acc += src[(y * px + xx) * 3 + c] * kernel[k + radius]; }
                    tmp[(y * px + x) * 3 + c] = acc;
                }
        });
        Parallel.For(0, px, y =>
        {
            for (var x = 0; x < px; x++)
                for (var c = 0; c < 3; c++)
                {
                    var acc = 0f;
                    for (var k = -radius; k <= radius; k++) { var yy = Math.Clamp(y + k, 0, px - 1); acc += tmp[(yy * px + x) * 3 + c] * kernel[k + radius]; }
                    dst[(y * px + x) * 3 + c] = acc;
                }
        });
        return dst;
    }
}

// Sprites from the game's own effect textures (dist/prism/spark.dds, star.dds), drawn as light over
// the traced frame. "arcane": motes of magic circling the die and rising past it, some flashing into
// stars, hidden where the die is in front of them. "glints": stars flashing briefly on the gold. Every
// period divides 12 s, so the loop closes.
static class Motes
{
    static (int W, int[] D) spark, star;

    public static void Load(string assets)
    {
        var s = Textures.Load([Path.Combine(assets, "spark.dds")]); spark = (s.W, s.Data);
        var t = Textures.Load([Path.Combine(assets, "star.dds")]); star = (t.W, t.Data);
    }

    public static float[]? Draw(string kind, double time, int px, float[] hdr)
    {
        if (kind == "") return null;
        var t = (float)(time % 12.0);
        var extra = new float[px * px * 3];
        if (kind == "arcane")
            for (var i = 0; i < 44; i++)
            {
                var rng = new Random(i * 7919 + 17);
                var turns = (rng.Next(2) + 1) * (rng.Next(2) == 0 ? -1 : 1);
                var a0 = rng.NextSingle() * MathF.Tau;
                var radius = 36 + rng.NextSingle() * 22;
                var rises = rng.Next(3) + 1;
                var phase0 = rng.NextSingle();
                var isStar = rng.NextSingle() < 0.3f;
                var size = isStar ? 8 + rng.NextSingle() * 6 : 2.5f + rng.NextSingle() * 3.5f;
                var colour = Mix(new(0.70f, 0.33f, 1.0f), new(0.95f, 0.85f, 1.0f), rng.NextSingle());
                var twinkle = rng.Next(3) + 2;
                var tp = rng.NextSingle();
                var angle = a0 + turns * MathF.Tau * t / 12f;
                var phase = (phase0 + rises * t / 12f) % 1f;
                var r = radius + 3 * MathF.Sin(MathF.Tau * (2 * t / 12f + tp));
                var x = r * MathF.Cos(angle);
                var z = r * MathF.Sin(angle);
                var y = -50 + 100 * phase;
                var fade = MathF.Pow(MathF.Sin(MathF.PI * phase), 1.5f);
                var flash = isStar ? MathF.Pow(MathF.Max(0, MathF.Sin(MathF.Tau * (twinkle * t / 12f + tp))), 6) : 1;
                var bright = (isStar ? 2.4f : 1.3f) * fade * flash;
                if (bright > 0.01f) Sprite(extra, hdr, px, isStar ? star : spark, x, y, z, size, colour * bright);
            }
        else if (kind == "glints")
            for (var i = 0; i < 10; i++)
            {
                var rng = new Random(i * 104729 + 3);
                var u = rng.NextSingle() * MathF.Tau;
                var v = (rng.NextSingle() - 0.5f) * 1.6f;
                var x = 30 * MathF.Cos(v) * MathF.Sin(u);
                var y = 30 * MathF.Sin(v);
                var z = 30 * MathF.Abs(MathF.Cos(v) * MathF.Cos(u)) + 4;
                var every = rng.Next(3) + 2;
                var tp = rng.NextSingle();
                var flash = MathF.Pow(MathF.Max(0, MathF.Sin(MathF.Tau * (every * t / 12f + tp))), 8);
                if (flash > 0.01f) Sprite(extra, hdr, px, star, x, y, z, 8 + rng.NextSingle() * 4, new System.Numerics.Vector3(1f, 0.86f, 0.58f) * (0.9f * flash));
            }
        return extra;
    }

    static System.Numerics.Vector3 Mix(System.Numerics.Vector3 a, System.Numerics.Vector3 b, float k) => a + (b - a) * k;

    // a sprite at a point in the die's space, seen by the same camera as the trace
    static void Sprite(float[] extra, float[] hdr, int px, (int W, int[] D) tex, float x, float y, float z, float size, System.Numerics.Vector3 colour)
    {
        var s = 230f / (230f - z);
        var cx = (50 + x * s + 14) * px / 128f;
        var cy = (50 - y * s + 14) * px / 128f;
        var half = size * s * px / 128f;
        for (var py = (int)(cy - half); py <= (int)(cy + half); py++)
            for (var qx = (int)(cx - half); qx <= (int)(cx + half); qx++)
            {
                if (qx < 0 || py < 0 || qx >= px || py >= px) continue;
                var tu = (int)(((qx + 0.5f - cx) / (2 * half) + 0.5f) * tex.W);
                var tv = (int)(((py + 0.5f - cy) / (2 * half) + 0.5f) * tex.W);
                if (tu < 0 || tv < 0 || tu >= tex.W || tv >= tex.W) continue;
                var value = (tex.D[tv * tex.W + tu] & 255) / 255f;
                value *= value;
                var i = py * px + qx;
                // behind the die, it shows only where the die does not cover it
                var seen = z < 0 ? Math.Clamp(1 - hdr[i * 7 + 3] * 1.3f, 0, 1) : 1;
                extra[i * 3] += colour.X * value * seen; extra[i * 3 + 1] += colour.Y * value * seen; extra[i * 3 + 2] += colour.Z * value * seen;
            }
    }
}

// The variants' colours on the game's material.
sealed record Look(F3 PlateTint, F3 Crust, bool Recolour, F3 Emit, float EmitStrength, F3 Core, F3 Hot, F3 Ray,
    float Metal = 0, float Polish = 1, float Sweep = 0, F3 SweepColour = default, string Motes = "")
{
    static F3 C(string hex) { var h = (Convert.ToInt32(hex[1..3], 16) / 255f, Convert.ToInt32(hex[3..5], 16) / 255f, Convert.ToInt32(hex[5..7], 16) / 255f); return new(h.Item1 * h.Item1, h.Item2 * h.Item2, h.Item3 * h.Item3); }

    public static Look For(string id) => id switch
    {
        // as the game shows it: silver plates, the orange-red crust and its glow
        // violet: motes of magic drifting round it, the game's own spark and star sprites
        "Arcane" => new(new F3(0.85f, 0.82f, 0.98f), C("#8A3CFF"), true, C("#B355FF"), 2.2f, C("#B355FF"), C("#F6EEFF"), C("#E2C8FF"), Motes: "arcane"),
        "Vanilla" => new(new F3(0.78f, 0.55f, 0.34f), C("#AF8768"), true, C("#E0A877"), 1.1f, C("#C8946A"), C("#F2DDC4"), C("#EBCBA8")),
        // gold: the plates polished gold metal, mirroring the dark, a glint running over them, stars twinkling
        "Honour" => new(new F3(1.0f, 0.74f, 0.32f), C("#FFC938"), true, C("#FFD060"), 2.0f, C("#FFC938"), C("#FFFCED"), C("#FFF2B3"),
            Metal: 1, Polish: 0.35f, Sweep: 2.2f, SweepColour: C("#FFF1D0"), Motes: "glints"),
        _ => new(new F3(1, 1, 1), new F3(0, 0, 0), false, C("#FF6A20"), 1.0f, C("#FF7A30"), C("#FFF4E0"), C("#FFE6C8")),
    };

    public Params Params(int px, int spp, int bounds, int shadowW, int shadowH, int tw, int th, float time) => new()
    {
        Px = px, Spp = spp, Bounds = bounds, ShadowW = shadowW, ShadowH = shadowH, TexW = tw, TexH = th,
        Distance = 230, CoreRadius = 14, Time = time, EmitStrength = EmitStrength,
        Light = F3.Unit(new F3(-0.45f, 0.55f, 0.7f)), Core = Core, Hot = Hot, Ray = Ray, Emit = Emit,
        PlateTint = PlateTint, Crust = Crust, RecolourCrust = Recolour ? 1 : 0,
        Metal = Metal, Polish = Polish, Sweep = Sweep, SweepColour = SweepColour,
    };
}

// The plates' rhythm: build.cs's motion for the variant (lift, tilt, calm), and a period and a start for
// each of the twenty plates, every period dividing 12 s so the loop closes.
sealed class Motion
{
    public double Lift, Tilt, Move;
    public bool Calm;
    static readonly double[] Periods = [2.4, 2, 3, 12.0 / 7, 3, 1.5, 2.4, 2, 3, 2.4, 2, 3, 2.4, 1.5, 12.0 / 7, 3, 2, 2.4, 3, 2];
    static readonly double[] CalmPeriods = [4, 3, 6, 4, 6, 3, 4, 6, 3, 4, 3, 6, 4, 3, 6, 4, 3, 6, 4, 6];

    public static Motion Load(string scene)
    {
        using var doc = JsonDocument.Parse(File.ReadAllText(scene));
        var r = doc.RootElement;
        return new Motion { Lift = r.GetProperty("lift").GetDouble(), Tilt = r.GetProperty("tilt").GetDouble(), Move = r.GetProperty("move").GetDouble(), Calm = r.GetProperty("calm").GetBoolean() };
    }

    double Curve(double u)
    {
        static double Smooth(double x) => x * x * (3 - 2 * x);
        return Calm ? Math.Pow(Math.Sin(Math.PI * u / Move), 2)
            : u < 0.2 ? 1 - Math.Pow(1 - u / 0.2, 3)
            : u < 0.4 ? 1 - 0.12 * Smooth((u - 0.2) / 0.2)
            : u < 0.75 ? 0.88 * (1 - Smooth((u - 0.4) / 0.35))
            : u < 0.95 ? 0.07 * Math.Sin(Math.PI * (u - 0.75) / 0.2)
            : 0;
    }

    public double LiftAt(int plate, double T)
    {
        var p = Calm ? CalmPeriods[plate % 20] : Periods[plate % 20];
        var begin = plate * 0.37 % 2.6;
        var tau = ((T - begin) % p + p) % p;
        var k0 = p - Move;
        return tau < k0 ? 0 : Curve(Math.Min(tau - k0, Move));
    }
}

// The game's model: the mesh (LOD 0) with its skin, read from the glb LSLib wrote.
sealed class Model
{
    public Vector3[] Positions = [], Normals = [];
    public Vector4[] Tangents = [];
    public Vector2[] Uvs = [];
    public int[] Indices = [];
    public int[][] VJoints = [];
    public float[][] VWeights = [];
    public string[] Joints = [];
    public Matrix4x4[] Bind = [];          // joint world matrices at rest
    public Matrix4x4[] InverseBind = [];
    // placing the model: its centre, the turn that puts a plate to the camera and a spike up, the scale
    Vector3 centre; Matrix4x4 place; float scale;
    Vector3[] plateCentre = [], plateNormal = [], plateAxis = [];

    public static Model Load(string path)
    {
        var bytes = File.ReadAllBytes(path);
        var jsonLength = BitConverter.ToInt32(bytes, 12);
        using var doc = JsonDocument.Parse(new ReadOnlyMemory<byte>(bytes, 20, jsonLength));
        var root = doc.RootElement;
        var binStart = 20 + jsonLength + 8;
        var accessors = root.GetProperty("accessors");
        var views = root.GetProperty("bufferViews");

        float[] Floats(int accessor, int comps)
        {
            var a = accessors[accessor];
            var view = views[a.GetProperty("bufferView").GetInt32()];
            var count = a.GetProperty("count").GetInt32();
            var type = a.GetProperty("componentType").GetInt32();
            var normalized = a.TryGetProperty("normalized", out var nz) && nz.GetBoolean();
            var size = type switch { 5126 => 4, 5123 => 2, 5121 => 1, 5125 => 4, _ => 4 };
            var stride = view.TryGetProperty("byteStride", out var st) ? st.GetInt32() : size * comps;
            var offset = binStart + (view.TryGetProperty("byteOffset", out var vo) ? vo.GetInt32() : 0) + (a.TryGetProperty("byteOffset", out var ao) ? ao.GetInt32() : 0);
            var result = new float[count * comps];
            for (var i = 0; i < count; i++)
                for (var c = 0; c < comps; c++)
                {
                    var o = offset + i * stride + c * size;
                    result[i * comps + c] = type switch
                    {
                        5126 => BitConverter.ToSingle(bytes, o),
                        5123 => normalized ? BitConverter.ToUInt16(bytes, o) / 65535f : BitConverter.ToUInt16(bytes, o),
                        5121 => normalized ? bytes[o] / 255f : bytes[o],
                        _ => BitConverter.ToUInt32(bytes, o),
                    };
                }
            return result;
        }

        var m = new Model();
        var prim = root.GetProperty("meshes")[0].GetProperty("primitives")[0];
        var attrs = prim.GetProperty("attributes");
        var pos = Floats(attrs.GetProperty("POSITION").GetInt32(), 3);
        var nor = Floats(attrs.GetProperty("NORMAL").GetInt32(), 3);
        var tan = Floats(attrs.GetProperty("TANGENT").GetInt32(), 4);
        var uv = Floats(attrs.GetProperty("TEXCOORD_0").GetInt32(), 2);
        var jo = Floats(attrs.GetProperty("JOINTS_0").GetInt32(), 4);
        var we = Floats(attrs.GetProperty("WEIGHTS_0").GetInt32(), 4);
        var n = pos.Length / 3;
        m.Positions = [.. Enumerable.Range(0, n).Select(i => new Vector3(pos[i * 3], pos[i * 3 + 1], pos[i * 3 + 2]))];
        m.Normals = [.. Enumerable.Range(0, n).Select(i => new Vector3(nor[i * 3], nor[i * 3 + 1], nor[i * 3 + 2]))];
        m.Tangents = [.. Enumerable.Range(0, n).Select(i => new Vector4(tan[i * 4], tan[i * 4 + 1], tan[i * 4 + 2], tan[i * 4 + 3]))];
        m.Uvs = [.. Enumerable.Range(0, n).Select(i => new Vector2(uv[i * 2], uv[i * 2 + 1]))];
        m.VJoints = [.. Enumerable.Range(0, n).Select(i => new[] { (int)jo[i * 4], (int)jo[i * 4 + 1], (int)jo[i * 4 + 2], (int)jo[i * 4 + 3] })];
        m.VWeights = [.. Enumerable.Range(0, n).Select(i => new[] { we[i * 4], we[i * 4 + 1], we[i * 4 + 2], we[i * 4 + 3] })];
        m.Indices = [.. Floats(prim.GetProperty("indices").GetInt32(), 1).Select(f => (int)f)];

        // the skeleton: every node's world matrix, then the skin's joints
        var nodes = root.GetProperty("nodes");
        var parent = new int[nodes.GetArrayLength()];
        Array.Fill(parent, -1);
        for (var i = 0; i < parent.Length; i++)
            if (nodes[i].TryGetProperty("children", out var ch)) foreach (var c in ch.EnumerateArray()) parent[c.GetInt32()] = i;
        Matrix4x4 Local(JsonElement node)
        {
            if (node.TryGetProperty("matrix", out var mx)) { var f = mx.EnumerateArray().Select(x => x.GetSingle()).ToArray(); return new Matrix4x4(f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], f[8], f[9], f[10], f[11], f[12], f[13], f[14], f[15]); }
            var s = node.TryGetProperty("scale", out var sc) ? new Vector3(sc[0].GetSingle(), sc[1].GetSingle(), sc[2].GetSingle()) : Vector3.One;
            var r = node.TryGetProperty("rotation", out var ro) ? new Quaternion(ro[0].GetSingle(), ro[1].GetSingle(), ro[2].GetSingle(), ro[3].GetSingle()) : Quaternion.Identity;
            var t = node.TryGetProperty("translation", out var tr) ? new Vector3(tr[0].GetSingle(), tr[1].GetSingle(), tr[2].GetSingle()) : Vector3.Zero;
            return Matrix4x4.CreateScale(s) * Matrix4x4.CreateFromQuaternion(r) * Matrix4x4.CreateTranslation(t);
        }
        Matrix4x4 World(int i) => parent[i] < 0 ? Local(nodes[i]) : Local(nodes[i]) * World(parent[i]);
        var skin = root.GetProperty("skins")[0];
        var joints = skin.GetProperty("joints").EnumerateArray().Select(j => j.GetInt32()).ToArray();
        m.Joints = [.. joints.Select(j => nodes[j].GetProperty("name").GetString()!)];
        m.Bind = [.. joints.Select(World)];
        var ibm = Floats(skin.GetProperty("inverseBindMatrices").GetInt32(), 16);
        m.InverseBind = [.. Enumerable.Range(0, joints.Length).Select(j => new Matrix4x4(ibm[j * 16], ibm[j * 16 + 1], ibm[j * 16 + 2], ibm[j * 16 + 3], ibm[j * 16 + 4], ibm[j * 16 + 5], ibm[j * 16 + 6], ibm[j * 16 + 7], ibm[j * 16 + 8], ibm[j * 16 + 9], ibm[j * 16 + 10], ibm[j * 16 + 11], ibm[j * 16 + 12], ibm[j * 16 + 13], ibm[j * 16 + 14], ibm[j * 16 + 15]))];
        m.Prepare();
        return m;
    }

    int Main(int v) { var w = VWeights[v]; var k = 0; for (var i = 1; i < 4; i++) if (w[i] > w[k]) k = i; return VJoints[v][k]; }

    void Prepare()
    {
        centre = Positions.Aggregate(Vector3.Zero, (a, b) => a + b) / Positions.Length;
        // each plate's centre and outward normal, from the vertices its bone carries most
        var plates = Enumerable.Range(0, Joints.Length).Where(j => Joints[j].StartsWith("Box_Face")).ToArray();
        plateCentre = new Vector3[Joints.Length]; plateNormal = new Vector3[Joints.Length]; plateAxis = new Vector3[Joints.Length];
        foreach (var j in plates)
        {
            var vs = Enumerable.Range(0, Positions.Length).Where(v => Main(v) == j).ToArray();
            var c = vs.Aggregate(Vector3.Zero, (a, v) => a + Positions[v]) / vs.Length;
            plateCentre[j] = c;
            plateNormal[j] = Vector3.Normalize(c - centre);
            var any = Vector3.Normalize(Vector3.Cross(plateNormal[j], Math.Abs(plateNormal[j].Y) < 0.9f ? Vector3.UnitY : Vector3.UnitX));
            var spin = Matrix4x4.CreateFromAxisAngle(plateNormal[j], (float)(j * 2.399));
            plateAxis[j] = Vector3.TransformNormal(any, spin);
        }
        // a plate to the camera (+z), then a spike straight up
        var front = plateNormal[plates[0]];
        var axis = Vector3.Cross(front, Vector3.UnitZ);
        var turn = axis.Length() < 1e-6f ? Matrix4x4.Identity : Matrix4x4.CreateFromAxisAngle(Vector3.Normalize(axis), MathF.Acos(Math.Clamp(Vector3.Dot(front, Vector3.UnitZ), -1, 1)));
        var spikes = Enumerable.Range(0, Joints.Length).Where(j => Joints[j].StartsWith("Spike")).Select(j =>
        {
            var vs = Enumerable.Range(0, Positions.Length).Where(v => Main(v) == j).ToArray();
            return Vector3.TransformNormal(vs.Aggregate(Vector3.Zero, (a, v) => a + Positions[v]) / vs.Length - centre, turn);
        }).ToArray();
        var rim = spikes.OrderByDescending(s => s.X * s.X + s.Y * s.Y).ThenByDescending(s => s.Z).First();
        place = turn * Matrix4x4.CreateRotationZ(MathF.PI / 2 - MathF.Atan2(rim.Y, rim.X));
        // The spikes, shortened: each squashed along its own line out from the centre towards its base
        // (where it leaves the die), its tip's shape kept.
        spikeSquash = new Matrix4x4[Joints.Length];
        foreach (var j in Enumerable.Range(0, Joints.Length).Where(j => Joints[j].StartsWith("Spike")))
        {
            var vs = Enumerable.Range(0, Positions.Length).Where(v => Main(v) == j).ToArray();
            var dir = Vector3.Normalize(vs.Aggregate(Vector3.Zero, (a, v) => a + Positions[v]) / vs.Length - centre);
            var baseAt = centre + dir * vs.Min(v => Vector3.Dot(Positions[v] - centre, dir));
            var k = 1 - SpikeLength;
            var squash = new Matrix4x4(
                1 - k * dir.X * dir.X, -k * dir.X * dir.Y, -k * dir.X * dir.Z, 0,
                -k * dir.Y * dir.X, 1 - k * dir.Y * dir.Y, -k * dir.Y * dir.Z, 0,
                -k * dir.Z * dir.X, -k * dir.Z * dir.Y, 1 - k * dir.Z * dir.Z, 0,
                0, 0, 0, 1);
            spikeSquash[j] = Matrix4x4.CreateTranslation(-baseAt) * squash * Matrix4x4.CreateTranslation(baseAt);
        }
        // the whole model, spikes and all, within 58 units of the box's centre
        var reach = Enumerable.Range(0, Positions.Length).Max(v =>
        {
            var p = Joints[Main(v)].StartsWith("Spike") ? Vector3.Transform(Positions[v], spikeSquash[Main(v)]) : Positions[v];
            var q = Vector3.TransformNormal(p - centre, place);
            return MathF.Sqrt(q.X * q.X + q.Y * q.Y);
        });
        scale = 58f / reach;
    }

    const float SpikeLength = 0.5f;   // of the game's own
    Matrix4x4[] spikeSquash = [];

    // The mesh posed at time T as triangles, plates lifted by their bones; bounds per plate and for the rest.
    public (Tri[] Tris, Bound[] Bounds) Pose(Motion motion, double T)
    {
        var skinM = new Matrix4x4[Joints.Length];
        var glow = new float[Joints.Length];
        for (var j = 0; j < Joints.Length; j++)
        {
            var d = Matrix4x4.Identity;
            if (Joints[j].StartsWith("Box_Face"))
            {
                var plate = int.Parse(Joints[j][9..11], CultureInfo.InvariantCulture) - 1;
                var l = motion.LiftAt(plate, T);
                glow[j] = (float)l;
                // lift and tip about the plate's own centre, in model units (scaled back from the box)
                var lift = (float)(l * motion.Lift * 0.45 / scale);
                var tilt = (float)(l * motion.Tilt * 0.55 * Math.PI / 180);
                d = Matrix4x4.CreateTranslation(-plateCentre[j]) * Matrix4x4.CreateFromAxisAngle(plateAxis[j], tilt) * Matrix4x4.CreateTranslation(plateCentre[j]) * Matrix4x4.CreateTranslation(plateNormal[j] * lift);
            }
            else if (Joints[j].StartsWith("Spike")) d = spikeSquash[j];
            skinM[j] = InverseBind[j] * Bind[j] * d;
        }
        var final = Matrix4x4.CreateTranslation(-centre) * place * Matrix4x4.CreateScale(scale);
        var n = Positions.Length;
        var P = new Vector3[n]; var N = new Vector3[n]; var Tg = new Vector3[n]; var G = new float[n];
        for (var v = 0; v < n; v++)
        {
            var mm = new Matrix4x4();
            var wsum = 0f;
            for (var k = 0; k < 4; k++) { var w = VWeights[v][k]; if (w <= 0) continue; mm += skinM[VJoints[v][k]] * w; wsum += w; G[v] += glow[VJoints[v][k]] * w; }
            if (wsum <= 0) mm = Matrix4x4.Identity;
            mm *= final;
            P[v] = Vector3.Transform(Positions[v], mm);
            N[v] = Vector3.Normalize(Vector3.TransformNormal(Normals[v], mm));
            Tg[v] = Vector3.Normalize(Vector3.TransformNormal(new Vector3(Tangents[v].X, Tangents[v].Y, Tangents[v].Z), mm));
        }
        // triangles grouped by the bone that carries their first corner, each group with its bound
        var groups = Enumerable.Range(0, Indices.Length / 3).GroupBy(t => Main(Indices[t * 3])).ToList();
        var tris = new List<Tri>();
        var bounds = new List<Bound>();
        foreach (var g in groups)
        {
            var start = tris.Count;
            var spike = Joints[g.Key].StartsWith("Spike") ? 1 : 0;
            foreach (var t in g)
            {
                var (a, b, c) = (Indices[t * 3], Indices[t * 3 + 1], Indices[t * 3 + 2]);
                tris.Add(new Tri
                {
                    A = F3.From(P[a]), E1 = F3.From(P[b] - P[a]), E2 = F3.From(P[c] - P[a]),
                    N0 = F3.From(N[a]), N1 = F3.From(N[b]), N2 = F3.From(N[c]),
                    T0 = F3.From(Tg[a]), T1 = F3.From(Tg[b]), T2 = F3.From(Tg[c]),
                    U0 = new F3(Uvs[a].X, Uvs[a].Y, 0), U1 = new F3(Uvs[b].X, Uvs[b].Y, 0), U2 = new F3(Uvs[c].X, Uvs[c].Y, 0),
                    Glow = (G[a] + G[b] + G[c]) / 3, Spike = spike,
                });
            }
            var pts = g.SelectMany(t => new[] { P[Indices[t * 3]], P[Indices[t * 3 + 1]], P[Indices[t * 3 + 2]] }).ToArray();
            var bc = pts.Aggregate(Vector3.Zero, (x, y) => x + y) / pts.Length;
            bounds.Add(new Bound { C = F3.From(bc), R = pts.Max(q => (q - bc).Length()) + 0.05f, Start = start, Count = tris.Count - start });
        }
        return (tris.ToArray(), bounds.ToArray());
    }
}

// Uncompressed RGBA DDS files (as texconv writes them), packed into one array of ints.
static class Textures
{
    public static (int W, int H, int[] Data) Load(string[] files)
    {
        int w = 0, h = 0;
        var all = new List<int>();
        foreach (var f in files)
        {
            var b = File.ReadAllBytes(f);
            h = BitConverter.ToInt32(b, 12); w = BitConverter.ToInt32(b, 16);
            var fourcc = System.Text.Encoding.ASCII.GetString(b, 84, 4);
            var offset = 128 + (fourcc == "DX10" ? 20 : 0);
            var ints = new int[w * h];
            Buffer.BlockCopy(b, offset, ints, 0, w * h * 4);
            all.AddRange(ints);
        }
        return (w, h, all.ToArray());
    }
}
