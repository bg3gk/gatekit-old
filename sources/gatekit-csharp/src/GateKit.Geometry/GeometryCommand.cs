using System.Numerics;
using System.Text.Json;
using System.CommandLine;
using GateKit.Home;
using GateKit.GameData;
namespace Geometry;

public static class GeometryCommand
{
    public static Command CreateCommand()
    {
        var inputs = new Argument<string[]>("arguments") { Arity = ArgumentArity.OneOrMore };
        var cache = new Option<string?>("--cache") { Description = "Directory containing locally converted <UUID>.dae assets" };
        var converter = new Option<string?>("--converter") { Description = "GR2-to-Collada Divine executable for uncached assets" };
        var runtime = new Option<string?>("--converter-runtime") { Description = "DOTNET_ROOT for the converter process only" };
        var database = new Option<string?>("--index") { Description = "Game index, defaults to GateKit data paths" };
        var data = new Option<string?>("--data") { Description = "Game Data directory" };
        var profile = new Option<string?>("--profile") { Description = "Optional review case rules, fit targets and slot colours" };
        var cmd = new Command("geometry", "Inspect authored meshes in a captured actor pose, or measure native frame detail") { inputs, cache, converter, runtime, database, data, profile };
        cmd.SetAction(p => Run(p.GetValue(inputs)!, p.GetValue(cache), p.GetValue(converter), p.GetValue(runtime), p.GetValue(database), p.GetValue(data), p.GetValue(profile))); return cmd;
    }
    static void Run(string[] args, string? cachePath, string? converter, string? runtime, string? database, string? dataPath, string? profileFile)
    {
        var profile = profileFile == null ? JsonSerializer.SerializeToElement(new { }) : JsonDocument.Parse(File.ReadAllText(profileFile)).RootElement;

        if (args.Length == 5 && args[0] == "compare-regions") { FrameComparison.Compare(args[1], args[2], args[3], args[4]); return; }
        if (args.Length == 4 && args[0] == "roster") { SocketFit.Roster(args[1], args[2], args[3]); return; }
        if (args.Length == 5 && args[0] == "assets") { AssetSurvey.List(args[1], args[2], args[3], args[4]); return; }
        if (args.Length == 4 && args[0] == "animation-keys") { AnimationKeys.Write(args[1], args[2], args[3]); return; }
        if (args.Length == 3 && args[0] == "sheet") { Pictures.Sheet(args[1], args[2]); return; }
        if (args.Length == 3 && args[0] == "silhouette") { Pictures.Silhouette(args[1], args[2]); return; }
        if (args.Length == 4 && args[0] == "collect") { CaptureSet.Collect(args[1], args[2], args[3]); return; }
        if (args.Length == 2 && args[0] == "sharpness") { Sharpness.Measure(args[1]); return; }
        if (args.Length == 2 && args[0] == "clearance-catalog") { EquipmentCatalog.Write(database ?? DataPaths.IndexDatabase, args[1]); return; }
        if (args.Length == 4 && args[0] == "sharpness") { Sharpness.Measure(args[1],args[2],args[3]); return; }
        if (args.Length == 4 && args[0] == "present-detail") { PresentDetail.Measure(args[1], args[2], args[3]); return; }
        if (args.Length == 4 && args[0] == "video-luma") { VideoLuma.Measure(args[1],args[2],args[3]); return; }
        if (args.Length == 3 && args[0] is "verify" or "alignment") { var report = args[0] == "verify" ? Reviews.Verify(args[1], profile) : Reviews.Alignment(args[1]); File.WriteAllText(args[2], JsonSerializer.Serialize(report, new JsonSerializerOptions { WriteIndented = true })); if (report is not null && args[0] == "verify" && !JsonSerializer.SerializeToElement(report).GetProperty("ok").GetBoolean()) throw new InvalidDataException("Capture checks failed, see " + args[2]); return; }
        if (args.Length < 3) throw new ArgumentException("geometry <inspect|belt|fit-belt|dimensions|model|fit-socket|spine|suspension> input output; geometry verify folder report [--profile file].");
        var home = GateKitHome.Current;
        string cache = cachePath ?? Path.Combine(home.Scratch.Require(), "geometry");
        string data = DataPaths.GameData(dataPath, null) ?? "";
        if (args[0] != "families") Directory.CreateDirectory(args[2]);
        using var resources = new Resources(cache, database ?? DataPaths.IndexDatabase, data, converter ?? "divine", runtime, profile);
        if (args.Length == 3 && args[0] == "clearance-batch")
        {
            EquipmentClearance.FitBatch(resources, args[1], args[2]);
            return;
        }
        if (args.Length == 4 && args[0] == "bone-frames")
        {
            using var capture = JsonDocument.Parse(File.ReadAllText(args[1]));
            File.WriteAllText(Path.Combine(args[2], "bones.json"), JsonSerializer.Serialize(resources.PosedBones(capture.RootElement, args[3])));
            return;
        }
        if (args[0] == "fit-socket") { using var req = JsonDocument.Parse(File.ReadAllText(args[1])); File.WriteAllText(Path.Combine(args[2], "socket.json"), JsonSerializer.Serialize(SocketFit.Solve(resources, req.RootElement), new JsonSerializerOptions { WriteIndented = true })); return; }
        if (args[0] == "model") { File.WriteAllText(Path.Combine(args[2], "model.json"), JsonSerializer.Serialize(ModelAudit.Inspect(resources, args[1]), new JsonSerializerOptions { WriteIndented = true })); return; }
        if (args.Length == 7 && args[0] == "families") { Families.Run(resources, args[1], args[2], args[3], args[4], args[5], args[6]); return; }
        if (args[0] == "batch")
        {
            var files = Directory.EnumerateFiles(args[1], "*-frozen.json").Concat(Directory.EnumerateFiles(args[1], "*-body-depth.json")).Distinct().Order();
            int processed = 0; foreach (var path in files)
            {
                string stem = Path.GetFileNameWithoutExtension(path).Replace("-frozen", "").Replace("-body-depth", ""); string dst = Path.Combine(args[2], stem); Directory.CreateDirectory(dst);
                using var pose = JsonDocument.Parse(File.ReadAllText(path)); var pieces = resources.Render(pose.RootElement); var report = Measures.Contacts(pieces, resources, out var intersections);
                File.WriteAllText(Path.Combine(dst, "contacts.json"), JsonSerializer.Serialize(report)); foreach (string view in new[] { "front", "back-gameplay", "left", "right", "rear-three-quarter" })
                {
                    string prefix = Path.Combine(args[1], stem + "-" + view); if (!File.Exists(prefix + ".png") || !File.Exists(prefix + "-camera.json")) continue;
                    string dir = Path.Combine(dst, view); Directory.CreateDirectory(dir); var proj = Projection.Draw(pieces, intersections, prefix + "-camera.json", prefix + ".png", dir, profile); File.WriteAllText(Path.Combine(dir, "projection.json"), JsonSerializer.Serialize(proj));
                }
                processed++;
            }
            if (processed == 0) throw new InvalidDataException("No captured frozen poses under " + args[1]); return;
        }
        using var doc = JsonDocument.Parse(File.ReadAllText(args[1])); var subject = doc.RootElement; var parts = resources.Render(subject);
        void Save(string name, object value) => File.WriteAllText(Path.Combine(args[2], name), JsonSerializer.Serialize(value, new JsonSerializerOptions { WriteIndented = true }));
        switch (args[0])
        {
            case "clearance":
                if (args.Length != 4)
                    throw new ArgumentException("geometry clearance input output directions.json");
                using (var directions = JsonDocument.Parse(File.ReadAllText(args[3])))
                    Save("clearance.json", EquipmentClearance.Measure(parts, resources, directions.RootElement, suggestPose: true));
                break;
            case "shield-crossings":
                if (args.Length != 4)
                    throw new ArgumentException("geometry shield-crossings input output directions.json");
                using (var directions = JsonDocument.Parse(File.ReadAllText(args[3])))
                    Save("shield-crossings.json", ShieldCrossings.Measure(parts, directions.RootElement));
                break;
            case "inspect":
                Save("contacts.json", Measures.Contacts(parts, resources, out var lines)); Save("lines.json", lines);
                if (args.Length == 5) Save("projection.json", Projection.Draw(parts, lines, args[3], args[4], args[2], profile)); break;
            case "dimensions": Save("dimensions.json", Belt.Dimensions(parts, resources, subject, args.Length > 3 ? args[3] : null)); break;
            case "fit-belt": Save("fit.json", Belt.Fit(parts, resources, subject, profile.GetProperty("suspension"))); break;
            case "suspension": Save("suspension.json", Suspension.Read(parts, resources, subject)); break;
            case "spine": Save("spine.json", Reviews.Spine(parts, resources, subject)); break;
            case "belt": Save("belt-contact.json", Belt.Measure(parts, resources, subject, config: profile.TryGetProperty("suspension", out var settings) ? settings : null)); break;
            default: throw new ArgumentException("Unknown measurement " + args[0]);
        }
    }
}










