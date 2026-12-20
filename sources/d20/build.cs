// Builds packages into dist/ (.NET 10 SDK) for AstralPrism, Arcane, Vanilla and Honour.
//
//   dotnet run build.cs                       dist/D20LoadingIndicator-<Variant>.pak
//   dotnet run build.cs -- raytraced <Variant> [px] [fps] [Fine|Balanced|Compact]
//                                             packs the sprite sheet from tools/prism.cs:
//                                             dist/D20LoadingIndicator-<Variant>-Raytraced[-<Level>].pak
//   dotnet run build.cs -- scene              each variant's motion for tools/prism.cs: dist/rt/<Variant>.scene.json
//   dotnet run build.cs -- <folder> <pak>     packs any mod folder (one holding Mods/<Folder>/...)
//
// Every package is the same mod to the game (one folder, one UUID): only one die can show, so
// installing one replaces another.
//
// src/Resources.xaml and src/meta.lsx are templates. Every variant is the astral prism - a d20 whose
// faces, carved with runes, lift off a glowing core, with rays and claws - in its own palette and
// temper; for each one this fills the double-braced tokens: the faces (traced in 3D into key frames,
// their tones computed from the variant's base colour and each face's light, their runes and frames),
// the light inside, the halo, the rays, the claws, and the variant's own touch (the arcane's sparks of
// magic, the honour's glint). The colours are the game's own (DefaultTheme.Colours.xaml), named below.
//
// The packages are what the game's own are and what LSLib's Divine writes for `-g bg3 -a
// create-package -c lz4`: version 18, LZ4 at its fast level. LSLib (Norbyte, MIT) is compiled from
// source through GateKit's managed build of it, expected in a GateKit checkout next to this repository
// (../gatekit). Without one, Divine packs a variant's staging folder that this build leaves in
// dist/stage/.
#:project ../gatekit/external/lslib-core/LSLib.Core.csproj
#:property PublishAot=false

using System.Globalization;
using System.Text;
using LSLib.LS;
using LSLib.LS.Enums;

var here = AppContext.GetData("EntryPointFileDirectoryPath") as string ?? Directory.GetCurrentDirectory();

if (args.Length == 2 && Directory.Exists(args[0]))
{
    Pack(Path.GetFullPath(args[0]), Path.GetFullPath(args[1]));
    return;
}

const string Folder = "D20LoadingIndicator";
var dist = Path.Combine(here, "dist");
var xamlTemplate = File.ReadAllText(Path.Combine(here, "src", "Resources.xaml"));
var metaTemplate = File.ReadAllText(Path.Combine(here, "src", "meta.lsx"));

// The faces seen from the front, by where they sit in the die's 100-unit box (Die.Build names the
// traced faces after the nearest of these): the period of a face's lift, when it first lifts, and its
// period in the calm variant. F1..F9 around the die, F10 the face in the middle. Periods and starts
// are mutually far apart, so the die strains somewhere new every few tenths of a second. Every period
// in the die (these, the calm ones, the rays, the pulses, the sparks, the glint) divides 12 s: after
// its last start the whole die repeats itself every 12 s, so a 12 s recording loops seamlessly.
Facet[] facets =
[
    new("F1", [(50, 4), (50, 28), (10, 27)], 2.4, 0.4, 4),          // top left
    new("F2", [(50, 4), (90, 27), (50, 28)], 2, 1.3, 3),            // top right
    new("F3", [(10, 27), (50, 28), (23, 72)], 3, 0.0, 6),           // left inner
    new("F4", [(90, 27), (77, 72), (50, 28)], 12.0 / 7, 2.1, 4),    // right inner
    new("F5", [(10, 27), (23, 72), (10, 73)], 3, 0.9, 6),           // left outer
    new("F6", [(90, 27), (90, 73), (77, 72)], 1.5, 1.7, 3),         // right outer
    new("F7", [(23, 72), (50, 96), (10, 73)], 2.4, 1.5, 4),         // lower left
    new("F8", [(77, 72), (50, 96), (23, 72)], 2, 0.5, 6),           // bottom
    new("F9", [(90, 73), (50, 96), (77, 72)], 3, 2.0, 3),           // lower right
    new("F10", [(50, 28), (77, 72), (23, 72)], 2.4, 2.2, 4),        // the face
];

var variants = new[]
{
    // The astral prism as the game shows it: red-black, burning, straining hard.
    new Variant("AstralPrism", "D20 Loading Indicator (Astral Prism)",
        "the game's loading indicator becomes the astral prism: dark facets carved with burning runes strain to tear away from a blazing core, light breaking out past them",
        Base: "#2E2420", Light: "#FF8A50", Dark: "#000000", Swing: 0.07,
        Glow: ["#FFFFF4E0", "#FFFFB070", "#F0FF5A00", "#C0813B15"],   // storyColor #ff5a00, storyGradientBottom #813B15
        Rays: ["#FFFFFFFF", "#F0FFF6E6", "#B0FFE6C8", "#00FFE6C8"],
        HaloColor: "#FF5A00", HaloBlur: 22, HaloLow: 0.5,
        Spike: ["#FFFF6A2A", "#FFB01A08"], SpikeGlow: "#FF5A00", Node: "#FFE0B0",
        Rune: "#FFD9A8", RuneGlow: "#B0FF5A00", Ornament: "#60FF8A50",
        Lift: 9, Tilt: 24, Calm: false, Sparks: false, Glint: false),
    // Magic: violet-black, the game's purple, with sparks of magic flashing around the die.
    new Variant("Arcane", "D20 Loading Indicator (Arcane)",
        "the game's loading indicator becomes an arcane prism: violet-black facets carved with glowing runes strain over a core of magic, sparks of it flashing all around",
        Base: "#241C2E", Light: "#B355FF", Dark: "#000000", Swing: 0.08,     // guestColor
        Glow: ["#FFF6EEFF", "#FFD49EFF", "#F0B355FF", "#C032213F"],   // guestAccent100, guestColor, guestAccent00
        Rays: ["#FFFFFFFF", "#F0F4EAFF", "#B0E2C8FF", "#00E2C8FF"],
        HaloColor: "#B355FF", HaloBlur: 22, HaloLow: 0.5,
        Spike: ["#FFD49EFF", "#FF6A2AB8"], SpikeGlow: "#B355FF", Node: "#F2E6FF",
        Rune: "#F2E2FF", RuneGlow: "#B0B355FF", Ornament: "#60D49EFF",
        Lift: 9, Tilt: 24, Calm: false, Sparks: true, Glint: false),
    // Calm: bronze-black in the game's own interface colours, the facets swelling slowly.
    new Variant("Vanilla", "D20 Loading Indicator (Vanilla)",
        "the game's loading indicator becomes a calm bronze prism in the colours of the game's own interface, its facets swelling slowly over a warm core",
        Base: "#241C16", Light: "#CBAC95", Dark: "#000000", Swing: 0.06,     // accent75Color
        Glow: ["#FFE6DBC2", "#FFCBAC95", "#E0AF8768", "#B0584537"],   // accent100, accent75, baseColor, accent00
        Rays: ["#C0E6DBC2", "#90E6DBC2", "#50CBAC95", "#00CBAC95"],
        HaloColor: "#AF8768", HaloBlur: 16, HaloLow: 0.7,
        Spike: ["#FFCBAC95", "#FF7D604A"], SpikeGlow: "#AF8768", Node: "#E6DBC2",   // accent75, accent25
        Rune: "#E6DBC2", RuneGlow: "#70AF8768", Ornament: "#50CBAC95",
        Lift: 6, Tilt: 10, Calm: true, Sparks: false, Glint: false),
    // Honour: gold-black, rich and polished, a glint running over it now and then.
    new Variant("Honour", "D20 Loading Indicator (Honour)",
        "the game's loading indicator becomes an honour prism: black facets carved with gold runes strain over a golden core, a glint running over the polished die",
        Base: "#1C1810", Light: "#FFC938", Dark: "#000000", Swing: 0.07,     // tempHPColor
        Glow: ["#FFFFFCED", "#FFFFF2B3", "#F0FFC938", "#C0D18F00"],   // extraspecial, special, tempHP, LegendaryGradientBottom
        Rays: ["#FFFFFFFF", "#F0FFFCED", "#B0FFF2B3", "#00FFF2B3"],
        HaloColor: "#D18F00", HaloBlur: 20, HaloLow: 0.55,
        Spike: ["#FFFFF2B3", "#FFD18F00"], SpikeGlow: "#FFC938", Node: "#FFFCED",
        Rune: "#FFE58A", RuneGlow: "#A0D18F00", Ornament: "#80FFC938",
        Lift: 8, Tilt: 15, Calm: false, Sparks: false, Glint: true),
};

Die.Build(facets);
var outline = "M" + string.Join(" L", Die.Outline.Select(p => Inv($"{p.X:0.##},{p.Y:0.##}"))) + " Z";

// `dotnet run build.cs -- scene`: every variant's die as a scene for tools/raytrace.cs (the GPU ray
// tracer) - the icosahedron's faces at rest (corners, normal, tipping axis, a frame in the face's plane
// and its rune in that frame), each face's rhythm, the back faces, and the variant's colours and
// motion - into dist/rt/<Variant>.scene.json.
if (args.Length >= 1 && args[0] == "scene")
{
    Directory.CreateDirectory(Path.Combine(here, "dist", "rt"));
    static double[] A((double X, double Y, double Z) p) => [p.X, p.Y, p.Z];
    foreach (var v in variants)
    {
        var scene = new
        {
            id = v.Id,
            title = v.Name[(v.Name.IndexOf('(') + 1)..v.Name.IndexOf(')')],
            cycle = Trace.Cycle, move = Trace.Move(v), calm = v.Calm, lift = v.Lift, tilt = v.Tilt,
            distance = 230.0, thickness = 3.5, bowl = 7.0, bow = 0.07,
            light = A(Die.LightDirection),
            colours = new
            {
                @base = v.Base, core = "#" + v.Glow[1][3..], hot = "#" + v.Glow[0][3..], rim = "#" + v.Glow[2][3..],
                ray = "#" + v.Rays[1][3..], rune = v.Rune, runeGlows = v.RuneGlow[1..3] != "00",
                spike = "#" + v.Spike[0][3..], spikeDark = "#" + v.Spike[1][3..], node = v.Node,
            },
            faces = Die.Faces.Select(f =>
            {
                var spec = facets.First(s => s.Name == f.Name);
                var n = f.Normal;
                var g = (X: f.Corners.Average(c => c.X), Y: f.Corners.Average(c => c.Y), Z: f.Corners.Average(c => c.Z));
                // the face's frame: up is the screen's up laid into the face's plane, right across it
                var (ux, uy, uz) = (0 - n.X * n.Y, 1 - n.Y * n.Y, 0 - n.Z * n.Y);
                var ul = Math.Sqrt(ux * ux + uy * uy + uz * uz);
                (double X, double Y, double Z) up = (ux / ul, uy / ul, uz / ul);
                (double X, double Y, double Z) right = (up.Y * n.Z - up.Z * n.Y, up.Z * n.X - up.X * n.Z, up.X * n.Y - up.Y * n.X);
                var side = Math.Sqrt(Math.Pow(f.Corners[1].X - f.Corners[0].X, 2) + Math.Pow(f.Corners[1].Y - f.Corners[0].Y, 2) + Math.Pow(f.Corners[1].Z - f.Corners[0].Z, 2));
                var size = 0.6 * side / (2 * Math.Sqrt(3));
                var runes = Glyph(f.Name).Split('|', StringSplitOptions.RemoveEmptyEntries).SelectMany(line =>
                {
                    var pts = line.Split(' ').Select(p => p.Split(',').Select(t => double.Parse(t, CultureInfo.InvariantCulture)).ToArray()).ToList();
                    return Enumerable.Range(0, pts.Count - 1).Select(i => new[] { pts[i][0] * size, -pts[i][1] * size, pts[i + 1][0] * size, -pts[i + 1][1] * size });
                }).ToArray();
                return new
                {
                    name = f.Name, corners = f.Corners.Select(A).ToArray(), normal = A(n), axis = A(f.Axis),
                    centre = A(g), right = A(right), up = A(up),
                    period = spec.Period, calmPeriod = spec.CalmPeriod, begin = spec.Begin, runes,
                };
            }).ToArray(),
            hidden = Die.Hidden.Select(h => new { corners = h.Corners.Select(A).ToArray(), normal = A(h.Normal) }).ToArray(),
        };
        var file = Path.Combine(here, "dist", "rt", v.Id + ".scene.json");
        File.WriteAllText(file, System.Text.Json.JsonSerializer.Serialize(scene));
        Console.WriteLine(file);
    }
    return;
}

