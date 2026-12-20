// The die ray-traced on the GPU (ILGPU, CUDA through the NVIDIA driver; falls back to the CPU),
// for the pre-rendered variant of the mod.
//
//   dotnet run build.cs -- scene                       the variants' scenes into dist/rt/
//   dotnet run tools/raytrace.cs -- <Variant> [px] [fps] [spp]
//       -> dist/rt/<Variant>.rgba (raw RGBA frames, straight alpha), <Variant>.webm (a preview over the
//          loading screen's black) and <Variant>-sheet.png (every frame, tiled)
//
// The scene is build.cs's die: a regular icosahedron in perspective, each face posed as its own rhythm
// lifts and tips it. Here every face is a solid plate: a smooth bowl on top (its edges bowing in, its
// centre sunk, with normals from the bowl's own shape, so the light runs across it without a crease),
// the same bowl underneath, and walls along its bowed edges. The runes are grooves cut into the bowl -
// a ray that reaches one goes on down into it, by the groove's own shape - with a flat floor that
// glows in the rune's colour and lights the groove's walls, brightest near the floor. A spike stands on
// every vertex; the ten faces turned away close the die behind. The core is a sphere of light at the
// centre and a point light with true shadows (a map, per frame, of how far its light reaches in every
// direction); its light scattered in the air leaves through the gaps as rays. The key light comes from
// the top left front.
#:package ILGPU@1.5.3
#:package ILGPU.Algorithms@1.5.3
#:property PublishAot=false
#:property AllowUnsafeBlocks=true

using System.Diagnostics;
using System.Globalization;
using System.Text.Json;
using ILGPU;
using ILGPU.Runtime;
using ILGPU.Algorithms;

var repo = Path.GetFullPath(Path.Combine(AppContext.GetData("EntryPointFileDirectoryPath") as string ?? ".", ".."));
var id = args.Length > 0 ? args[0] : "AstralPrism";
var px = args.Length > 1 ? int.Parse(args[1], CultureInfo.InvariantCulture) : 256;
var fps = args.Length > 2 ? int.Parse(args[2], CultureInfo.InvariantCulture) : 25;
var spp = args.Length > 3 ? int.Parse(args[3], CultureInfo.InvariantCulture) : 4;   // spp x spp rays a pixel
var dir = Path.Combine(repo, "dist", "rt");
var scene = Scene.Load(Path.Combine(dir, id + ".scene.json"));

using var context = Context.Create(b => b.Default().EnableAlgorithms().Math(MathMode.Fast32BitOnly));
var device = context.GetPreferredDevice(preferCPU: false);
using var accelerator = device.CreateAccelerator(context);
Console.WriteLine($"{accelerator.Name} ({accelerator.AcceleratorType})");
var shadowKernel = accelerator.LoadAutoGroupedStreamKernel<Index2D, Params, ArrayView<Tri>, ArrayView<Bound>, ArrayView<float>>(Kernels.Shadow);
var renderKernel = accelerator.LoadAutoGroupedStreamKernel<Index2D, Params, ArrayView<Tri>, ArrayView<Bound>, ArrayView<FaceGpu>, ArrayView<Seg>, ArrayView<float>, ArrayView<int>>(Kernels.Render);

