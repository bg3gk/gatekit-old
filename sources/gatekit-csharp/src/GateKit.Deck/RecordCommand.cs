using System.CommandLine;
using System.Diagnostics;
using System.Globalization;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;
using GateKit.Copies;
using GateKit.Platform;

namespace GateKit.Deck;

public static class RecordCommand
{
    public static Command CreateCommand()
    {
        var dir = new Argument<string>("folder") { Description = "New capture directory, or an existing raw recording with --encode-only" };
        var copy = new Option<string?>("--copy") { Description = "Explicit named copy to capture" };
        var seconds = new Option<double>("--seconds") { DefaultValueFactory = _ => 8 };
        var cap = new Option<int?>("--cap") { Description = "Temporarily cap at 30 or 60 FPS" };
        var reader = new Option<string?>("--reader") { Description = "Precompiled GateKit FrameShare reader" };
        var crop = new Option<string?>("--crop") { Description = "Even width:height:x:y in source pixels" };
        var scenario = new Option<string?>("--scenario") { Description = "Launch this GateKit Lua test in the captured copy once the first frame has been published" };
        var sequence = new Option<string?>("--sequence") { Description = "Compose named excerpts of existing captures using a JSON manifest; the positional argument is a new MP4" };
        var only = new Option<bool>("--encode-only"); var keep = new Option<bool>("--keep-raw"); var strict = new Option<bool>("--require-all-presents");
        var cmd = new Command("video", "Record a named DX11 copy from the GateKit FrameShare transport, preserving source Present timestamps") { dir, copy, seconds, cap, reader, crop, only, keep, strict, scenario, sequence };
        cmd.SetAction(p =>
        {
            var path = Path.GetFullPath(p.GetValue(dir)!);
            if (p.GetValue(sequence) is string manifest) { Compose(manifest,path); return 0; }
            if (!p.GetValue(only)) Capture(p.GetValue(copy), path, p.GetValue(seconds), p.GetValue(cap), p.GetValue(reader), p.GetValue(scenario));
            bool complete = Encode(path, p.GetValue(crop), p.GetValue(keep)); return p.GetValue(strict) && !complete ? 2 : 0;
        }); return cmd;
    }
    static string Exec(string program, params string[] arguments)
    {
        var info = new ProcessStartInfo(program) { UseShellExecute = false, RedirectStandardOutput = true, CreateNoWindow = true };
        foreach (var arg in arguments) info.ArgumentList.Add(arg);
        using var child = Process.Start(info) ?? throw new IOException("Cannot launch " + program); var output = child.StandardOutput.ReadToEnd(); child.WaitForExit(); if (child.ExitCode != 0) throw new IOException(program + " exited " + child.ExitCode); return output;
    }
    private sealed record Excerpt(string File,double Start,double Duration,string? Caption);
    private static void Compose(string manifest,string output)
    {
        if (!output.EndsWith(".mp4",StringComparison.OrdinalIgnoreCase) || File.Exists(output))
            throw new IOException("Choose a new .mp4 output file.");
        var clips=JsonSerializer.Deserialize<Excerpt[]>(File.ReadAllText(manifest),new JsonSerializerOptions{PropertyNameCaseInsensitive=true});
        if (clips is not {Length: >0}) throw new InvalidDataException("The sequence is empty.");
        var baseDirectory=Path.GetDirectoryName(Path.GetFullPath(manifest))!;
        var temporary=Directory.CreateTempSubdirectory("gatekit-video-");
        var partial=Path.Combine(Path.GetDirectoryName(output)!,Path.GetRandomFileName()+".mp4");
        try
        {
            var args=new List<string>{"-hide_banner","-loglevel","error","-nostdin"};
            var filters=new List<string>();
            for(int i=0;i<clips.Length;i++)
            {
                var clip=clips[i];
                var file=Path.GetFullPath(clip.File,baseDirectory);
                if(!File.Exists(file)|| !double.IsFinite(clip.Start)||clip.Start<0||!double.IsFinite(clip.Duration)||clip.Duration<=0)
                    throw new InvalidDataException("Invalid source or time range for excerpt "+(i+1));
                args.AddRange(["-ss",clip.Start.ToString(CultureInfo.InvariantCulture),"-t",clip.Duration.ToString(CultureInfo.InvariantCulture),"-i",file]);
                string filter=$"[{i}:v]setpts=PTS-STARTPTS,fps=30,scale=960:500:force_original_aspect_ratio=decrease,pad=960:540:(ow-iw)/2:(500-ih)/2,setsar=1";
                if(!string.IsNullOrWhiteSpace(clip.Caption))
                {
                    var caption=Path.Combine(temporary.FullName,$"caption{i}.txt");
                    File.WriteAllText(caption,clip.Caption);
                    static string FilterPath(string path)=>path.Replace('\\','/').Replace(":","\\:").Replace("'","'\\''");
                    string font=OperatingSystem.IsWindows()
                        ? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Fonts),"arial.ttf")
                        : "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";
                    if(!File.Exists(font)) throw new FileNotFoundException("A font for the video captions is required",font);
                    filter+=$",drawtext=fontfile='{FilterPath(font)}':textfile='{FilterPath(caption)}':expansion=none:fontsize=19:fontcolor=white:x=(w-text_w)/2:y=508";
                }
                filters.Add(filter+$"[v{i}]");
            }
            filters.Add(string.Concat(Enumerable.Range(0,clips.Length).Select(i=>$"[v{i}]"))+$"concat=n={clips.Length}:v=1:a=0[out]");
            args.AddRange(["-filter_complex",string.Join(";",filters),"-map","[out]","-an","-c:v","libx264","-preset","veryfast","-crf","17","-pix_fmt","yuv420p","-movflags","+faststart",partial]);
            Exec("ffmpeg",args.ToArray());
            Exec("ffmpeg","-v","error","-xerror","-i",partial,"-f","null","-");
            File.Move(partial,output);
        }
        finally { temporary.Delete(true); if(File.Exists(partial))File.Delete(partial); }
    }
    static string Reader(string temp, string? explicitPath)
    {
        if (explicitPath != null) return Path.GetFullPath(explicitPath);
        string packaged = Path.Combine(AppContext.BaseDirectory, "Native", "frame-reader.exe"); if (File.Exists(packaged)) return packaged;
        string source = Path.Combine(AppContext.BaseDirectory, "Native", "FrameReader.cpp"); if (!File.Exists(source)) throw new FileNotFoundException("Supply --reader or build GateKit with Native/FrameReader.cpp", source);
        string exe = Path.Combine(temp, "frame-reader.exe"); Exec("g++", "-O2", "-std=c++17", "-municode", "-static", "-o", exe, source, "-ld3d11", "-ldxgi", "-lwinmm", "-luuid"); return exe;
    }
    static readonly JsonSerializerOptions Json = new(JsonSerializerOptions.Default) { WriteIndented = true };
    static void Capture(string? copy, string dir, double seconds, int? cap, string? reader, string? scenario)
    {
        if (copy == null || !Regex.IsMatch(copy, "^[a-zA-Z0-9_-]{1,32}$") || copy.Equals("installed", StringComparison.OrdinalIgnoreCase)) throw new ArgumentException("--copy must name an isolated game instance");
        if (!double.IsFinite(seconds) || seconds <= 0 || cap is not (null or 30 or 60)) throw new ArgumentException("Invalid capture duration or cap");
        if (Directory.Exists(dir)) throw new IOException("Capture directory already exists: " + dir);
        var tmp = Directory.CreateTempSubdirectory("gatekit-recorder-");
        try
        {
            string tool = Reader(tmp.FullName, reader); var platform = GamePlatform.Current; var settings = CopySettings.Resolve(platform) with { Instance = copy }; var session = new GameCopy(settings, platform, TextWriter.Null).Session();
            JsonNode Call(string source) => session.ClientAsync(source, TimeSpan.FromSeconds(8)).GetAwaiter().GetResult() ?? throw new IOException("Client returned nil");
            const string state = "local r=Ext.ClientRender;return (r.MirrorInfo or r.FrameMirror)()", enable = "local r=Ext.ClientRender;return (r.MirrorEnable or r.SetFrameMirror)";
            var prior = Call(state); bool enabled = (bool)prior["Enabled"]!; var priorCap = cap == null ? null : Call("return Ext.ClientRender.FrameCap()"); Directory.CreateDirectory(dir);
            void Require(string code) { if (!(bool)Call(code)) throw new IOException("GateKit render operation did not succeed: " + code); }
            try
            {
                if (cap != null) Require("return Ext.ClientRender.SetFrameCap(" + cap + ")"); if (!enabled) Require(enable + "(true)");
                var timer = Stopwatch.StartNew(); JsonNode current; while (true) { current = Call(state); if ((bool)current["Enabled"]! && current["TextureName"]?.ToString().Length > 0 && current["Width"]?.GetValue<int>() > 0) break; if (timer.Elapsed.TotalSeconds > 10) throw new TimeoutException("FrameShare has no texture"); Thread.Sleep(50); }
                var match = Regex.Match(current["Section"]!.ToString(), @"^Local\\GateKitFrameShare_(\d+)$"); if (!match.Success) throw new InvalidDataException("Unrecognised FrameShare section");
                double budget = (int)current["Width"]! * (double)(int)current["Height"]! * 4 * (cap ?? 120) * seconds;
                if (new DriveInfo(Path.GetPathRoot(dir)!).AvailableFreeSpace < budget * 1.1) throw new IOException("Insufficient scratch space for raw frames");
                File.WriteAllText(Path.Combine(dir, "start.json"), JsonSerializer.Serialize(new { instance = copy, before = prior, mirror = current, originalFrameCap = priorCap, requestedCap = cap }, Json));
                if (scenario == null) { Exec(tool, match.Groups[1].Value, seconds.ToString(CultureInfo.InvariantCulture), dir); }
                else
                {
                    var file = Path.GetFullPath(scenario); if (!File.Exists(file)) throw new FileNotFoundException("Capture scenario not found", file);
                    var reading = Task.Run(() => Exec(tool, match.Groups[1].Value, seconds.ToString(CultureInfo.InvariantCulture), dir));
                    try
                    {
                        var ready = Path.Combine(dir, "recording.ready"); var wait = Stopwatch.StartNew(); while (!File.Exists(ready) && !reading.IsCompleted && wait.Elapsed.TotalSeconds < 12) Thread.Sleep(20);
                        if (!File.Exists(ready)) throw new IOException("The reader did not publish its first frame");
                        string exe = Environment.ProcessPath ?? throw new IOException("Cannot locate GateKit CLI");
                        List<string> argv = []; if (Path.GetFileNameWithoutExtension(exe).Equals("dotnet", StringComparison.OrdinalIgnoreCase)) argv.Add(Path.Combine(AppContext.BaseDirectory, "gatekit.dll"));
                        argv.AddRange(["--instance", copy, "run", file, "--attach", "--reset", "none"]); var log = Exec(exe, argv.ToArray()); File.WriteAllText(Path.Combine(dir, "scenario.log"), log);
                    }
                    finally { reading.GetAwaiter().GetResult(); }
                }
            }
            finally
            {
                // MirrorEnable reports the resulting state. Disabling it successfully returns false.
                try { if (!enabled) Call(enable + "(false)"); } finally { if (priorCap != null) { Require("return Ext.ClientRender.SetFrameCap(" + (int)priorCap["FrameCap"]! + ")"); Require("return Ext.ClientRender.SetLostFocusFrameCap(" + (int)priorCap["LostFocusFrameCap"]! + ")"); } }
                var restored = Call(state); var restoredCap = cap == null ? null : Call("return Ext.ClientRender.FrameCap()"); File.WriteAllText(Path.Combine(dir, "restored.json"), JsonSerializer.Serialize(new { mirror = restored, frameCap = restoredCap }, Json));
                if ((bool)restored["Enabled"]! != enabled || priorCap != null && new[] { "FrameCap", "LostFocusFrameCap" }.Any(k => (int)restoredCap![k]! != (int)priorCap[k]!)) throw new IOException("Original render settings did not restore");
            }
        }
        finally { tmp.Delete(true); }
    }
    static Dictionary<string, long>[] Csv(string path)
    {
        var rows = File.ReadAllLines(path); var keys = rows[0].Split(','); return rows.Skip(1).Select(line => keys.Zip(line.Split(',')).ToDictionary(t => t.First, t => long.Parse(t.Second, CultureInfo.InvariantCulture))).ToArray();
    }
    static bool Encode(string dir, string? crop, bool keep)
    {
        var h = Csv(Path.Combine(dir, "mirror.csv")).Single(); var frames = Csv(Path.Combine(dir, "frames.csv")); if (frames.Length < 2) throw new InvalidDataException("At least two complete frames are required");
        string raw = Path.Combine(dir, "pixels.raw"), video = Path.Combine(dir, "mirror.mp4"); int width = (int)h["width"], height = (int)h["height"];
        if (new FileInfo(raw).Length != checked((long)width * height * 4 * frames.Length)) throw new InvalidDataException("Raw file length does not match frame table");
        long U(long qpc) => (long)Math.Round(qpc * 1e6 / h["qpcFrequency"]); var times = frames.Select(f => U(f["frameQpc"] - frames[0]["frameQpc"])).ToArray();
        var intervals = times.Zip(times.Skip(1), (a, b) => b - a).ToArray(); if (intervals.Any(v => v <= 0)) throw new InvalidDataException("Non-monotonic frame times");
        var sorted = intervals.Order().ToArray(); double median = (sorted[(sorted.Length - 1) / 2] + sorted[sorted.Length / 2]) / 2d; string fps = (1e6 / median).ToString("R", CultureInfo.InvariantCulture);
        string pixel = h["format"] switch { 24 => "x2bgr10le", 28 or 29 => "rgba", 87 or 91 => "bgra", _ => throw new InvalidDataException("Unsupported mirror pixel format") };
        var filters = new List<string>();
        if (crop != null)
        {
            if (!Regex.IsMatch(crop, @"^\d+:\d+:\d+:\d+$")) throw new ArgumentException("Invalid crop"); var c = crop.Split(':').Select(int.Parse).ToArray();
            if (c[0] <= 0 || c[1] <= 0 || c[0] % 2 != 0 || c[1] % 2 != 0 || c[0] + (long)c[2] > width || c[1] + (long)c[3] > height) throw new ArgumentException("Crop extends beyond frame"); filters.Add("crop=" + crop);
        }
        bool hdr = h["hdr10"] != 0; if (hdr) filters.AddRange(["format=gbrp10le", "zscale=matrixin=gbr:transferin=smpte2084:primariesin=bt2020:rangein=full:matrix=gbr:primaries=bt2020:transfer=linear:range=full:npl=100", "format=gbrpf32le", "tonemap=hable:desat=0", "zscale=matrixin=gbr:primariesin=bt2020:transferin=linear:rangein=full:primaries=bt709:transfer=bt709:matrix=bt709:range=limited"]); else filters.Add("scale=out_color_matrix=bt709:out_range=limited");
        string Pts(int lo, int hi) { if (hi - lo == 1) return times[lo].ToString(CultureInfo.InvariantCulture); int mid = (lo + hi) / 2; return $"if(lt(N,{mid}),{Pts(lo, mid)},{Pts(mid, hi)})"; }
        filters.AddRange(["format=yuv420p", "settb=1/1000000", "setpts='" + Pts(0, times.Length) + "'"]); string filter = Path.Combine(dir, "timing.filter"); File.WriteAllText(filter, string.Join(',', filters));
        Exec("ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-f", "rawvideo", "-pixel_format", pixel, "-video_size", $"{width}x{height}", "-framerate", fps, "-i", raw, "-/filter:v", filter, "-fps_mode", "passthrough", "-enc_time_base", "1:1000000", "-c:v", "libx264", "-preset", "veryfast", "-crf", "17", "-bf", "0", "-pix_fmt", "yuv420p", "-color_primaries", "bt709", "-color_trc", "bt709", "-colorspace", "bt709", "-video_track_timescale", "1000000", "-movflags", "+faststart", video);
        var probe = JsonDocument.Parse(Exec("ffprobe", "-v", "error", "-select_streams", "v:0", "-show_packets", "-show_entries", "packet=pts", "-of", "json", video)).RootElement;
        var pts = probe.GetProperty("packets").EnumerateArray().Select(p => p.GetProperty("pts").GetInt64()); if (!pts.SequenceEqual(times)) throw new InvalidDataException("MP4 timestamps differ from source Present timestamps");
        var last = frames[^1]; var first = frames[0]; long presented = last["presents"] - first["presents"] + 1, published = last["mirrorFrame"] - first["mirrorFrame"] + 1, skipped = last["sourceSkipped"] - first["sourceSkipped"];
        using (var csv = new StreamWriter(Path.Combine(dir, "intervals.csv"))) { csv.WriteLine("index,timeUs,intervalUs,presentDelta,publishedDelta,skippedDelta,readerLagUs"); for (int i = 1; i < frames.Length; i++) csv.WriteLine(string.Join(',', i, times[i], intervals[i - 1], frames[i]["presents"] - frames[i - 1]["presents"], frames[i]["mirrorFrame"] - frames[i - 1]["mirrorFrame"], frames[i]["sourceSkipped"] - frames[i - 1]["sourceSkipped"], U(frames[i]["readerQpc"] - frames[i]["frameQpc"]))); }
        File.WriteAllText(Path.Combine(dir, "summary.json"), JsonSerializer.Serialize(new { captured = frames.Length, sourcePresents = presented, sourcePublished = published, sourceSkipped = skipped, readerMissedPublished = published - frames.Length, presentAccountingDifference = presented - published - skipped, durationBetweenFirstLastSeconds = times[^1] / 1e6, observedFps = (frames.Length - 1) * 1e6 / times[^1], frameIntervalMedianMs = median / 1000, frameIntervalP95Ms = sorted[(int)Math.Ceiling(.95 * sorted.Length) - 1] / 1000d, frameIntervalMaxMs = sorted[^1] / 1000d, presentationTimeChecks = times.Length, crop, hdr10ToSDR = hdr, input = h }, Json));
        if (!keep) File.Delete(raw); return skipped == 0 && published == frames.Length && presented == published;
    }
}