// `dotnet run build.cs -- raytraced <Variant> [px] [fps]`: the ray-traced loop that tools/raytrace.cs
// left in dist/rt/<Variant>.rgba, packed as its own mod: every frame tiled into one sprite sheet (an
// uncompressed BGRA DDS, frames left to right, row by row), listed in GUI/metadata.lsf (the game draws
// no mod texture it has no metadata for; the key is the path with .png), and a BusyElement that plays
// it with the game's own sprite player, ls:AnimatedImage, over the dark disc - into
// dist/D20LoadingIndicator-<Variant>-Raytraced.pak.
//
// A fourth argument packs it smaller, from the same frames: Fine (BC7, the game's own compressed format
// for its interface, 1 byte a pixel instead of 4), Balanced (frames area-resampled to 160 px, then BC7),
// Compact (128 px, then BC7) - into ...-Raytraced-<Level>.pak. BC7 is encoded by texconv
// (https://github.com/microsoft/DirectXTex/releases; on PATH, or named by TEXCONV).
if (args.Length >= 2 && args[0] == "raytraced")
{
    var v = variants.First(x => x.Id == args[1]);
    var srcPx = args.Length > 2 ? int.Parse(args[2]) : 128;
    var fps = args.Length > 3 ? int.Parse(args[3]) : 25;
    var level = args.Length > 4 ? args[4] : "";
    var px = level switch { "Balanced" => 160, "Compact" => 128, _ => srcPx };
    var bc7 = level != "";
    var frames = File.ReadAllBytes(Path.Combine(here, "dist", "rt", v.Id + ".rgba"));
    if (px != srcPx) frames = Resample(frames, srcPx, px);
    var count = frames.Length / (px * px * 4);
    var cols = (int)Math.Ceiling(Math.Sqrt(count));
    var rows = (count + cols - 1) / cols;
    var (w, h) = (cols * px, rows * px);
    var stage = Path.Combine(here, "dist", "stage", v.Id + "Raytraced");
    if (Directory.Exists(stage)) Directory.Delete(stage, true);
    var mod = Path.Combine(stage, "Mods", Folder);
    var gui = Path.Combine(mod, "GUI");
    var assets = Path.Combine(gui, "Assets", "D20LI");
    Directory.CreateDirectory(assets);
    Directory.CreateDirectory(Path.Combine(gui, "Resources"));

    // the sheet: a DDS of 32-bit BGRA (the legacy header), one frame after another
    var raw = bc7 ? Path.Combine(stage, "bgra") : assets;
    Directory.CreateDirectory(raw);
    using (var o = new BinaryWriter(File.Create(Path.Combine(raw, v.Id + ".DDS"))))
    {
        o.Write(0x20534444); o.Write(124); o.Write(0x1 | 0x2 | 0x4 | 0x1000 | 0x8);
        o.Write(h); o.Write(w); o.Write(w * 4); o.Write(0); o.Write(1);
        for (var i = 0; i < 11; i++) o.Write(0);
        o.Write(32); o.Write(0x41); o.Write(0); o.Write(32);
        o.Write(0x00ff0000); o.Write(0x0000ff00); o.Write(0x000000ff); o.Write(unchecked((int)0xff000000));
        o.Write(0x1000); o.Write(0); o.Write(0); o.Write(0); o.Write(0);
        var row = new byte[w * 4];
        for (var y = 0; y < h; y++)
        {
            Array.Clear(row);
            for (var c = 0; c < cols; c++)
            {
                var f = (y / px) * cols + c;
                if (f >= count) continue;
                var src = f * px * px * 4 + (y % px) * px * 4;
                for (var x = 0; x < px; x++)
                {
                    var (s, d) = (src + x * 4, (c * px + x) * 4);
                    row[d] = frames[s + 2]; row[d + 1] = frames[s + 1]; row[d + 2] = frames[s]; row[d + 3] = frames[s + 3];
                }
            }
            o.Write(row);
        }
    }
    if (bc7)
    {
        // texconv's slowest, best BC7 search (-bc x), straight alpha as the frames are
        var texconv = Environment.GetEnvironmentVariable("TEXCONV") ?? "texconv";
        var start = new System.Diagnostics.ProcessStartInfo(texconv) { UseShellExecute = false, RedirectStandardOutput = true };
        foreach (var a in new[] { "-nologo", "-y", "-f", "BC7_UNORM", "-bc", "x", "-m", "1", "-ft", "dds", "-o", assets, Path.Combine(raw, v.Id + ".DDS") }) start.ArgumentList.Add(a);
        using var process = System.Diagnostics.Process.Start(start)!;
        var said = process.StandardOutput.ReadToEnd();
        process.WaitForExit();
        if (process.ExitCode != 0) throw new InvalidOperationException("texconv failed: " + said);
        Directory.Delete(raw, true);
        // texconv names its output .dds; the game finds the texture by its path with .DDS, and inside a
        // package the case matters: under .dds the sheet is silently not drawn
        File.Move(Path.Combine(assets, v.Id + ".dds"), Path.Combine(assets, v.Id + ".DDS.tmp"));
        File.Move(Path.Combine(assets, v.Id + ".DDS.tmp"), Path.Combine(assets, v.Id + ".DDS"));
    }
    // its metadata, LSX written here and turned into the LSF the game reads
    var lsx = $"""<?xml version="1.0" encoding="utf-8"?><save><version major="4" minor="0" revision="9" build="319" /><region id="config"><node id="config"><children><node id="entries"><children><node id="Object"><attribute id="MapKey" type="FixedString" value="Assets/D20LI/{v.Id}.png" /><children><node id="entries"><attribute id="h" type="int16" value="{h}" /><attribute id="mipcount" type="int8" value="1" /><attribute id="w" type="int16" value="{w}" /></node></children></node></children></node></children></node></region></save>""";
    using (var input = new MemoryStream(Encoding.UTF8.GetBytes(lsx)))
    using (var reader = new LSLib.LS.LSXReader(input))
    using (var output = File.Create(Path.Combine(gui, "metadata.lsf")))
        new LSLib.LS.LSFWriter(output) { Version = LSLib.LS.Enums.Game.BaldursGate3.LSFVersion() }.Write(reader.Read());
    // the XAML: the dark disc and the player, and the game's percentage hidden as in the vector mod
    var name = v.Name.Replace(")", ", ray-traced)");
    var xaml = """
<!-- D20 Loading Indicator (@ID@, ray-traced): the die pre-rendered by tools/raytrace.cs, one 12 s loop
     of @COUNT@ frames of @PX@ px in one sheet, played by the game's own sprite player. -->
<ResourceDictionary xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation"
                    xmlns:x="http://schemas.microsoft.com/winfx/2006/xaml"
                    xmlns:b="http://schemas.microsoft.com/xaml/behaviors"
                    xmlns:ls="clr-namespace:ls;assembly=Code">
    <ControlTemplate x:Key="BusyElement" TargetType="Control">
        <Grid x:Name="D20LI" Width="128" Height="128" HorizontalAlignment="Left" VerticalAlignment="Top">
            <b:Interaction.Triggers>
                <b:EventTrigger EventName="Loaded">
                    <b:Interaction.Behaviors>
                        <b:ConditionBehavior>
                            <b:ConditionalExpression>
                                <b:ComparisonCondition LeftOperand="{Binding Name, RelativeSource={RelativeSource AncestorType={x:Type StackPanel}}}"
                                                       Operator="Equal" RightOperand="LoadingProgress"/>
                            </b:ConditionalExpression>
                        </b:ConditionBehavior>
                    </b:Interaction.Behaviors>
                    <b:ChangePropertyAction TargetObject="{Binding Children[0], RelativeSource={RelativeSource AncestorType={x:Type StackPanel}}}"
                                            PropertyName="Visibility" Value="Collapsed"/>
                    <!-- and there the die is half as large again; the saving notice keeps it at 128 -->
                    <b:ChangePropertyAction TargetName="D20LI_Size" PropertyName="ScaleX" Value="1.5"/>
                    <b:ChangePropertyAction TargetName="D20LI_Size" PropertyName="ScaleY" Value="1.5"/>
                </b:EventTrigger>
            </b:Interaction.Triggers>
            <Grid.RenderTransform><ScaleTransform x:Name="D20LI_Size" CenterX="64" CenterY="64"/></Grid.RenderTransform>
            <Ellipse>
                <Ellipse.Fill>
                    <RadialGradientBrush>
                        <GradientStop Offset="0" Color="#D0000000"/>
                        <GradientStop Offset="0.55" Color="#A0000000"/>
                        <GradientStop Offset="0.8" Color="#40000000"/>
                        <GradientStop Offset="1" Color="#00000000"/>
                    </RadialGradientBrush>
                </Ellipse.Fill>
            </Ellipse>
            <!-- behind the artefact, as in the vector mod: a breathing halo and two layers of rays turning
                 against each other, whole shapes turned and faded (free for the renderer) -->
            <Canvas Width="100" Height="100" HorizontalAlignment="Center" VerticalAlignment="Center">
                <Canvas.Resources>
                    <RadialGradientBrush x:Key="D20LI_Rays" MappingMode="Absolute" Center="50,50" GradientOrigin="50,50" RadiusX="62" RadiusY="62">
                        <GradientStop Offset="0" Color="@RAY0@"/>
                        <GradientStop Offset="0.6" Color="@RAY1@"/>
                        <GradientStop Offset="0.75" Color="@RAY2@"/>
                        <GradientStop Offset="1" Color="@RAY3@"/>
                    </RadialGradientBrush>
                    <RadialGradientBrush x:Key="D20LI_Halo" MappingMode="Absolute" Center="50,50" GradientOrigin="50,50" RadiusX="50" RadiusY="50">
                        <GradientStop Offset="0.35" Color="@HALO@"/>
                        <GradientStop Offset="1" Color="#00000000"/>
                    </RadialGradientBrush>
                </Canvas.Resources>
                <Path Data="M50,4 L90,27 L90,73 L50,96 L10,73 L10,27 Z" Fill="{StaticResource D20LI_Halo}" Opacity="0.5">
                    <Path.Resources><Storyboard x:Key="D20LI_HaloSb"><DoubleAnimation Storyboard.TargetProperty="Opacity" From="0.25" To="0.85" Duration="0:0:1.5" AutoReverse="True" RepeatBehavior="Forever"/></Storyboard></Path.Resources>
                    <b:Interaction.Triggers><b:EventTrigger EventName="Loaded"><b:ControlStoryboardAction Storyboard="{StaticResource D20LI_HaloSb}"/></b:EventTrigger></b:Interaction.Triggers>
                </Path>
                <Path Data="@RAYSA@" Fill="{StaticResource D20LI_Rays}" Opacity="0.7">
                    <Path.RenderTransform><RotateTransform CenterX="50" CenterY="50" Angle="0"/></Path.RenderTransform>
                    <Path.Resources><Storyboard x:Key="D20LI_RaysASb">
                        <DoubleAnimation Storyboard.TargetProperty="(UIElement.RenderTransform).(RotateTransform.Angle)" From="0" To="360" Duration="0:0:12" RepeatBehavior="Forever"/>
                        <DoubleAnimation Storyboard.TargetProperty="Opacity" From="0.3" To="0.9" Duration="0:0:1.5" AutoReverse="True" RepeatBehavior="Forever"/>
                    </Storyboard></Path.Resources>
                    <b:Interaction.Triggers><b:EventTrigger EventName="Loaded"><b:ControlStoryboardAction Storyboard="{StaticResource D20LI_RaysASb}"/></b:EventTrigger></b:Interaction.Triggers>
                </Path>
                <Path Data="@RAYSB@" Fill="{StaticResource D20LI_Rays}" Opacity="0.5">
                    <Path.RenderTransform><RotateTransform CenterX="50" CenterY="50" Angle="0"/></Path.RenderTransform>
                    <Path.Resources><Storyboard x:Key="D20LI_RaysBSb">
                        <DoubleAnimation Storyboard.TargetProperty="(UIElement.RenderTransform).(RotateTransform.Angle)" From="360" To="0" Duration="0:0:12" RepeatBehavior="Forever"/>
                        <DoubleAnimation Storyboard.TargetProperty="Opacity" From="0.7" To="0.2" Duration="0:0:2" AutoReverse="True" RepeatBehavior="Forever"/>
                    </Storyboard></Path.Resources>
                    <b:Interaction.Triggers><b:EventTrigger EventName="Loaded"><b:ControlStoryboardAction Storyboard="{StaticResource D20LI_RaysBSb}"/></b:EventTrigger></b:Interaction.Triggers>
                </Path>
            </Canvas>
            <ls:AnimatedImage Template="{StaticResource SizedAnimatedImage}" Width="128" Height="128" ClipSize="@PX@,@PX@"
                              Time="@TIME@" LastFrame="@LAST@" RepeatBehavior="Forever" Visibility="Visible"
                              Source="pack://application:,,,/@FOLDER@;component/Assets/D20LI/@ID@.png"/>
        </Grid>
    </ControlTemplate>
</ResourceDictionary>
""".Replace("@RAY0@", v.Rays[0]).Replace("@RAY1@", v.Rays[1]).Replace("@RAY2@", v.Rays[2]).Replace("@RAY3@", v.Rays[3])
   .Replace("@HALO@", "#C0" + v.HaloColor[1..]).Replace("@RAYSA@", Rays([8, 47, 83, 131, 166, 204, 243, 289, 322], 2.8)).Replace("@RAYSB@", Rays([27, 101, 148, 187, 262, 305, 347], 1.8))
   .Replace("@ID@", v.Id).Replace("@PX@", px.ToString(CultureInfo.InvariantCulture)).Replace("@FOLDER@", Folder).Replace("@COUNT@", count.ToString(CultureInfo.InvariantCulture)).Replace("@LAST@", (count - 1).ToString(CultureInfo.InvariantCulture)).Replace("@TIME@", string.Create(CultureInfo.InvariantCulture, $"0:0:{1.0 / fps:0.####}"));
    File.WriteAllText(Path.Combine(gui, "Resources", "Resources.xaml"), xaml, new UTF8Encoding(false));
    File.WriteAllText(Path.Combine(mod, "meta.lsx"), metaTemplate.Replace("{{NAME}}", name).Replace("{{DESCRIPTION}}", name + ": the die ray-traced into a 12 s loop. Interface only."), new UTF8Encoding(false));
    Pack(stage, Path.Combine(here, "dist", $"{Folder}-{v.Id}-Raytraced{(level == "" ? "" : "-" + level)}.pak"));
    return;
}