const int ShadowW = 1024, ShadowH = 512;
var count = (int)Math.Round(scene.Cycle * fps);
var raw = Path.Combine(dir, id + ".rgba");
var watch = Stopwatch.StartNew();
using (var output = File.Create(raw))
{
    using var map = accelerator.Allocate1D<float>(ShadowW * ShadowH);
    using var pixels = accelerator.Allocate1D<int>(px * px);
    var segs = scene.Faces.SelectMany(f => f.Runes).ToArray();
    using var segBuffer = accelerator.Allocate1D(segs.Length == 0 ? [new Seg()] : segs);
    var bytes = new byte[px * px * 4];
    for (var frame = 0; frame < count; frame++)
    {
        var T = scene.Cycle + frame / (double)fps;   // the steady loop, past every face's first start
        var (tris, bounds, faces) = scene.Pose(T);
        using var triBuffer = accelerator.Allocate1D(tris);
        using var boundBuffer = accelerator.Allocate1D(bounds);
        using var faceBuffer = accelerator.Allocate1D(faces);
        var p = scene.Params(px, spp, bounds.Length, ShadowW, ShadowH);
        shadowKernel(new Index2D(ShadowW, ShadowH), p, triBuffer.View, boundBuffer.View, map.View);
        renderKernel(new Index2D(px, px), p, triBuffer.View, boundBuffer.View, faceBuffer.View, segBuffer.View, map.View, pixels.View);
        accelerator.Synchronize();
        var data = pixels.GetAsArray1D();
        Buffer.BlockCopy(data, 0, bytes, 0, bytes.Length);
        output.Write(bytes);
        if (frame % 50 == 0) Console.WriteLine($"frame {frame}/{count}  {watch.Elapsed.TotalSeconds:0.0} s");
    }
}
Console.WriteLine($"{raw}: {count} frames of {px}x{px}, {spp * spp} rays a pixel, {watch.Elapsed.TotalSeconds:0.0} s");

// A preview over the loading screen's black, and every frame tiled into one sheet.
var cols = (int)Math.Ceiling(Math.Sqrt(count));
Run("ffmpeg", ["-y", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "rgba", "-s", $"{px}x{px}", "-r", $"{fps}", "-i", raw,
    "-f", "lavfi", "-i", $"color=c=0x080709:s={px}x{px}:r={fps}", "-filter_complex", "[1][0]overlay=shortest=1",
    "-c:v", "libvpx-vp9", "-b:v", "0", "-crf", "24", "-pix_fmt", "yuv420p", Path.Combine(dir, id + ".webm")]);
Run("ffmpeg", ["-y", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "rgba", "-s", $"{px}x{px}", "-i", raw,
    "-vf", $"tile={cols}x{(count + cols - 1) / cols}", "-frames:v", "1", "-update", "1", Path.Combine(dir, id + "-sheet.png")]);
Console.WriteLine(Path.Combine(dir, id + ".webm"));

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
    public static float Dot(F3 a, F3 b) => a.X * b.X + a.Y * b.Y + a.Z * b.Z;
    public static F3 Cross(F3 a, F3 b) => new(a.Y * b.Z - a.Z * b.Y, a.Z * b.X - a.X * b.Z, a.X * b.Y - a.Y * b.X);
    public static F3 Unit(F3 a) => a * (1f / XMath.Sqrt(Dot(a, a)));
    public static F3 Mix(F3 a, F3 b, float t) => a + (b - a) * t;
}

// Parts: 0 top, 1 underside, 2 wall, 3 spike, 4 back of the die.
public struct Tri { public F3 A, E1, E2, N0, N1, N2; public int Part, Face; }
public struct Bound { public F3 C; public float R; public int Start, Count; }
// A face, posed: its plane's centre, normal and frame, its corners in that frame, its rune's segments.
public struct FaceGpu { public F3 C, N, Right, Up; public F3 K0, K1, K2; public int SegStart, SegCount; }
public struct Seg { public float U1, V1, U2, V2; }
public struct Params
{
    public int Px, Spp, Bounds, ShadowW, ShadowH, RuneGlows;
    public float Distance, Bowl, GrooveDepth, GrooveWidth, CoreRadius;
    public F3 Light, Base, Core, Hot, Ray, Rune, Spike;
}

static class Kernels
{
    // How far the core's light reaches from the centre, in every direction (longitude x latitude).
    public static void Shadow(Index2D i, Params p, ArrayView<Tri> tris, ArrayView<Bound> bounds, ArrayView<float> map)
    {
        var lon = (i.X + 0.5f) / p.ShadowW * 2 * MathF.PI;
        var lat = ((i.Y + 0.5f) / p.ShadowH - 0.5f) * MathF.PI;
        var d = new F3(XMath.Cos(lat) * XMath.Cos(lon), XMath.Sin(lat), XMath.Cos(lat) * XMath.Sin(lon));
        map[i.Y * p.ShadowW + i.X] = Nearest(p, tris, bounds, new F3(0, 0, 0), d, out _, out _, out _);
    }