// Frames of `from` px made `to` px: each new pixel the average of the old pixels it covers (by area),
// averaged with their alpha (premultiplied) so a glow's faint edge keeps its colour.
static byte[] Resample(byte[] frames, int from, int to)
{
    var count = frames.Length / (from * from * 4);
    var output = new byte[count * to * to * 4];
    var scale = (double)from / to;
    Parallel.For(0, count, f =>
    {
        for (var y = 0; y < to; y++)
            for (var x = 0; x < to; x++)
            {
                double r = 0, g = 0, b = 0, a = 0, area = 0;
                var (y0, y1, x0, x1) = (y * scale, (y + 1) * scale, x * scale, (x + 1) * scale);
                for (var sy = (int)y0; sy < Math.Ceiling(y1); sy++)
                    for (var sx = (int)x0; sx < Math.Ceiling(x1); sx++)
                    {
                        var w = (Math.Min(y1, sy + 1) - Math.Max(y0, sy)) * (Math.Min(x1, sx + 1) - Math.Max(x0, sx));
                        var s = ((f * from + sy) * from + sx) * 4;
                        var al = frames[s + 3] / 255.0;
                        r += Lin(frames[s]) * al * w; g += Lin(frames[s + 1]) * al * w; b += Lin(frames[s + 2]) * al * w; a += al * w; area += w;
                    }
                var d = ((f * to + y) * to + x) * 4;
                var alpha = a / area;
                var k = a > 1e-9 ? 1 / a : 0;
                output[d] = Gam(r * k); output[d + 1] = Gam(g * k); output[d + 2] = Gam(b * k); output[d + 3] = (byte)Math.Round(alpha * 255);
            }
    });
    return output;

    static double Lin(byte v) => Math.Pow(v / 255.0, 2.2);
    static byte Gam(double v) => (byte)Math.Round(Math.Pow(Math.Clamp(v, 0, 1), 1 / 2.2) * 255);
}

foreach (var v in variants)
{
    var tokens = new Dictionary<string, string>
    {
        ["NAME"] = v.Name,
        ["DESCRIPTION"] = v.Name + ": " + v.About + ". Interface only; works without Script Extender.",
        ["GLOW0"] = v.Glow[0], ["GLOW1"] = v.Glow[1], ["GLOW2"] = v.Glow[2], ["GLOW3"] = v.Glow[3],
        ["RAY0"] = v.Rays[0], ["RAY1"] = v.Rays[1], ["RAY2"] = v.Rays[2], ["RAY3"] = v.Rays[3],
        ["HALO_FILL"] = v.HaloColor, ["HALO_COLOR"] = v.HaloColor,
        ["HALO_BLUR"] = Num(v.HaloBlur), ["HALO_LOW"] = Num(v.HaloLow),
        ["BOX"] = "128",
        ["SPIKES"] = "Visible",
        ["RAYS"] = "Visible",
        ["SPIKE0"] = v.Spike[0], ["SPIKE1"] = v.Spike[1], ["SPIKE_GLOW"] = v.SpikeGlow,
        ["NODE"] = v.Node,
        ["SPIKES_DATA"] = Spikes(),
        ["NODES_DATA"] = Nodes(),
        ["RAYS_A"] = Rays([8, 47, 83, 131, 166, 204, 243, 289, 322], 2.8),
        ["RAYS_B"] = Rays([27, 101, 148, 187, 262, 305, 347], 1.8),
        ["SPARKS"] = v.Sparks ? Sparks(v) : "",
        ["GLINT"] = v.Glint ? Glint().Replace("{{HEX}}", outline) : "",
        ["HEX"] = outline,
    };
    var light = Trace.WallLight(v, Die.Faces, facets, 3.5);
    tokens["FACETS"] = string.Concat(Die.Faces.OrderBy(face => face.Depth).Select(face => FacetXaml(v, face, facets.First(s => s.Name == face.Name), light)));

    var stage = Path.Combine(here, "dist", "stage", v.Id);
    if (Directory.Exists(stage)) Directory.Delete(stage, true);
    var mod = Path.Combine(stage, "Mods", Folder);
    Directory.CreateDirectory(Path.Combine(mod, "GUI", "Resources"));
    File.WriteAllText(Path.Combine(mod, "meta.lsx"), Fill(metaTemplate, tokens), new UTF8Encoding(false));
    File.WriteAllText(Path.Combine(mod, "GUI", "Resources", "Resources.xaml"), Fill(xamlTemplate, tokens), new UTF8Encoding(false));
    Pack(stage, Path.Combine(here, "dist", $"{Folder}-{v.Id}.pak"));
}

// For tools/render.cs: each variant's folder, title and the colour its caption is written in.
File.WriteAllLines(Path.Combine(here, "dist", "variants.tsv"), variants.Select(v =>
    $"{v.Id}\t{v.Name[(v.Name.IndexOf('(') + 1)..v.Name.IndexOf(')')]}\t{v.SpikeGlow}"));

// The arcane's sparks of magic: small four-pointed stars around the die, each in a Grid of its own that
// flashes - out of nothing to full and a little large in a blink, then fading - in its own period, so
// the magic crackles somewhere new all the time. A wide faint star under a small bright one makes the
// glow; whole elements scaled and faded, which costs the renderer nothing.
static string Sparks(Variant v)
{
    (double X, double Y, double Size, double Period, double Begin)[] sparks =
    [
        (18, 14, 4.5, 2, 0.3), (86, 10, 3.5, 3, 1.1), (112, 44, 5, 2.4, 0.7), (104, 92, 4, 3, 1.8),
        (70, 116, 3.5, 2.4, 0.2), (26, 108, 4.5, 3, 1.4), (6, 66, 3.5, 2, 2.2), (60, 4, 3, 4, 0.9),
        (40, 60, 2.5, 3, 1.6), (88, 64, 2.5, 2.4, 0.5),
    ];
    var s = new StringBuilder();
    var i = 0;
    foreach (var (x, y, size, period, begin) in sparks)
    {
        // the stars are placed in the 128-unit box; the die's own grid is the middle 100, so they
        // are drawn 14 units back
        var (cx, cy) = (x - 14, y - 14);
        string Star(double r) => Inv($"M{cx:0.##},{cy - r:0.##} L{cx + r * 0.22:0.##},{cy - r * 0.22:0.##} L{cx + r:0.##},{cy:0.##} L{cx + r * 0.22:0.##},{cy + r * 0.22:0.##} L{cx:0.##},{cy + r:0.##} L{cx - r * 0.22:0.##},{cy + r * 0.22:0.##} L{cx - r:0.##},{cy:0.##} L{cx - r * 0.22:0.##},{cy - r * 0.22:0.##} Z");
        string Time(double t) => Inv($"0:0:{t:0.####}");
        string Frames(string property, double rest, double peak, double end) => Inv($"<DoubleAnimationUsingKeyFrames Storyboard.TargetProperty=\"{property}\" Duration=\"{Time(period)}\" BeginTime=\"{Time(begin)}\" RepeatBehavior=\"Forever\"><DiscreteDoubleKeyFrame KeyTime=\"0:0:0\" Value=\"{rest:0.##}\"/><EasingDoubleKeyFrame KeyTime=\"0:0:0.07\" Value=\"{peak:0.##}\"><EasingDoubleKeyFrame.EasingFunction><CubicEase EasingMode=\"EaseOut\"/></EasingDoubleKeyFrame.EasingFunction></EasingDoubleKeyFrame><EasingDoubleKeyFrame KeyTime=\"0:0:0.45\" Value=\"{end:0.##}\"><EasingDoubleKeyFrame.EasingFunction><QuadraticEase EasingMode=\"EaseIn\"/></EasingDoubleKeyFrame.EasingFunction></EasingDoubleKeyFrame></DoubleAnimationUsingKeyFrames>");
        s.Append(Inv($"""
                    <Grid Opacity="0">
                        <Grid.RenderTransform><ScaleTransform CenterX="{cx:0.##}" CenterY="{cy:0.##}" ScaleX="0.3" ScaleY="0.3"/></Grid.RenderTransform>
                        <Grid.Resources><Storyboard x:Key="D20LI_Spark{i}">{Frames("Opacity", 0, 1, 0)}{Frames("(UIElement.RenderTransform).(ScaleTransform.ScaleX)", 0.3, 1.2, 0.6)}{Frames("(UIElement.RenderTransform).(ScaleTransform.ScaleY)", 0.3, 1.2, 0.6)}</Storyboard></Grid.Resources>
                        <b:Interaction.Triggers><b:EventTrigger EventName="Loaded"><b:ControlStoryboardAction Storyboard="{"{"}StaticResource D20LI_Spark{i}{"}"}"/></b:EventTrigger></b:Interaction.Triggers>
                        <Path Data="{Star(size * 2.2)}" Fill="{v.RuneGlow}"/>
                        <Path Data="{Star(size)}" Fill="#FFFFFF"/>
                    </Grid>

"""));
        i++;
    }
    return s.ToString();
}

// The honour's glint: a band of light running across the die now and then, clipped to the die's
// outline, as on polished metal. The band only moves; nothing under it is drawn again.
static string Glint() => """
                    <Grid Width="100" Height="100" Clip="{{HEX}}" IsHitTestVisible="False">
                        <Rectangle Width="16" Height="150" HorizontalAlignment="Center" VerticalAlignment="Center">
                            <Rectangle.Fill>
                                <LinearGradientBrush StartPoint="0,0.5" EndPoint="1,0.5">
                                    <GradientStop Offset="0" Color="#00FFFCED"/>
                                    <GradientStop Offset="0.5" Color="#C0FFFCED"/>
                                    <GradientStop Offset="1" Color="#00FFFCED"/>
                                </LinearGradientBrush>
                            </Rectangle.Fill>
                            <Rectangle.RenderTransform>
                                <TransformGroup>
                                    <RotateTransform CenterX="8" CenterY="75" Angle="28"/>
                                    <TranslateTransform X="-80"/>
                                </TransformGroup>
                            </Rectangle.RenderTransform>
                            <Rectangle.Resources>
                                <Storyboard x:Key="D20LI_Glint">
                                    <DoubleAnimationUsingKeyFrames Storyboard.TargetProperty="(UIElement.RenderTransform).(TransformGroup.Children)[1].(TranslateTransform.X)"
                                                                   Duration="0:0:4" RepeatBehavior="Forever">
                                        <DiscreteDoubleKeyFrame KeyTime="0:0:0" Value="-80"/>
                                        <DiscreteDoubleKeyFrame KeyTime="0:0:3.2" Value="-80"/>
                                        <EasingDoubleKeyFrame KeyTime="0:0:3.9" Value="80">
                                            <EasingDoubleKeyFrame.EasingFunction><SineEase EasingMode="EaseInOut"/></EasingDoubleKeyFrame.EasingFunction>
                                        </EasingDoubleKeyFrame>
                                        <DiscreteDoubleKeyFrame KeyTime="0:0:4" Value="-80"/>
                                    </DoubleAnimationUsingKeyFrames>
                                </Storyboard>
                            </Rectangle.Resources>
                            <b:Interaction.Triggers><b:EventTrigger EventName="Loaded"><b:ControlStoryboardAction Storyboard="{StaticResource D20LI_Glint}"/></b:EventTrigger></b:Interaction.Triggers>
                        </Rectangle>
                    </Grid>

""";

// The runes carved into the facets, after the astral prism's glyphs: strokes in a box from -1 to 1
// (y down), polylines split by '|'. One per facet, F1..F10; facets too narrow for a legible rune
// (an inscribed circle under 5 units) carry none.
static string Glyph(string facet) => facet switch
{
    "F1" => "0,-1 0,1|0,-1 0.6,-0.6|0,0 0.55,0.35",
    "F2" => "-0.4,-0.9 -0.4,0.6 -0.1,0.95|0.35,-0.6 0.35,0.95|-0.4,0 0.35,-0.25",
    "F3" => "0,-0.95 0.4,-0.55 0,-0.15 -0.4,-0.55 0,-0.95|0,-0.15 0,1|-0.45,0.4 0.45,0.4",
    "F4" => "-0.35,-1 0.35,-0.2 -0.35,0.2 0.35,1",
    "F5" => "-0.5,-0.9 -0.5,0.9|-0.5,-0.3 0.45,-0.6|-0.5,0.3 0.45,0",
    "F6" => "0,1 0,-1|-0.5,-0.4 0,-1 0.5,-0.4",
    "F8" => "-0.5,-0.8 -0.5,0.8|0,-0.4 0,0.8|0.5,-0.8 0.5,0.2",
    "F7" => "-0.5,0.85 0,-0.9 0.5,0.85|-0.3,0.25 0.3,0.25",
    "F9" => "-0.45,-0.8 0.45,-0.8 0.45,0.1 -0.45,0.1|0,0.1 0,0.95",
    "F10" => "0,-1 0,1|-0.65,-0.3 0.65,-0.3|-0.65,-0.3 -0.65,0.35|0.65,-0.3 0.65,0.6 0.3,0.95",
    _ => "",
};