    public static void Render(Index2D i, Params p, ArrayView<Tri> tris, ArrayView<Bound> bounds, ArrayView<FaceGpu> faces, ArrayView<Seg> segs, ArrayView<float> map, ArrayView<int> output)
    {
        float r = 0, g = 0, b = 0, a = 0;
        for (var sy = 0; sy < p.Spp; sy++)
            for (var sx = 0; sx < p.Spp; sx++)
            {
                // The 128-unit box over Px pixels; the die's own 100 units sit 14 in.
                var bx = (i.X + (sx + 0.5f) / p.Spp) * 128f / p.Px - 14;
                var by = (i.Y + (sy + 0.5f) / p.Spp) * 128f / p.Px - 14;
                var eye = new F3(0, 0, p.Distance);
                var ray = F3.Unit(new F3(bx - 50, 50 - by, 0) - eye);
                Shade(p, tris, bounds, faces, segs, map, eye, ray, out var cr, out var cg, out var cb, out var ca);
                r += cr; g += cg; b += cb; a += ca;
            }
        var n = p.Spp * p.Spp;
        var alpha = a / n;
        var k = alpha > 1e-5f ? 1f / (n * alpha) : 0;   // straight alpha: colour divided back by coverage
        output[i.Y * p.Px + i.X] = Byte(r * k) | (Byte(g * k) << 8) | (Byte(b * k) << 16) | (Byte(alpha) << 24);
    }

    static int Byte(float x) => (int)(XMath.Clamp(x, 0f, 1f) * 255f + 0.5f);