// One facet's XAML, traced from the die in 3D (Die below). In its own rhythm the facet lifts off: it
// flies out along its own normal while tipping a little about an axis of its own, hangs there for a
// moment, and settles back into its place with a small bounce - as a face of a real d20 would if
// something inside pushed it out and the die pulled it home. build.cs moves the face's three corners
// in 3D, projects them through the camera at every key frame, and writes the 2D change of the face
// as four nested transforms about its centroid: scale (inside), skew, rotation, translation (outside)
// - together the exact affine map from the face at rest to the face as projected now. The face's
// light comes from its normal: Lambert against a light from the top left front, plus the core's
// glow on it while it is lifted. Rune and frame ride inside, foreshortened with the face.
static string FacetXaml(Variant v, Die.Face face, Facet spec, Dictionary<(string Face, int Wall), double[]> light)
{
    var c = face.Rest;                                   // the corners at rest, projected
    var (gx, gy) = (c.Average(p => p.X), c.Average(p => p.Y));

    // The rune and the frame: on the inscribed circle of the face at rest.
    double Side(int i) => Math.Sqrt(Math.Pow(c[(i + 1) % 3].X - c[(i + 2) % 3].X, 2) + Math.Pow(c[(i + 1) % 3].Y - c[(i + 2) % 3].Y, 2));
    var (s0, s1, s2) = (Side(0), Side(1), Side(2));
    var perimeter = s0 + s1 + s2;
    var (ix, iy) = ((s0 * c[0].X + s1 * c[1].X + s2 * c[2].X) / perimeter, (s0 * c[0].Y + s1 * c[1].Y + s2 * c[2].Y) / perimeter);
    var area = Math.Abs((c[1].X - c[0].X) * (c[2].Y - c[0].Y) - (c[2].X - c[0].X) * (c[1].Y - c[0].Y)) / 2;
    var r = 2 * area / perimeter;
    var inset = Math.Min(2.4, r * 0.4);
    var k = 1 - inset / r;

    // The face is dished: each edge bows in towards the face's middle, as the astral prism's plates
    // do. The bow is a quadratic curve whose control point sits, in 3D, on the face's plane, pulled
    // from the edge's middle towards the face's centre by a share of the edge's length - so it is
    // traced with the face, and the walls follow the same curve. Between two dished faces a thin
    // lens opens even at rest, and the light inside shows through it.
    const double bow = 0.07;
    var c3 = face.Corners;
    var g3 = (X: c3.Average(q => q.X), Y: c3.Average(q => q.Y), Z: c3.Average(q => q.Z));
    var ctrl3 = Enumerable.Range(0, 3).Select(i =>
    {
        var (a, b) = (c3[i], c3[(i + 1) % 3]);
        var m = (X: (a.X + b.X) / 2, Y: (a.Y + b.Y) / 2, Z: (a.Z + b.Z) / 2);
        var length = Math.Sqrt((b.X - a.X) * (b.X - a.X) + (b.Y - a.Y) * (b.Y - a.Y) + (b.Z - a.Z) * (b.Z - a.Z));
        var (tx, ty, tz) = (g3.X - m.X, g3.Y - m.Y, g3.Z - m.Z);
        var l = Math.Sqrt(tx * tx + ty * ty + tz * tz);
        return (X: m.X + tx / l * length * bow, Y: m.Y + ty / l * length * bow, Z: m.Z + tz / l * length * bow);
    }).ToArray();
    var ctrl = ctrl3.Select(face.Flat).ToArray();
    string Dished((double X, double Y)[] p, (double X, double Y)[] q) =>
        Inv($"M{p[0].X:0.##},{p[0].Y:0.##} Q{q[0].X:0.##},{q[0].Y:0.##} {p[1].X:0.##},{p[1].Y:0.##} Q{q[1].X:0.##},{q[1].Y:0.##} {p[2].X:0.##},{p[2].Y:0.##} Q{q[2].X:0.##},{q[2].Y:0.##} {p[0].X:0.##},{p[0].Y:0.##} Z");
    (double X, double Y) Inward((double X, double Y) p) => (ix + (p.X - ix) * k, iy + (p.Y - iy) * k);
    var ornament = Dished(c.Select(Inward).ToArray(), ctrl.Select(Inward).ToArray());

    // The dish: the face is a smooth bowl, its centre sunk deep along its normal. Its light is the light
    // of a bowl, with no crease anywhere: the slope by the rim nearest the light turns away from it and
    // darkens, the slope across turns towards it and brightens, smoothly between (to first order a
    // bowl's light changes linearly across it, along the light's direction); and the bowl's bottom,
    // deepest, lies a little in shade. Two gradients over the face's own colour, in the face's own
    // coordinates, so they ride with it. The dish's centre is where its bottom is seen at rest.
    const double depth = 7;
    var dishCentre = face.DishCentre(depth);
    var sunk = face.Flat(dishCentre);
    var span = r * 1.25;
    var bowlLight = Inv($"""<LinearGradientBrush MappingMode="Absolute" StartPoint="{sunk.X - 0.63 * span:0.##},{sunk.Y - 0.77 * span:0.##}" EndPoint="{sunk.X + 0.63 * span:0.##},{sunk.Y + 0.77 * span:0.##}"><GradientStop Offset="0" Color="#D0000000"/><GradientStop Offset="0.3" Color="#70000000"/><GradientStop Offset="0.55" Color="#00000000"/><GradientStop Offset="0.8" Color="#30FFF4E0"/><GradientStop Offset="1" Color="#80FFF4E0"/></LinearGradientBrush>""");
    var bowlDepth = Inv($"""<RadialGradientBrush MappingMode="Absolute" Center="{sunk.X:0.##},{sunk.Y:0.##}" GradientOrigin="{sunk.X:0.##},{sunk.Y:0.##}" RadiusX="{r * 1.1:0.##}" RadiusY="{r * 1.1:0.##}"><GradientStop Offset="0" Color="#50000000"/><GradientStop Offset="0.6" Color="#18000000"/><GradientStop Offset="1" Color="#00000000"/></RadialGradientBrush>""");
    var glyph = r >= 5 ? Glyph(face.Name) : "";
    var size = r * 0.6;
    var rune = string.Join(" ", glyph.Split('|', StringSplitOptions.RemoveEmptyEntries).Select(line =>
        string.Join(" ", line.Split(' ').Select((point, i) =>
        {
            var xy = point.Split(',').Select(t => double.Parse(t, CultureInfo.InvariantCulture)).ToArray();
            return Inv($"{(i == 0 ? "M" : "L")}{ix + xy[0] * size:0.##},{iy + xy[1] * size:0.##}");
        }))));
    const double runeWidth = 1.9;

    // The lift over time (Trace.Curve): 0 at rest, 1 fully out, the move ending each period.
    var p = v.Calm ? spec.CalmPeriod : spec.Period;
    var move = Trace.Move(v);
    var k0 = p - move;
    double Lift(double u) => Trace.Curve(v, u);

    // Key frames: rest, then the move sampled every 40 ms.
    var times = new List<double> { 0, k0 };
    for (var u = 0.04; u < move - 1e-9; u += 0.04) times.Add(k0 + u);
    times.Add(p);
    var poses = times.Select(t => t <= k0 || t >= p ? Die.Pose.Rest : face.At(Lift(t - k0) * v.Lift, Lift(t - k0) * v.Tilt)).ToList();
    // The face's thickness: its three side walls, each traced through three of its corners.
    const double thickness = 3.5;
    var walls = face.Walls(thickness).Select((w, wi) =>
    {
        (double X, double Y, double Z)[] three = [w.Quad[0], w.Quad[1], w.Quad[2]];
        var wallPoses = times.Select(t => t <= k0 || t >= p ? Die.Pose.Rest : face.Track(three, Lift(t - k0) * v.Lift, Lift(t - k0) * v.Tilt)).ToList();
        var quad = w.Quad.Select(face.Flat).ToArray();
        var flat = three.Select(face.Flat).ToArray();
        var front = face.Flat(ctrl3[wi]);
        var back = face.Flat((ctrl3[wi].X - face.Normal.X * thickness, ctrl3[wi].Y - face.Normal.Y * thickness, ctrl3[wi].Z - face.Normal.Z * thickness));
        return (Quad: quad, Front: front, Back: back, Centre: (X: flat.Average(f => f.X), Y: flat.Average(f => f.Y)), Poses: wallPoses, w.Normal);
    }).ToList();

    string Time(double t) => Inv($"0:0:{t:0.####}");
    string Doubles(string property, Func<Die.Pose, double> value, List<Die.Pose>? of = null)
    {
        var s = new StringBuilder();
        s.Append(Inv($"<DoubleAnimationUsingKeyFrames Storyboard.TargetProperty=\"{property}\" Duration=\"{Time(p)}\" BeginTime=\"{Time(spec.Begin)}\" RepeatBehavior=\"Forever\">"));
        for (var i = 0; i < times.Count; i++)
            s.Append(Inv($"<LinearDoubleKeyFrame KeyTime=\"{Time(times[i])}\" Value=\"{value((of ?? poses)[i]):0.####}\"/>"));
        return s.Append("</DoubleAnimationUsingKeyFrames>").ToString();
    }
    // The face's tone: its normal, turned with the face, against the light, and the core's glow on it
    // while the face is lifted.
    double LiftAt(double t) => t <= k0 || t >= p ? 0 : Lift(t - k0);
    string FaceTone(double t) => Lit(v, face.ShadeOf(face.Normal, LiftAt(t) * v.Tilt) + LiftAt(t) * 0.25);
    string Colours()
    {
        var s = new StringBuilder();
        s.Append(Inv($"<ColorAnimationUsingKeyFrames Storyboard.TargetProperty=\"(Shape.Fill).(SolidColorBrush.Color)\" Duration=\"{Time(p)}\" BeginTime=\"{Time(spec.Begin)}\" RepeatBehavior=\"Forever\">"));
        for (var i = 0; i < times.Count; i++)
        {
            var colour = FaceTone(times[i]);
            s.Append(Inv($"<LinearColorKeyFrame KeyTime=\"{Time(times[i])}\" Value=\"{colour}\"/>"));
        }
        return s.Append("</ColorAnimationUsingKeyFrames>").ToString();
    }
    // A wall's colour from the ray-traced light it receives, on the die's whole 12 s cycle from the
    // start: the light depends on every face at once, not on this face's rhythm alone.
    string TracedFrames(double[] received, Func<double, string> colour)
    {
        var s = new StringBuilder();
        s.Append(Inv($"<ColorAnimationUsingKeyFrames Storyboard.TargetProperty=\"(Shape.Fill).(SolidColorBrush.Color)\" Duration=\"{Time(Trace.Cycle)}\" RepeatBehavior=\"Forever\">"));
        for (var k = 0; k < received.Length; k++) s.Append(Inv($"<LinearColorKeyFrame KeyTime=\"{Time(k * Trace.Step)}\" Value=\"{colour(received[k])}\"/>"));
        return s.Append("</ColorAnimationUsingKeyFrames>").ToString();
    }
    string NumberFrames(string property, Func<double, double> value)
    {
        var s = new StringBuilder();
        s.Append(Inv($"<DoubleAnimationUsingKeyFrames Storyboard.TargetProperty=\"{property}\" Duration=\"{Time(p)}\" BeginTime=\"{Time(spec.Begin)}\" RepeatBehavior=\"Forever\">"));
        foreach (var t in times) s.Append(Inv($"<LinearDoubleKeyFrame KeyTime=\"{Time(t)}\" Value=\"{value(t):0.###}\"/>"));
        return s.Append("</DoubleAnimationUsingKeyFrames>").ToString();
    }
    // The bowl's light, frame by frame: the gradient's ends follow the light's direction across the
    // tipped face (from the rim towards the light, dark, to the rim away from it, bright), and its
    // strength follows how much the light rakes the face.
    var restRake = face.BowlLight(0, dishCentre).Rake;
    string BowlFrames()
    {
        var s = new StringBuilder();
        foreach (var end in new[] { 1.0, -1.0 })
        {
            s.Append(Inv($"<PointAnimationUsingKeyFrames Storyboard.TargetProperty=\"(Shape.Fill).(LinearGradientBrush.{(end > 0 ? "StartPoint" : "EndPoint")})\" Duration=\"{Time(p)}\" BeginTime=\"{Time(spec.Begin)}\" RepeatBehavior=\"Forever\">"));
            foreach (var t in times)
            {
                var (d, _) = face.BowlLight(LiftAt(t) * v.Tilt, dishCentre);
                s.Append(Inv($"<LinearPointKeyFrame KeyTime=\"{Time(t)}\" Value=\"{sunk.X + end * d.X * span:0.##},{sunk.Y + end * d.Y * span:0.##}\"/>"));
            }
            s.Append("</PointAnimationUsingKeyFrames>");
        }
        s.Append(NumberFrames("Opacity", t => Math.Clamp(face.BowlLight(LiftAt(t) * v.Tilt, dishCentre).Rake / restRake * 0.85, 0.25, 1)));
        return s.ToString();
    }
    // The face's top side faces the camera while its normal does; when the face tips past edge-on, the
    // top side is hidden and its underside shows.
    string FrontFrames() => NumberFrames("Opacity", t => face.NormalAt(LiftAt(t) * v.Tilt).Z > 0 ? 1 : 0);

    // The rune flares as its face lifts.
    string Flare() => NumberFrames("Opacity", t => 0.7 + 0.3 * LiftAt(t));
    string Start(string key) => "<b:Interaction.Triggers><b:EventTrigger EventName=\"Loaded\"><b:ControlStoryboardAction Storyboard=\"{StaticResource " + key + "}\"/></b:EventTrigger></b:Interaction.Triggers>";
    var data = Dished(c, ctrl);
    var n = face.Name;
    var center = Inv($"CenterX=\"{gx:0.##}\" CenterY=\"{gy:0.##}\"");
    // The rune is carved into the face: a wide stroke for the groove's walls, darker than the face, and
    // in it a narrower one for the groove's floor in the rune's colour - burning in the prism - which
    // flares as the face lifts and the core's light floods the groove.
    var grooveWall = Blend(Lit(v, -1), "#000000", 0.45);
    var runeXaml = rune.Length == 0 ? "" : Inv($"""
                                    <Path Data="{rune}" Stroke="{grooveWall}" StrokeThickness="{runeWidth * 1.55:0.##}" StrokeStartLineCap="Round" StrokeEndLineCap="Round" StrokeLineJoin="Round"/>
                                    <Path Data="{rune}" Stroke="{v.Rune}" StrokeThickness="{runeWidth * 0.75:0.##}" StrokeStartLineCap="Round" StrokeEndLineCap="Round" StrokeLineJoin="Round" Opacity="0.7">
                                        <Path.Resources><Storyboard x:Key="D20LI_{n}_Flare">{Flare()}</Storyboard></Path.Resources>
                                        {Start($"D20LI_{n}_Flare")}
                                    </Path>

""");
    // The walls: each the same four transforms about its own centroid around one Path, the quad. Its
    // tone: its own normal against the light, from the variant's dark side, warmed a little by the
    // core's light, which reaches it as the face lifts.
    var glow = "#" + v.Glow[2][3..];
    var glowCore = "#" + v.Glow[1][3..];
    var wallsXaml = string.Concat(walls.Select((w, i) =>
    {
        var wc = Inv($"CenterX=\"{w.Centre.X:0.##}\" CenterY=\"{w.Centre.Y:0.##}\"");
        var tone = Blend(Lit(v, Die.Face.ShadeOf(w.Normal) * 0.8 - 0.45), glow, 0.18);
        // The core's light on the wall: the more it faces the die's centre and the higher the face is
        // lifted (the wider the cavity opens), the more it glows.
        var received = light[(face.Name, i)];
        var q = w.Quad;
        var id = $"D20LI_{n}_W{i}";
        return Inv($"""
                    <Grid>
                        <Grid.RenderTransform><TranslateTransform X="0" Y="0"/></Grid.RenderTransform>
                        <Grid.Resources><Storyboard x:Key="{id}_Move">{Doubles("(UIElement.RenderTransform).(TranslateTransform.X)", z => z.X, w.Poses)}{Doubles("(UIElement.RenderTransform).(TranslateTransform.Y)", z => z.Y, w.Poses)}</Storyboard></Grid.Resources>
                        {Start($"{id}_Move")}
                        <Grid>
                            <Grid.RenderTransform><RotateTransform {wc} Angle="0"/></Grid.RenderTransform>
                            <Grid.Resources><Storyboard x:Key="{id}_Turn">{Doubles("(UIElement.RenderTransform).(RotateTransform.Angle)", z => z.Angle, w.Poses)}</Storyboard></Grid.Resources>
                            {Start($"{id}_Turn")}
                            <Grid>
                                <Grid.RenderTransform><SkewTransform {wc} AngleX="0"/></Grid.RenderTransform>
                                <Grid.Resources><Storyboard x:Key="{id}_Skew">{Doubles("(UIElement.RenderTransform).(SkewTransform.AngleX)", z => z.Skew, w.Poses)}</Storyboard></Grid.Resources>
                                {Start($"{id}_Skew")}
                                <Grid>
                                    <Grid.RenderTransform><ScaleTransform {wc} ScaleX="1" ScaleY="1"/></Grid.RenderTransform>
                                    <Grid.Resources><Storyboard x:Key="{id}_Scale">{Doubles("(UIElement.RenderTransform).(ScaleTransform.ScaleX)", z => z.ScaleX, w.Poses)}{Doubles("(UIElement.RenderTransform).(ScaleTransform.ScaleY)", z => z.ScaleY, w.Poses)}</Storyboard></Grid.Resources>
                                    {Start($"{id}_Scale")}
                                    <Path Data="M{q[0].X:0.##},{q[0].Y:0.##} Q{w.Front.X:0.##},{w.Front.Y:0.##} {q[1].X:0.##},{q[1].Y:0.##} L{q[2].X:0.##},{q[2].Y:0.##} Q{w.Back.X:0.##},{w.Back.Y:0.##} {q[3].X:0.##},{q[3].Y:0.##} Z" Stroke="{"{"}Binding Fill, RelativeSource={"{"}RelativeSource Self{"}"}{"}"}" StrokeThickness="0.4" StrokeLineJoin="Round">
                                        <Path.Fill><SolidColorBrush Color="{tone}"/></Path.Fill>
                                        <Path.Resources><Storyboard x:Key="{id}_Glow">{TracedFrames(received, x => Blend(tone, glowCore, Math.Min(1, x * 2.2)))}</Storyboard></Path.Resources>
                                        {Start($"{id}_Glow")}
                                    </Path>
                                </Grid>
                            </Grid>
                        </Grid>
                    </Grid>

""");
    }));
    return wallsXaml + Inv($"""
                    <Grid x:Name="D20LI_{n}_Move">
                        <Grid.RenderTransform><TranslateTransform X="0" Y="0"/></Grid.RenderTransform>
                        <Grid.Resources><Storyboard x:Key="D20LI_{n}_MoveSb">{Doubles("(UIElement.RenderTransform).(TranslateTransform.X)", q => q.X)}{Doubles("(UIElement.RenderTransform).(TranslateTransform.Y)", q => q.Y)}</Storyboard></Grid.Resources>
                        {Start($"D20LI_{n}_MoveSb")}
                        <Grid>
                            <Grid.RenderTransform><RotateTransform {center} Angle="0"/></Grid.RenderTransform>
                            <Grid.Resources><Storyboard x:Key="D20LI_{n}_TurnSb">{Doubles("(UIElement.RenderTransform).(RotateTransform.Angle)", q => q.Angle)}</Storyboard></Grid.Resources>
                            {Start($"D20LI_{n}_TurnSb")}
                            <Grid>
                                <Grid.RenderTransform><SkewTransform {center} AngleX="0"/></Grid.RenderTransform>
                                <Grid.Resources><Storyboard x:Key="D20LI_{n}_SkewSb">{Doubles("(UIElement.RenderTransform).(SkewTransform.AngleX)", q => q.Skew)}</Storyboard></Grid.Resources>
                                {Start($"D20LI_{n}_SkewSb")}
                                <Grid>
                                    <Grid.RenderTransform><ScaleTransform {center} ScaleX="1" ScaleY="1"/></Grid.RenderTransform>
                                    <Grid.Resources><Storyboard x:Key="D20LI_{n}_ScaleSb">{Doubles("(UIElement.RenderTransform).(ScaleTransform.ScaleX)", q => q.ScaleX)}{Doubles("(UIElement.RenderTransform).(ScaleTransform.ScaleY)", q => q.ScaleY)}</Storyboard></Grid.Resources>
                                    {Start($"D20LI_{n}_ScaleSb")}
                                    <!-- the underside, facing the core inside: brightly lit by it, seen only when the
                                         face tips past edge-on and its top side is hidden -->
                                    <Path Data="{data}" Fill="{Blend(glowCore, "#FFFFFF", 0.25)}"/>
                                    <Grid>
                                        <Grid.Resources><Storyboard x:Key="D20LI_{n}_Front">{FrontFrames()}</Storyboard></Grid.Resources>
                                        {Start($"D20LI_{n}_Front")}
                                    <Path x:Name="D20LI_{n}" Data="{data}">
                                        <Path.Fill><SolidColorBrush Color="{FaceTone(0)}"/></Path.Fill>
                                        <Path.Resources><Storyboard x:Key="D20LI_{n}_Light">{Colours()}</Storyboard></Path.Resources>
                                        {Start($"D20LI_{n}_Light")}
                                    </Path>
                                    <Path Data="{data}" Opacity="0.85">
                                        <Path.Fill>{bowlLight}</Path.Fill>
                                        <Path.Resources><Storyboard x:Key="D20LI_{n}_Bowl">{BowlFrames()}</Storyboard></Path.Resources>
                                        {Start($"D20LI_{n}_Bowl")}
                                    </Path>
                                    <Path Data="{data}"><Path.Fill>{bowlDepth}</Path.Fill></Path>
                                    <Path Data="{ornament}" Stroke="{v.Ornament}" StrokeThickness="1.4" StrokeLineJoin="Round"/>
{runeXaml}                                    </Grid>
                                </Grid>
                            </Grid>
                        </Grid>
                    </Grid>

""");
}

// A face's tone from its shade: -1 deep in shadow .. +1 full in the light (0 is the base colour).
static string Lit(Variant v, double shade) => Tone(v, Math.Clamp(shade, -1, 1) * v.Swing * 4);

// Between two colours: share t of the way from a to b.
static string Blend(string a, string b, double t)
{
    var (x, y) = (Rgb(a), Rgb(b));
    int Mix(int i) => (int)Math.Round(x[i] + (y[i] - x[i]) * t);
    return $"#{Mix(0):X2}{Mix(1):X2}{Mix(2):X2}";
}

// A facet's tone: the base colour moved towards the variant's light (k > 0) or dark (k < 0).
static string Tone(Variant v, double k)
{
    var (b, l, d) = (Rgb(v.Base), Rgb(v.Light), Rgb(v.Dark));
    var to = k >= 0 ? l : d;
    var t = Math.Abs(k);
    int Mix(int i) => (int)Math.Round(b[i] + (to[i] - b[i]) * t);
    return $"#{Mix(0):X2}{Mix(1):X2}{Mix(2):X2}";
}

static int[] Rgb(string hex) => [Convert.ToInt32(hex[1..3], 16), Convert.ToInt32(hex[3..5], 16), Convert.ToInt32(hex[5..7], 16)];

// A claw at each of the die's six outer corners: a long middle prong along the line from the centre,
// two short ones at 38 degrees to either side, all rooted just inside the corner.
static string Spikes()
{
    var s = new StringBuilder();
    foreach (var (x, y) in Die.Outline)
    {
        var (dx, dy) = Unit(x - 50, y - 50);
        var (px, py) = (-dy, dx);
        Tri(s, (x - dx * 2 + px * 3.2, y - dy * 2 + py * 3.2), (x + dx * 16, y + dy * 16), (x - dx * 2 - px * 3.2, y - dy * 2 - py * 3.2));
        foreach (var side in new[] { 1.0, -1.0 })
        {
            var (rx, ry) = Rotate(dx, dy, side * 38);
            Tri(s, (x - dx * 1 + px * side * 0.6, y - dy * 1 + py * side * 0.6),
                   (x + rx * 10, y + ry * 10),
                   (x - dx * 0.5 + px * side * 4.6, y - dy * 0.5 + py * side * 4.6));
        }
    }
    return s.ToString().Trim();
}

// A small glowing diamond where the facets meet inside the die (the face's corners).
static string Nodes()
{
    var s = new StringBuilder();
    foreach (var (x, y) in Die.Faces.First(f => f.Name == "F10").Rest)
        s.Append(Inv($"M{x:0.##},{y - 2.6:0.##} L{x + 2:0.##},{y:0.##} L{x:0.##},{y + 2.6:0.##} L{x - 2:0.##},{y:0.##} Z "));
    return s.ToString().Trim();
}

// Thin wedges from the centre out to radius 62 (inside the 128-unit box), at the given angles (degrees, 0 = up, clockwise),
// each `half` degrees to either side of its line.
static string Rays(int[] angles, double half)
{
    var s = new StringBuilder();
    foreach (var a in angles)
    {
        var (x1, y1) = Polar(a - half, 62);
        var (x2, y2) = Polar(a + half, 62);
        s.Append(Inv($"M50,50 L{x1:0.##},{y1:0.##} L{x2:0.##},{y2:0.##} Z "));
    }
    return s.ToString().Trim();
}

static (double, double) Polar(double degrees, double r)
{
    var t = degrees * Math.PI / 180;
    return (50 + Math.Sin(t) * r, 50 - Math.Cos(t) * r);
}

static (double, double) Unit(double x, double y) { var l = Math.Sqrt(x * x + y * y); return (x / l, y / l); }

static (double, double) Rotate(double x, double y, double degrees)
{
    var t = degrees * Math.PI / 180;
    return (x * Math.Cos(t) - y * Math.Sin(t), x * Math.Sin(t) + y * Math.Cos(t));
}

static void Tri(StringBuilder s, (double X, double Y) a, (double X, double Y) b, (double X, double Y) c) =>
    s.Append(Inv($"M{a.X:0.##},{a.Y:0.##} L{b.X:0.##},{b.Y:0.##} L{c.X:0.##},{c.Y:0.##} Z "));

static string Inv(FormattableString f) => f.ToString(CultureInfo.InvariantCulture);

static string Num(double d) => d.ToString(CultureInfo.InvariantCulture);

static string Fill(string template, Dictionary<string, string> tokens)
{
    foreach (var (k, value) in tokens) template = template.Replace("{{" + k + "}}", value);
    var left = template.IndexOf("{{", StringComparison.Ordinal);
    if (left >= 0) throw new InvalidOperationException("a token has no value: " + template.Substring(left, Math.Min(40, template.Length - left)));
    return template;
}

static void Pack(string source, string pak)
{
    var build = new PackageBuildData
    {
        Version = PackageVersion.V18,
        Compression = CompressionMethod.LZ4,
        CompressionLevel = LSCompressionLevel.Fast,
        Priority = 0,
        Hash = false,
    };
    foreach (var file in Directory.EnumerateFiles(source, "*", SearchOption.AllDirectories).Order(StringComparer.Ordinal))
    {
        var name = Path.GetRelativePath(source, file).Replace('\\', '/');
        if (name.Split('/').Any(part => part.StartsWith('.'))) continue;
        build.Files.Add(PackageBuildInputFile.CreateFromFilesystem(file, name));
    }
    Directory.CreateDirectory(Path.GetDirectoryName(pak)!);
    if (File.Exists(pak)) File.Delete(pak);
    using (var writer = PackageWriterFactory.Create(build, pak)) writer.Write();
    Console.WriteLine($"{pak} ({new FileInfo(pak).Length} bytes, {build.Files.Count} files)");
}