    static void Shade(Params p, ArrayView<Tri> tris, ArrayView<Bound> bounds, ArrayView<FaceGpu> faces, ArrayView<Seg> segs, ArrayView<float> map,
        F3 eye, F3 ray, out float outR, out float outG, out float outB, out float outA)
    {
        var t = Nearest(p, tris, bounds, eye, ray, out var hitIndex, out var bu, out var bw);
        var col = new F3(0, 0, 0);
        var alpha = 0f;
        var tc = SphereHit(eye, ray, p.CoreRadius);
        if (tc > 0 && tc < t)
        {
            // the core: a sphere of light, hottest where it is seen face on
            var h = eye + ray * tc;
            var face = XMath.Abs(F3.Dot(F3.Unit(h), ray));
            col = F3.Mix(p.Core, p.Hot, face * face);
            alpha = 1;
            t = tc;
        }
        else if (hitIndex >= 0)
        {
            var tri = tris[hitIndex];
            var pos = eye + ray * t;
            var n = F3.Unit(tri.N0 * (1 - bu - bw) + tri.N1 * bu + tri.N2 * bw);
            if (F3.Dot(n, ray) > 0) n = n * -1;
            var albedo = p.Base;
            var emit = new F3(0, 0, 0);
            if (tri.Part == 0)
            {
                // a rune: the ray goes on down into the groove, by the groove's own shape
                var f = faces[tri.Face];
                var depth = Groove(f, segs, p, pos, out var _);
                if (depth > 0.001f || NearRune(f, segs, p, pos))
                {
                    var q = pos;
                    var reached = false;
                    for (var s = 0; s < 48 && !reached; s++)
                    {
                        q = pos + ray * (s * 0.06f);
                        var below = -F3.Dot(q - f.C, f.N);
                        if (below >= BowlDepth(f, p, q) + Groove(f, segs, p, q, out _)) reached = true;
                    }
                    if (reached)
                    {
                        pos = q;
                        var floor = Groove(f, segs, p, pos, out _) / p.GrooveDepth;
                        // the groove's normal, from its surface's slope in the face's frame
                        const float e = 0.05f;
                        var hu = (Height(f, segs, p, pos + f.Right * e) - Height(f, segs, p, pos - f.Right * e)) / (2 * e);
                        var hv = (Height(f, segs, p, pos + f.Up * e) - Height(f, segs, p, pos - f.Up * e)) / (2 * e);
                        var su = f.Right - f.N * hu;
                        var sv = f.Up - f.N * hv;
                        n = F3.Unit(F3.Cross(su, sv));
                        if (F3.Dot(n, f.N) < 0) n = n * -1;
                        albedo = F3.Mix(p.Base * 0.55f, p.Rune * 0.6f, floor * floor);
                        // the floor glows; its light falls on the groove's walls, more the deeper they go
                        var glow = p.RuneGlows == 1 ? 1.6f : 0.35f;
                        emit = p.Rune * (glow * XMath.Pow(floor, 2.2f));
                    }
                }
            }
            else if (tri.Part == 2) albedo = p.Base * 0.85f;
            else if (tri.Part == 3) { albedo = p.Spike; emit = p.Spike * 0.35f; }
            // the key light (diffuse and a polished highlight), a little sky
            var key = XMath.Max(0f, F3.Dot(n, p.Light)) * 0.95f + 0.15f;
            var half = F3.Unit(p.Light - ray);
            var spec = XMath.Pow(XMath.Max(0f, F3.Dot(n, half)), 48f) * 0.4f;
            // the core's light, where it reaches
            var toCore = pos * -1f;
            var dist = XMath.Sqrt(F3.Dot(toCore, toCore));
            var core = XMath.Max(0f, F3.Dot(n, toCore * (1 / dist))) * Lit(p, map, pos) * 4f / (1 + dist * dist / 1600f);
            col = new F3(albedo.X * (key + core * p.Core.X), albedo.Y * (key + core * p.Core.Y), albedo.Z * (key + core * p.Core.Z)) + emit + new F3(spec, spec, spec);
            alpha = 1;
        }
        else t = float.MaxValue;

        // the air: march the ray through a sphere of 62 around the centre, gathering the core's light
        // wherever the core sees the point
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
                glow += Lit(p, map, q) * step * 0.022f / (1 + d * d / 700f);
            }
            var dense = XMath.Min(1f, glow * 1.5f);
            var shaft = F3.Mix(p.Core, p.Ray, dense * 0.45f);
            var haze = 1 - XMath.Exp(-glow * 2.2f);
            col = col * (1 - haze * 0.3f) + shaft * haze;
            alpha = alpha + (1 - alpha) * haze;
        }
        outR = col.X; outG = col.Y; outB = col.Z; outA = alpha;
    }

    // The bowl's depth below the face's plane at the point's place in the face: smooth, 0 at the edges.
    static float BowlDepth(FaceGpu f, Params p, F3 q)
    {
        var d = q - f.C;
        var (u, v) = (F3.Dot(d, f.Right), F3.Dot(d, f.Up));
        // barycentric in the face's frame
        var (x1, y1, x2, y2, x3, y3) = (f.K0.X, f.K0.Y, f.K1.X, f.K1.Y, f.K2.X, f.K2.Y);
        var det = (y2 - y3) * (x1 - x3) + (x3 - x2) * (y1 - y3);
        var b0 = ((y2 - y3) * (u - x3) + (x3 - x2) * (v - y3)) / det;
        var b1 = ((y3 - y1) * (u - x3) + (x1 - x3) * (v - y3)) / det;
        var b2 = 1 - b0 - b1;
        return p.Bowl * 27 * XMath.Max(0f, b0) * XMath.Max(0f, b1) * XMath.Max(0f, b2);
    }

    // The groove's depth at the point: full on the rune's floor, rising along its walls to 0.
    static float Groove(FaceGpu f, ArrayView<Seg> segs, Params p, F3 q, out float distance)
    {
        var d = q - f.C;
        var (u, v) = (F3.Dot(d, f.Right), F3.Dot(d, f.Up));
        distance = 99f;
        for (var k = 0; k < f.SegCount; k++)
        {
            var s = segs[f.SegStart + k];
            var (dx, dy) = (s.U2 - s.U1, s.V2 - s.V1);
            var tt = XMath.Clamp(((u - s.U1) * dx + (v - s.V1) * dy) / (dx * dx + dy * dy + 1e-9f), 0f, 1f);
            var (ex, ey) = (s.U1 + tt * dx - u, s.V1 + tt * dy - v);
            distance = XMath.Min(distance, XMath.Sqrt(ex * ex + ey * ey));
        }
        var w = p.GrooveWidth;
        var x = XMath.Clamp((distance - 0.45f * w) / (0.55f * w), 0f, 1f);
        return p.GrooveDepth * (1 - x * x * (3 - 2 * x));
    }

    static bool NearRune(FaceGpu f, ArrayView<Seg> segs, Params p, F3 q)
    {
        Groove(f, segs, p, q, out var distance);
        return distance < p.GrooveWidth * 1.6f;
    }

    static float Height(FaceGpu f, ArrayView<Seg> segs, Params p, F3 q) => BowlDepth(f, p, q) + Groove(f, segs, p, q, out _);

    // 1 where the core sees the point, from the map, softened over neighbouring directions.
    static float Lit(Params p, ArrayView<float> map, F3 q)
    {
        var d = XMath.Sqrt(F3.Dot(q, q));
        var lat = XMath.Asin(XMath.Clamp(q.Y / d, -1f, 1f));
        var lon = XMath.Atan2(q.Z, q.X);
        if (lon < 0) lon += 2 * MathF.PI;
        var fi = (int)(lon / (2 * MathF.PI) * p.ShadowW);
        var fj = (int)((lat / MathF.PI + 0.5f) * p.ShadowH);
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
                if (XMath.Abs(det) < 1e-9f) continue;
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

// The scene from build.cs, and the die posed at a moment: triangles, their bounds, the faces' frames.
sealed class Scene
{
    public double Cycle, Move, Lift, Tilt, Distance, Thickness, Bowl, Bow;
    public bool Calm, RuneGlows;
    public F3 Light, Base, Core, Hot, Ray, Rune, Spike;
    public List<FaceDef> Faces = [];
    public List<(D3[] Corners, D3 Normal)> Hidden = [];

    public sealed class FaceDef
    {
        public string Name = "";
        public D3[] Corners = [];
        public D3 Normal, Axis, Centre, Right, Up;
        public double Period, CalmPeriod, Begin;
        public Seg[] Runes = [];
    }

    public record struct D3(double X, double Y, double Z)
    {
        public static D3 operator +(D3 a, D3 b) => new(a.X + b.X, a.Y + b.Y, a.Z + b.Z);
        public static D3 operator -(D3 a, D3 b) => new(a.X - b.X, a.Y - b.Y, a.Z - b.Z);
        public static D3 operator *(D3 a, double k) => new(a.X * k, a.Y * k, a.Z * k);
        public double Dot(D3 b) => X * b.X + Y * b.Y + Z * b.Z;
        public D3 Cross(D3 b) => new(Y * b.Z - Z * b.Y, Z * b.X - X * b.Z, X * b.Y - Y * b.X);
        public double Length => Math.Sqrt(Dot(this));
        public D3 Unit => this * (1 / Length);
        public F3 F => new((float)X, (float)Y, (float)Z);
        // turned by `degrees` about the unit axis k (Rodrigues)
        public D3 Turn(D3 k, double degrees)
        {
            var t = degrees * Math.PI / 180;
            var (c, s) = (Math.Cos(t), Math.Sin(t));
            return this * c + k.Cross(this) * s + k * (k.Dot(this) * (1 - c));
        }
    }

    public static Scene Load(string file)
    {
        using var doc = JsonDocument.Parse(File.ReadAllText(file));
        var r = doc.RootElement;
        static D3 V(JsonElement e) => new(e[0].GetDouble(), e[1].GetDouble(), e[2].GetDouble());
        static F3 C(string hex) => new(Convert.ToInt32(hex[1..3], 16) / 255f, Convert.ToInt32(hex[3..5], 16) / 255f, Convert.ToInt32(hex[5..7], 16) / 255f);
        var c = r.GetProperty("colours");
        var s = new Scene
        {
            Cycle = r.GetProperty("cycle").GetDouble(), Move = r.GetProperty("move").GetDouble(), Calm = r.GetProperty("calm").GetBoolean(),
            Lift = r.GetProperty("lift").GetDouble(), Tilt = r.GetProperty("tilt").GetDouble(), Distance = r.GetProperty("distance").GetDouble(),
            Thickness = r.GetProperty("thickness").GetDouble(), Bowl = r.GetProperty("bowl").GetDouble(), Bow = r.GetProperty("bow").GetDouble(),
            Light = V(r.GetProperty("light")).F,
            Base = C(c.GetProperty("base").GetString()!), Core = C(c.GetProperty("core").GetString()!), Hot = C(c.GetProperty("hot").GetString()!),
            Ray = C(c.GetProperty("ray").GetString()!), Rune = C(c.GetProperty("rune").GetString()!), Spike = C(c.GetProperty("spike").GetString()!),
            RuneGlows = c.GetProperty("runeGlows").GetBoolean(),
        };
        foreach (var f in r.GetProperty("faces").EnumerateArray())
            s.Faces.Add(new FaceDef
            {
                Name = f.GetProperty("name").GetString()!,
                Corners = f.GetProperty("corners").EnumerateArray().Select(V).ToArray(),
                Normal = V(f.GetProperty("normal")), Axis = V(f.GetProperty("axis")), Centre = V(f.GetProperty("centre")),
                Right = V(f.GetProperty("right")), Up = V(f.GetProperty("up")),
                Period = f.GetProperty("period").GetDouble(), CalmPeriod = f.GetProperty("calmPeriod").GetDouble(), Begin = f.GetProperty("begin").GetDouble(),
                Runes = f.GetProperty("runes").EnumerateArray().Select(x => new Seg { U1 = (float)x[0].GetDouble(), V1 = (float)x[1].GetDouble(), U2 = (float)x[2].GetDouble(), V2 = (float)x[3].GetDouble() }).ToArray(),
            });
        foreach (var h in r.GetProperty("hidden").EnumerateArray())
            s.Hidden.Add((h.GetProperty("corners").EnumerateArray().Select(V).ToArray(), V(h.GetProperty("normal"))));
        return s;
    }

    public Params Params(int px, int spp, int bounds, int shadowW, int shadowH) => new()
    {
        Px = px, Spp = spp, Bounds = bounds, ShadowW = shadowW, ShadowH = shadowH, RuneGlows = RuneGlows ? 1 : 0,
        Distance = (float)Distance, Bowl = (float)Bowl, GrooveDepth = 1.5f, GrooveWidth = 1.25f, CoreRadius = 24,
        Light = Light, Base = Base, Core = Core, Hot = Hot, Ray = Ray, Rune = Rune, Spike = Spike,
    };

    // The lift over a move (as build.cs's Trace.Curve), and a face's lift at time T of the cycle.
    double Curve(double u)
    {
        static double Smooth(double x) => x * x * (3 - 2 * x);
        return Calm
            ? Math.Pow(Math.Sin(Math.PI * u / Move), 2)
            : u < 0.2 ? 1 - Math.Pow(1 - u / 0.2, 3)
            : u < 0.4 ? 1 - 0.12 * Smooth((u - 0.2) / 0.2)
            : u < 0.75 ? 0.88 * (1 - Smooth((u - 0.4) / 0.35))
            : u < 0.95 ? 0.07 * Math.Sin(Math.PI * (u - 0.75) / 0.2)
            : 0;
    }

    double LiftAt(FaceDef f, double T)
    {
        var p = Calm ? f.CalmPeriod : f.Period;
        var tau = ((T - f.Begin) % p + p) % p;
        var k0 = p - Move;
        return tau < k0 ? 0 : Curve(Math.Min(tau - k0, Move));
    }

    public (Tri[] Tris, Bound[] Bounds, FaceGpu[] Faces) Pose(double T)
    {
        var tris = new List<Tri>();
        var bounds = new List<Bound>();
        var faces = new List<FaceGpu>();
        var segStart = 0;
        for (var fi = 0; fi < Faces.Count; fi++)
        {
            var f = Faces[fi];
            var l = LiftAt(f, T);
            var (lift, tilt) = (l * Lift, l * Tilt);
            var n = f.Normal;
            D3 Move(D3 q) => (q - f.Centre).Turn(f.Axis, tilt) + f.Centre + n * lift;
            D3 TurnDir(D3 q) => q.Turn(f.Axis, tilt);
            var c = f.Corners;
            // The plate's surface at barycentric (b1, b2): the face's point, its edges bowed in towards the
            // centre, sunk by the bowl; `under` the same, Thickness further in.
            D3 Surface(double b1, double b2, double shift)
            {
                var b0 = 1 - b1 - b2;
                var pt = c[0] * b0 + c[1] * b1 + c[2] * b2;
                double[] b = [b0, b1, b2];
                for (var e = 0; e < 3; e++)
                {
                    var (i, j, k) = (e, (e + 1) % 3, (e + 2) % 3);
                    var sum = b[i] + b[j];
                    if (sum < 1e-9) continue;
                    var s = b[j] / sum;
                    var weight = 4 * s * (1 - s) * Math.Pow(Math.Max(0, 1 - b[k]), 4);
                    var mid = (c[i] + c[j]) * 0.5;
                    var length = (c[j] - c[i]).Length;
                    pt += (f.Centre - mid).Unit * (Bow * 0.5 * length * weight);
                }
                return pt - n * (Bowl * 27 * Math.Max(0, b0) * Math.Max(0, b1) * Math.Max(0, b2) + shift);
            }
            // smooth normals, from the surface's own slope
            D3 Normal(double b1, double b2, double shift)
            {
                const double e = 1e-3;
                var d1 = Surface(b1 + e, b2, shift) - Surface(b1 - e, b2, shift);
                var d2 = Surface(b1, b2 + e, shift) - Surface(b1, b2 - e, shift);
                var nn = d1.Cross(d2).Unit;
                return nn.Dot(n) < 0 ? nn * -1 : nn;
            }
            var start = tris.Count;
            const int N = 16;
            foreach (var (shift, part) in new[] { (0.0, 0), (Thickness, 1) })
                for (var i = 0; i < N; i++)
                    for (var j = 0; j < N - i; j++)
                    {
                        void Add((int, int) a, (int, int) b, (int, int) cc)
                        {
                            var pts = new[] { a, b, cc }.Select(q => (P: Move(Surface(q.Item1 / (double)N, q.Item2 / (double)N, shift)), Nn: TurnDir(Normal(q.Item1 / (double)N, q.Item2 / (double)N, shift)))).ToArray();
                            if (part == 1) for (var z = 0; z < 3; z++) pts[z].Nn = pts[z].Nn * -1;
                            tris.Add(new Tri { A = pts[0].P.F, E1 = (pts[1].P - pts[0].P).F, E2 = (pts[2].P - pts[0].P).F, N0 = pts[0].Nn.F, N1 = pts[1].Nn.F, N2 = pts[2].Nn.F, Part = part, Face = fi });
                        }
                        Add((i, j), (i + 1, j), (i, j + 1));
                        if (i + j < N - 1) Add((i + 1, j), (i + 1, j + 1), (i, j + 1));
                    }
            // the walls, along the bowed edges
            for (var e = 0; e < 3; e++)
            {
                for (var k = 0; k < N; k++)
                {
                    (double, double) B(double s) => e switch { 0 => (s, 0), 1 => (1 - s, s), _ => (0, 1 - s) };
                    var (s0, s1) = (k / (double)N, (k + 1) / (double)N);
                    var (b0, b1) = (B(s0), B(s1));
                    var top0 = Move(Surface(b0.Item1, b0.Item2, 0));
                    var top1 = Move(Surface(b1.Item1, b1.Item2, 0));
                    var bot0 = Move(Surface(b0.Item1, b0.Item2, Thickness));
                    var bot1 = Move(Surface(b1.Item1, b1.Item2, Thickness));
                    var wn = (top1 - top0).Cross(bot0 - top0).Unit;
                    var mid = (top0 + top1) * 0.5;
                    if (wn.Dot(mid - Move(f.Centre)) < 0) wn = wn * -1;
                    foreach (var (a, b, cc) in new[] { (top0, top1, bot1), (top0, bot1, bot0) })
                        tris.Add(new Tri { A = a.F, E1 = (b - a).F, E2 = (cc - a).F, N0 = wn.F, N1 = wn.F, N2 = wn.F, Part = 2, Face = fi });
                }
            }
            var centre = Move(f.Centre);
            bounds.Add(new Bound { C = centre.F, R = (float)(tris.Skip(start).Max(t => Math.Max(Dist(t.A, centre), Math.Max(Dist(Add(t.A, t.E1), centre), Dist(Add(t.A, t.E2), centre)))) + 0.05), Start = start, Count = tris.Count - start });
            var (right, up) = (TurnDir(f.Right), TurnDir(f.Up));
            F3 Local(D3 q) => new((float)(q - f.Centre).Dot(f.Right), (float)(q - f.Centre).Dot(f.Up), 0);
            faces.Add(new FaceGpu { C = centre.F, N = TurnDir(n).F, Right = right.F, Up = up.F, K0 = Local(c[0]), K1 = Local(c[1]), K2 = Local(c[2]), SegStart = segStart, SegCount = f.Runes.Length });
            segStart += f.Runes.Length;
        }
        // a spike on every vertex, pointing out from the centre
        var start2 = tris.Count;
        var vertices = Faces.SelectMany(f => f.Corners).Concat(Hidden.SelectMany(h => h.Corners)).DistinctBy(v => (Math.Round(v.X, 3), Math.Round(v.Y, 3), Math.Round(v.Z, 3)));
        foreach (var v in vertices)
        {
            var d = v.Unit;
            var u = d.Cross(Math.Abs(d.Z) < 0.9 ? new D3(0, 0, 1) : new D3(1, 0, 0)).Unit;
            var w = d.Cross(u);
            var tip = v + d * 13;
            var bases = Enumerable.Range(0, 3).Select(i => v - d + (u * Math.Cos(i * 2.0944) + w * Math.Sin(i * 2.0944)) * 3.4).ToArray();
            for (var i = 0; i < 3; i++)
            {
                var (a, b) = (bases[i], bases[(i + 1) % 3]);
                var sn = (b - a).Cross(tip - a).Unit;
                if (sn.Dot((a + b + tip) * (1 / 3.0) - v) < 0) sn = sn * -1;
                tris.Add(new Tri { A = a.F, E1 = (b - a).F, E2 = (tip - a).F, N0 = sn.F, N1 = sn.F, N2 = sn.F, Part = 3, Face = -1 });
            }
        }
        bounds.Add(new Bound { C = new F3(0, 0, 0), R = 75, Start = start2, Count = tris.Count - start2 });
        // the back of the die: the faces turned away, still, top and underside
        var start3 = tris.Count;
        foreach (var (corners, normal) in Hidden)
            foreach (var shift in new[] { 0.0, Thickness })
            {
                var a = corners[0] - normal * shift;
                tris.Add(new Tri { A = a.F, E1 = (corners[1] - corners[0]).F, E2 = (corners[2] - corners[0]).F, N0 = normal.F, N1 = normal.F, N2 = normal.F, Part = 4, Face = -1 });
            }
        bounds.Add(new Bound { C = new F3(0, 0, 0), R = 60, Start = start3, Count = tris.Count - start3 });
        return (tris.ToArray(), bounds.ToArray(), faces.ToArray());
    }

    static F3 Add(F3 a, F3 b) => a + b;
    static double Dist(F3 a, D3 b) => Math.Sqrt((a.X - b.X) * (a.X - b.X) + (a.Y - b.Y) * (a.Y - b.Y) + (a.Z - b.Z) * (a.Z - b.Z));
}