// The die in 3D: a regular icosahedron turned with one face to the camera, seen in perspective from a
// camera five die-radii away, scaled so its outline (a hexagon) reaches 46 units from the centre of
// the 100-unit box. 3D: x right, y up, z towards the camera; 2D: x right, y down. Ten faces look at
// the camera: the face in the middle, the three around it and six at the rim.
static class Die
{
    const double Distance = 230;                                     // the camera, on the z axis
    static readonly (double X, double Y, double Z) Light = Unit3((-0.45, 0.55, 0.7));   // top left front
    public static (double X, double Y, double Z) LightDirection => Light;

    // A face's projection changed from its rest: translation, rotation, skew and scale.
    public record Pose(double X, double Y, double Angle, double Skew, double ScaleX, double ScaleY)
    {
        public static readonly Pose Rest = new(0, 0, 0, 0, 1, 1);
    }

    public sealed class Face
    {
        public required string Name;
        public required (double X, double Y, double Z)[] Corners;    // 3D, at rest
        public required (double X, double Y, double Z) Normal;
        public required (double X, double Y, double Z) Axis;         // its own axis to tip about, in its plane
        public required (double X, double Y)[] Rest;                 // projected, at rest
        public double Depth => Corners.Average(c => c.Z);

        // The face lifted `lift` units out along its normal and tipped `tilt` degrees about its axis,
        // as the affine change of its projection: translation, rotation, skew and scale about its
        // projected centroid at rest.
        public Pose At(double lift, double tilt) => Track(Corners, lift, tilt);

        // Any three points riding rigidly with the face (its corners, or three corners of one of its
        // side walls), as the affine change of their projection about their projected centroid at
        // rest. For a wall, a thin quad, the fourth corner follows the same map up to a fraction of a
        // unit.
        public Pose Track((double X, double Y, double Z)[] points, double lift, double tilt)
        {
            var centre = (X: Corners.Average(c => c.X), Y: Corners.Average(c => c.Y), Z: Corners.Average(c => c.Z));
            var Rest = points.Select(Project).ToArray();
            var moved = points.Select(c => Add(Add(Turn(Sub(c, centre), Axis, tilt), centre), Mul(Normal, lift))).ToArray();
            var now = moved.Select(Project).ToArray();
            // M maps the rest triangle's edges onto the current ones.
            var (p1, p2) = (Sub2(Rest[1], Rest[0]), Sub2(Rest[2], Rest[0]));
            var (q1, q2) = (Sub2(now[1], now[0]), Sub2(now[2], now[0]));
            var det = p1.X * p2.Y - p2.X * p1.Y;
            double m11 = (q1.X * p2.Y - q2.X * p1.Y) / det, m12 = (q2.X * p1.X - q1.X * p2.X) / det;
            double m21 = (q1.Y * p2.Y - q2.Y * p1.Y) / det, m22 = (q2.Y * p1.X - q1.Y * p2.X) / det;
            // M = rotation * skew * scale: QR of M.
            var sx = Math.Sqrt(m11 * m11 + m21 * m21);
            var angle = Math.Atan2(m21, m11);
            var (cos, sin) = (Math.Cos(angle), Math.Sin(angle));
            var b = cos * m12 + sin * m22;
            var sy = -sin * m12 + cos * m22;
            var (cx, cy) = (Rest.Average(r => r.X), Rest.Average(r => r.Y));
            var (nx, ny) = (now.Average(r => r.X), now.Average(r => r.Y));
            return new Pose(nx - cx, ny - cy, angle * 180 / Math.PI, Math.Atan(b / sy) * 180 / Math.PI, sx, sy);
        }

        // The face's thickness: its three side walls, each the quad between one of its edges and the
        // same edge `h` units further in along its normal, with the wall's outward normal. Hidden in
        // the die at rest, a wall shows as its face lifts and tips.
        public IEnumerable<((double X, double Y, double Z)[] Quad, (double X, double Y, double Z) Normal)> Walls(double h)
        {
            var centre = (X: Corners.Average(c => c.X), Y: Corners.Average(c => c.Y), Z: Corners.Average(c => c.Z));
            for (var i = 0; i < 3; i++)
            {
                var (a, b) = (Corners[i], Corners[(i + 1) % 3]);
                var inward = Mul(Normal, -h);
                var n = Unit3(Cross(Sub(b, a), Normal));
                if (Dot(n, Sub(a, centre)) < 0) n = Mul(n, -1);
                yield return ([a, b, Add(b, inward), Add(a, inward)], n);
            }
        }

        // A wall's light at rest: its normal against the light.
        public static double ShadeOf((double X, double Y, double Z) n) =>
            Math.Clamp((n.X * Light.X + n.Y * Light.Y + n.Z * Light.Z - 0.2) * 1.4, -1, 1);

        public (double X, double Y) Flat((double X, double Y, double Z) p) => Project(p);

        // The bottom of the face's dish: its centre sunk `depth` units in along its normal.
        public (double X, double Y, double Z) DishCentre(double depth)
        {
            var g = (X: Corners.Average(c => c.X), Y: Corners.Average(c => c.Y), Z: Corners.Average(c => c.Z));
            return Sub(g, Mul(Normal, depth));
        }

        // A point riding with the face, lifted `lift` and tipped `tilt` degrees.
        public (double X, double Y, double Z) Move((double X, double Y, double Z) point, double lift, double tilt)
        {
            var centre = (X: Corners.Average(c => c.X), Y: Corners.Average(c => c.Y), Z: Corners.Average(c => c.Z));
            return Add(Add(Turn(Sub(point, centre), Axis, tilt), centre), Mul(Normal, lift));
        }

        // Any direction turned with the face tipped `tilt` degrees.
        public (double X, double Y, double Z) TurnWith((double X, double Y, double Z) direction, double tilt) => Turn(direction, Axis, tilt);

        // The face's normal with the face tipped `tilt` degrees.
        public (double X, double Y, double Z) NormalAt(double tilt) => Turn(Normal, Axis, tilt);

        // The light across the face's bowl with the face tipped `tilt` degrees: the light's direction in
        // the face's plane, turned back into the face's frame at rest and projected there (a unit 2D
        // direction, from the bowl's centre towards the light), and how strongly it rakes the face
        // (the length of that in-plane part: 0 straight on, 1 grazing).
        public ((double X, double Y) Towards, double Rake) BowlLight(double tilt, (double X, double Y, double Z) at)
        {
            var n = NormalAt(tilt);
            var inPlane = Sub(Light, Mul(n, Dot(Light, n)));
            var rake = Math.Sqrt(Dot(inPlane, inPlane));
            var back = Turn(inPlane, Axis, -tilt);
            var (p, q) = (Project(at), Project(Add(at, Mul(Unit3(back), 4))));
            var (dx, dy) = (q.X - p.X, q.Y - p.Y);
            var l = Math.Sqrt(dx * dx + dy * dy);
            return (l < 1e-9 ? (0, 0) : (dx / l, dy / l), rake);
        }

        // A slope's light with the face tipped `tilt` degrees: its normal, turned with the face, against the light.
        public double ShadeOf((double X, double Y, double Z) normal, double tilt)
        {
            var n = Turn(normal, Axis, tilt);
            return Math.Clamp((n.X * Light.X + n.Y * Light.Y + n.Z * Light.Z - 0.55) * 1.6, -1, 1);
        }
    }

    public static Face[] Faces = [];
    public static ((double X, double Y, double Z)[] Corners, (double X, double Y, double Z) Normal)[] Hidden = [];
    public static (double X, double Y)[] Outline = [];               // the hexagon, clockwise from the top
    static double scale = 1;

    // Builds the die; names its faces after the nearest of the given facets (by centroid).
    public static void Build(IEnumerable<Facet> names)
    {
        var phi = (1 + Math.Sqrt(5)) / 2;
        var v = new List<(double X, double Y, double Z)>();
        foreach (var a in new[] { -1.0, 1.0 })
            foreach (var b in new[] { -phi, phi })
            {
                v.Add((0, a, b)); v.Add((a, b, 0)); v.Add((b, 0, a));
            }
        var faces = new List<(double X, double Y, double Z)[]>();
        for (var i = 0; i < 12; i++)
            for (var j = i + 1; j < 12; j++)
                for (var k = j + 1; k < 12; k++)
                    if (Near(Dist(v[i], v[j]), 2) && Near(Dist(v[j], v[k]), 2) && Near(Dist(v[i], v[k]), 2))
                    {
                        var f = new[] { v[i], v[j], v[k] };
                        if (Dot(Cross(Sub(f[1], f[0]), Sub(f[2], f[0])), Centre(f)) < 0) (f[1], f[2]) = (f[2], f[1]);
                        faces.Add(f);
                    }
        // Turn the first face to the camera, then about z so a corner of the outline points straight up.
        var n0 = Unit3(Centre(faces[0]));
        var axis = Cross(n0, (0, 0, 1));
        var turnToCamera = Math.Acos(Math.Clamp(n0.Z, -1, 1)) * 180 / Math.PI;
        v = v.Select(p => Turn(p, Unit3(axis), turnToCamera)).ToList();
        faces = faces.Select(f => f.Select(p => Turn(p, Unit3(axis), turnToCamera)).ToArray()).ToList();
        var rim = v.OrderByDescending(p => p.X * p.X + p.Y * p.Y).ThenByDescending(p => p.Z).First();
        var spin = 90 - Math.Atan2(rim.Y, rim.X) * 180 / Math.PI + 180;   // + half a turn: the middle face points up
        v = v.Select(p => Turn(p, (0, 0, 1), spin)).ToList();
        faces = faces.Select(f => f.Select(p => Turn(p, (0, 0, 1), spin)).ToArray()).ToList();
        var visible = faces.Where(f => Unit3(Centre(f)).Z > 0.05).ToList();

        // Scale so the projected outline reaches 46 units (a few passes: perspective is not linear).
        scale = 1;
        for (var pass = 0; pass < 6; pass++)
        {
            var reach = visible.SelectMany(f => f).Select(p => Project(Mul(p, scale))).Max(q => Math.Sqrt((q.X - 50) * (q.X - 50) + (q.Y - 50) * (q.Y - 50)));
            scale *= 46 / reach;
        }
        Hidden = faces.Where(f => Unit3(Centre(f)).Z <= 0.05)
            .Select(f => (f.Select(p => Mul(p, scale)).ToArray(), Unit3(Centre(f)))).ToArray();
        // Each face takes the name of the nearest facet still free, closest pairs first.
        var oldCentroids = names.Select(n => (n.Name, X: n.Corners.Average(c => c.X), Y: n.Corners.Average(c => c.Y))).ToList();
        var centroids = visible.Select(f => f.Select(p => Project(Mul(p, scale))).ToArray()).Select(r => (X: r.Average(q => q.X), Y: r.Average(q => q.Y))).ToList();
        var naming = new Dictionary<int, string>();
        foreach (var (i, name, _) in centroids.SelectMany((g, i) => oldCentroids.Select(o => (i, o.Name, d: (o.X - g.X) * (o.X - g.X) + (o.Y - g.Y) * (o.Y - g.Y)))).OrderBy(x => x.d))
            if (!naming.ContainsKey(i) && !naming.ContainsValue(name)) naming[i] = name;
        Faces = visible.Select((f, i) =>
        {
            var corners = f.Select(p => Mul(p, scale)).ToArray();
            var rest = corners.Select(Project).ToArray();
            var name = naming[i];
            var normal = Unit3(Centre(f));
            // Its own tipping axis: in its plane, at an angle of its own (from its name).
            var u = Unit3(Sub(corners[1], corners[0]));
            var w = Cross(normal, u);
            var a = name.Sum(ch => ch * 37) % 180 * Math.PI / 180;
            return new Face { Name = name, Corners = corners, Normal = normal, Axis = Add(Mul(u, Math.Cos(a)), Mul(w, Math.Sin(a))), Rest = rest };
        }).ToArray();

        // The outline: the convex hull of the visible corners, clockwise on screen from the top.
        var points = Faces.SelectMany(f => f.Rest).Select(p => (X: Math.Round(p.X, 3), Y: Math.Round(p.Y, 3))).Distinct().ToList();
        Outline = Hull(points).OrderBy(p => (Math.Atan2(p.X - 50, -(p.Y - 50)) + 2 * Math.PI) % (2 * Math.PI)).ToArray();
    }

    public static (double X, double Y) Project((double X, double Y, double Z) p)
    {
        var f = Distance / (Distance - p.Z);
        return (50 + p.X * f, 50 - p.Y * f);
    }

    static List<(double X, double Y)> Hull(List<(double X, double Y)> pts)
    {
        var s = pts.OrderBy(p => p.X).ThenBy(p => p.Y).ToList();
        double Cr((double X, double Y) o, (double X, double Y) a, (double X, double Y) b) => (a.X - o.X) * (b.Y - o.Y) - (a.Y - o.Y) * (b.X - o.X);
        var h = new List<(double X, double Y)>();
        foreach (var pass in new[] { s, Enumerable.Reverse(s).ToList() })
        {
            var start = h.Count;
            foreach (var p in pass)
            {
                while (h.Count >= start + 2 && Cr(h[^2], h[^1], p) <= 1e-9) h.RemoveAt(h.Count - 1);
                h.Add(p);
            }
            h.RemoveAt(h.Count - 1);
        }
        return h;
    }

    static (double X, double Y, double Z) Centre((double X, double Y, double Z)[] f) => (f.Average(p => p.X), f.Average(p => p.Y), f.Average(p => p.Z));
    static bool Near(double a, double b) => Math.Abs(a - b) < 1e-6;
    static double Dist((double X, double Y, double Z) a, (double X, double Y, double Z) b) => Math.Sqrt(Dot(Sub(a, b), Sub(a, b)));
    static double Dot((double X, double Y, double Z) a, (double X, double Y, double Z) b) => a.X * b.X + a.Y * b.Y + a.Z * b.Z;
    static (double X, double Y, double Z) Cross((double X, double Y, double Z) a, (double X, double Y, double Z) b) => (a.Y * b.Z - a.Z * b.Y, a.Z * b.X - a.X * b.Z, a.X * b.Y - a.Y * b.X);
    static (double X, double Y, double Z) Sub((double X, double Y, double Z) a, (double X, double Y, double Z) b) => (a.X - b.X, a.Y - b.Y, a.Z - b.Z);
    static (double X, double Y, double Z) Add((double X, double Y, double Z) a, (double X, double Y, double Z) b) => (a.X + b.X, a.Y + b.Y, a.Z + b.Z);
    static (double X, double Y, double Z) Mul((double X, double Y, double Z) a, double k) => (a.X * k, a.Y * k, a.Z * k);
    static (double X, double Y) Sub2((double X, double Y) a, (double X, double Y) b) => (a.X - b.X, a.Y - b.Y);
    static (double X, double Y, double Z) Unit3((double X, double Y, double Z) a) { var l = Math.Sqrt(Dot(a, a)); return l < 1e-12 ? (1, 0, 0) : Mul(a, 1 / l); }

    // p turned by `degrees` about the unit axis k (Rodrigues).
    static (double X, double Y, double Z) Turn((double X, double Y, double Z) p, (double X, double Y, double Z) k, double degrees)
    {
        var t = degrees * Math.PI / 180;
        var (c, s) = (Math.Cos(t), Math.Sin(t));
        return Add(Add(Mul(p, c), Mul(Cross(k, p), s)), Mul(k, Dot(k, p) * (1 - c)));
    }
}

// The die's motion over its 12 s cycle, and the core's light on the faces' walls.
static class Trace
{
    public const double Step = 0.1, Cycle = 12;

    // How long a lift takes, out and back.
    public static double Move(Variant v) => v.Calm ? 2.0 : 0.95;

    // The lift over a move: 0 at rest, 1 fully out. A straining die lifts fast, hangs, drops back and
    // bounces once; a calm one swells out and back slowly.
    public static double Curve(Variant v, double u)
    {
        static double Smooth(double x) => x * x * (3 - 2 * x);
        var move = Move(v);
        return v.Calm
            ? Math.Sin(Math.PI * u / move) * Math.Sin(Math.PI * u / move)
            : u < 0.2 ? 1 - Math.Pow(1 - u / 0.2, 3)
            : u < 0.4 ? 1 - 0.12 * Smooth((u - 0.2) / 0.2)
            : u < 0.75 ? 0.88 * (1 - Smooth((u - 0.4) / 0.35))
            : u < 0.95 ? 0.07 * Math.Sin(Math.PI * (u - 0.75) / 0.2)
            : 0;
    }

    // A face's lift at time T of the cycle, in its steady rhythm.
    public static double LiftAt(Variant v, Facet s, double T)
    {
        var p = v.Calm ? s.CalmPeriod : s.Period;
        var tau = ((T - s.Begin) % p + p) % p;
        var k0 = p - Move(v);
        return tau < k0 ? 0 : Curve(v, Math.Min(tau - k0, Move(v)));
    }

    // The core's light, ray-traced: for every face and wall, the light the wall receives at each step
    // of the cycle (0..1). A light sits at the die's centre. At every tenth of a second the whole die is
    // posed - each face where its own lift puts it - as ten slabs (top, underside and three walls each),
    // and from the light a ray goes to each of five points on every wall. A ray that meets another slab
    // on its way is blocked; one that arrives counts by the cosine between the wall and the light. So a
    // wall glows only while a gap actually lets the light through to it - its own face's, or a
    // neighbour's lifting beside it.
    public static Dictionary<(string Face, int Wall), double[]> WallLight(Variant v, Die.Face[] faces, Facet[] specs, double thickness)
    {
        var frames = (int)Math.Round(Cycle / Step);
        var result = new Dictionary<(string, int), double[]>();
        var walls = faces.ToDictionary(f => f.Name, f => f.Walls(thickness).ToArray());
        foreach (var f in faces) for (var w = 0; w < 3; w++) result[(f.Name, w)] = new double[frames + 1];
        for (var k = 0; k <= frames; k++)
        {
            var T = k * Step;
            // Pose every slab: its triangles in 3D, tagged with their face and wall (-1 top, -2 underside).
            var tris = new List<(string Face, int Wall, (double X, double Y, double Z) A, (double X, double Y, double Z) B, (double X, double Y, double Z) C)>();
            var posed = new Dictionary<string, (Die.Face Face, double Lift, double Tilt)>();
            foreach (var f in faces)
            {
                var spec = specs.First(s => s.Name == f.Name);
                var l = LiftAt(v, spec, T);
                var (lift, tilt) = (l * v.Lift, l * v.Tilt);
                posed[f.Name] = (f, lift, tilt);
                var top = f.Corners.Select(c => f.Move(c, lift, tilt)).ToArray();
                var under = f.Corners.Select(c => f.Move((c.X - f.Normal.X * thickness, c.Y - f.Normal.Y * thickness, c.Z - f.Normal.Z * thickness), lift, tilt)).ToArray();
                tris.Add((f.Name, -1, top[0], top[1], top[2]));
                tris.Add((f.Name, -2, under[0], under[1], under[2]));
                for (var w = 0; w < 3; w++)
                {
                    var q = walls[f.Name][w].Quad.Select(c => f.Move(c, lift, tilt)).ToArray();
                    tris.Add((f.Name, w, q[0], q[1], q[2]));
                    tris.Add((f.Name, w, q[0], q[2], q[3]));
                }
            }
            foreach (var f in faces)
            {
                var (_, lift, tilt) = posed[f.Name];
                for (var w = 0; w < 3; w++)
                {
                    var wall = walls[f.Name][w];
                    var q = wall.Quad.Select(c => f.Move(c, lift, tilt)).ToArray();
                    var normal = f.TurnWith(wall.Normal, tilt);
                    var centre = (X: q.Average(c => c.X), Y: q.Average(c => c.Y), Z: q.Average(c => c.Z));
                    var samples = new[] { centre }.Concat(q.Select(c => (X: centre.X + (c.X - centre.X) * 0.6, Y: centre.Y + (c.Y - centre.Y) * 0.6, Z: centre.Z + (c.Z - centre.Z) * 0.6))).ToArray();
                    var sum = 0.0;
                    foreach (var s in samples)
                    {
                        var length = Math.Sqrt(s.X * s.X + s.Y * s.Y + s.Z * s.Z);
                        var cos = -(normal.X * s.X + normal.Y * s.Y + normal.Z * s.Z) / length;
                        if (cos <= 0) continue;
                        var blocked = tris.Any(t => !(t.Face == f.Name && t.Wall == w) && Hits(s, t.A, t.B, t.C));
                        if (!blocked) sum += cos;
                    }
                    result[(f.Name, w)][k] = sum / samples.Length;
                }
            }
        }
        return result;
    }

    // Does the ray from the centre (0,0,0) to `to` cross the triangle on its way (Moller-Trumbore)?
    static bool Hits((double X, double Y, double Z) to, (double X, double Y, double Z) a, (double X, double Y, double Z) b, (double X, double Y, double Z) c)
    {
        var (e1x, e1y, e1z) = (b.X - a.X, b.Y - a.Y, b.Z - a.Z);
        var (e2x, e2y, e2z) = (c.X - a.X, c.Y - a.Y, c.Z - a.Z);
        var (px, py, pz) = (to.Y * e2z - to.Z * e2y, to.Z * e2x - to.X * e2z, to.X * e2y - to.Y * e2x);
        var det = e1x * px + e1y * py + e1z * pz;
        if (Math.Abs(det) < 1e-12) return false;
        var inv = 1 / det;
        var (sx, sy, sz) = (-a.X, -a.Y, -a.Z);
        var u = (sx * px + sy * py + sz * pz) * inv;
        if (u < 0 || u > 1) return false;
        var (qx, qy, qz) = (sy * e1z - sz * e1y, sz * e1x - sx * e1z, sx * e1y - sy * e1x);
        var w = (to.X * qx + to.Y * qy + to.Z * qz) * inv;
        if (w < 0 || u + w > 1) return false;
        var t = (e2x * qx + e2y * qy + e2z * qz) * inv;
        return t > 1e-4 && t < 0.995;
    }
}

record Facet(string Name, (double X, double Y)[] Corners, double Period, double Begin, double CalmPeriod);

record Variant(string Id, string Name, string About, string Base, string Light, string Dark, double Swing,
    string[] Glow, string[] Rays, string HaloColor, double HaloBlur, double HaloLow,
    string[] Spike, string SpikeGlow, string Node, string Rune, string RuneGlow, string Ornament,
    double Lift, double Tilt, bool Calm, bool Sparks, bool Glint);
