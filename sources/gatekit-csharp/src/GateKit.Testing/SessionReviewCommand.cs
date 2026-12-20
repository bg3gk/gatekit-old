using System.CommandLine;
using System.Diagnostics;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;
using GateKit.Bridge;
using GateKit.Copies;
using GateKit.Platform;
using CliCommand = System.CommandLine.Command;

namespace GateKit.Testing;

/// <summary>Exercise a named LAN session or process-local SDL devices using the public GateKit bridge.</summary>
public static class SessionReviewCommand
{
    public static CliCommand CreateCommand()
    {
        var root = new CliCommand("session-check", "Reproduce LAN and split-screen checks on explicitly named private game copies.");
        var host = new Argument<string>("host");
        var guest = new Argument<string>("guest");
        var lobby = new Argument<string>("lobby");
        var tests = new Argument<FileInfo>("configuration") { Description = "LAN UI fixture, state reader and host/guest verification predicates" };
        var evidence = new Argument<DirectoryInfo>("evidence");
        var lan = new CliCommand("lan", "Join one exact private LAN lobby using the guest UI, then check independent ownership and replicated settings.") {host, guest, lobby, tests, evidence};
        lan.SetAction(async (r, cancel) =>
            await Lan(r.GetValue(host)!, r.GetValue(guest)!, r.GetValue(lobby)!, r.GetValue(tests)!.FullName, r.GetValue(evidence)!.FullName, cancel));
        root.Add(lan);
        var replayPlan = new Argument<FileInfo>("configuration");
        var replayFolder = new Argument<DirectoryInfo>("evidence");
        var replay = new CliCommand("replay-lan", "Re-run the project verification predicates against recorded host/guest snapshots.") { replayPlan,replayFolder };
        replay.SetAction(r => Replay(r.GetValue(replayPlan)!.FullName, r.GetValue(replayFolder)!.FullName));
        root.Add(replay);
        foreach (var action in new[] {"split-start", "split-prepare", "split-restore", "split-check"})
        {
            var copy = new Argument<string>("copy");
            var manifest = new Argument<FileInfo>("configuration");
            var cmd = new CliCommand(action, "Use verified process-local SDL libraries on one private DX11 copy.") {copy,manifest};
            cmd.SetAction((r,cancel) => Split(action, r.GetValue(copy)!, r.GetValue(manifest)!.FullName, cancel));
            root.Add(cmd);
        }
        return root;
    }

    static CopyLayout Layout(string name)
    {
        if (!Regex.IsMatch(name, "^[A-Za-z0-9_-]{1,32}$")) throw new ArgumentException("Name a private game copy.");
        var platform = GamePlatform.Current;
        return new CopyLayout(CopySettings.Resolve(platform, instanceOverride: name), platform);
    }

    static async Task<JsonNode> Query(BridgeClient bridge, Side side, string code, bool ui, CancellationToken cancel)
    {
        var answer = await bridge.WaitAsync(side, bridge.Send(side, code, ui), TimeSpan.FromSeconds(8), cancel);
        if (!answer.Ok) throw new InvalidOperationException(answer.Error ?? "The bridge did not accept the command.");
        return answer.Result ?? throw new InvalidDataException("Empty bridge reply.");
    }

    static async Task<JsonNode> Until(Func<Task<JsonNode>> read, Func<JsonNode, bool> accept, int seconds, CancellationToken cancel)
    {
        var watch = Stopwatch.StartNew();
        while (watch.Elapsed.TotalSeconds < seconds)
        {
            var value = await read();
            if (accept(value)) return value;
            await Task.Delay(500, cancel);
        }
        throw new TimeoutException("Session did not reach the expected state.");
    }

    static string LuaString(string text)
    {
        var equals = "";
        while (text.Contains("]" + equals + "]", StringComparison.Ordinal)) equals += "=";
        return "[" + equals + "[" + text + "]" + equals + "]";
    }

    static async Task Lan(string host, string guest, string name, string config, string records, CancellationToken cancel)
    {
        if (host.Equals(guest, StringComparison.OrdinalIgnoreCase) || !Regex.IsMatch(name, @"^[\p{L}\p{N} ._-]{1,80}$"))
            throw new ArgumentException("Two different private copies and a single exact lobby name are required.");
        var spec = JsonNode.Parse(File.ReadAllText(config))!;
        string Script(string key) => File.ReadAllText(Path.GetFullPath((string)spec[key]!, Path.GetDirectoryName(config)!));
        var h = new BridgeClient(Layout(host).Channel);
        var g = new BridgeClient(Layout(guest).Channel);
        string readback = Script("capture");
        string hostRule = Script("afterHost");
        string guestRule = Script("afterGuest");
        Directory.CreateDirectory(records);
        void Record(string key, JsonNode value) => File.WriteAllText(Path.Combine(records, key + ".json"), value.ToJsonString());
        var before = await Query(h, Side.Server, readback, false, cancel);
        Record("host-before", before);
        string Bind(string key, JsonNode data) => "local " + key + "=Ext.Json.Parse(" + LuaString(data.ToJsonString()) + ");\n";
        var context = Bind("before", before);
        var preflight = await Query(h, Side.Server, context + Script("beforeHost"), false, cancel);
        if ((bool?)preflight != true) throw new InvalidOperationException("Host did not meet the fixture precondition.");
        string join = "local lobby=" + LuaString(name) + ";\n" + Script("join");
        var selected = await Until(() => Query(g, Side.Client, join, true, cancel),
            v => { if ((string?)v["error"] is string msg) throw new InvalidOperationException(msg); return (bool?)v["joined"] == true; }, 45, cancel);
        Record("selected-lobby", selected);
        string Sample(string rule) => context + "local current=(function()\n" + readback + "\nend)();\nlocal accepted=(function()\n" + rule +
            "\nend)();return {accepted=accepted,state=current}";
        var hostAfter = await Until(() => Query(h, Side.Server, Sample(hostRule), false, cancel), v => (bool?)v["accepted"] == true, 180, cancel);
        Record("host-after", hostAfter["state"]!);
        context += Bind("hostAfter", hostAfter["state"]!);
        var client = await Until(() => Query(g, Side.Client, Sample(guestRule), false, cancel), v => (bool?)v["accepted"] == true, 35, cancel);
        Record("guest-after", client["state"]!);
        Console.WriteLine("PASS: named LAN session and both project-defined state checks.");
    }
    static void Replay(string config, string records)
    {
        var spec = JsonNode.Parse(File.ReadAllText(config))!;
        var lua = new MoonSharp.Interpreter.Script(MoonSharp.Interpreter.CoreModules.Preset_HardSandbox);
        void Load(string key, string filename) => lua.Globals.Set(key, LuaValues.ToLua(lua,
            JsonNode.Parse(File.ReadAllText(Path.Combine(records, filename + ".json")))));
        void Check(string key)
        {
            var path = Path.GetFullPath((string)spec[key]!, Path.GetDirectoryName(config)!);
            var result = lua.DoString(File.ReadAllText(path));
            if (result.Type != MoonSharp.Interpreter.DataType.Boolean || !result.Boolean)
                throw new InvalidDataException("Recorded session did not satisfy " + key);
        }
        Load("before", "host-before");
        Check("beforeHost");
        Load("current", "host-after");
        Check("afterHost");
        Load("hostAfter", "host-after");
        Load("current", "guest-after");
        Check("afterGuest");
        Console.WriteLine("PASS: checked the recorded host and guest snapshots against the project predicates.");
    }
    static string Hash(string file)
    {
        using var stream = File.OpenRead(file);
        return Convert.ToHexString(SHA256.HashData(stream));
    }

    static async Task Split(string action, string name, string manifest, CancellationToken cancel)
    {
        if (!OperatingSystem.IsWindows()) throw new PlatformNotSupportedException("The SDL diagnostic fixture requires Windows.");
        var spec = JsonNode.Parse(File.ReadAllText(manifest))!;
        var layout = Layout(name);
        if (layout.Instance == null || !File.Exists(layout.Exe)) throw new InvalidDataException("First prepare the named game copy using GateKit.");
        var game = GamePlatform.Current;
        var comparer = StringComparison.OrdinalIgnoreCase;
        string Resolve(string key) => Path.GetFullPath((string)spec[key]!, Path.GetDirectoryName(manifest)!);
        var files = new[]
        {
            (name: "BG3ScriptExtender.dll", original: Resolve("production"), originalHash:(string)spec["productionHash"]!,
                replacement:Resolve("diagnostic"), replacementHash:(string)spec["diagnosticHash"]!),
            (name: "SDL2.dll", original: Path.Combine(layout.Settings.GameFolder,"bin","SDL2.dll"), originalHash:(string)spec["retailSdlHash"]!,
                replacement:Resolve("sdkSdl"), replacementHash:(string)spec["sdkSdlHash"]!)
        };
        void Check(string file, string hash)
        {
            if (!Hash(file).Equals(hash, comparer)) throw new InvalidDataException("Unexpected SHA-256: " + file);
        }
        void Replace(string src, string dst)
        {
            var staged = dst + "." + Guid.NewGuid().ToString("N") + ".incoming";
            try { File.Copy(src, staged); File.Move(staged, dst, true); }
            finally { if (File.Exists(staged)) File.Delete(staged); }
        }
        if (action == "split-check")
        {
            if (!game.GameProcesses().Any(p => p.ExecutablePath.Equals(layout.Exe, comparer))) throw new InvalidOperationException("The named copy must be running.");
            foreach (var f in files) Check(Path.Combine(layout.Bin,f.name),f.replacementHash);
            var bridge = new BridgeClient(layout.Channel);
            JsonNode? result = null;
            foreach (var script in spec["deviceProbe"]!.AsArray())
            {
                var file = Path.GetFullPath(script!.GetValue<string>(), Path.GetDirectoryName(manifest)!);
                result = await Query(bridge, Side.Client, File.ReadAllText(file), false, cancel);
            }
            if (result == null) throw new InvalidDataException("At least one device probe is required.");
            Console.WriteLine(result.ToJsonString());
            return;
        }
        foreach (var f in files) Check(f.original, f.originalHash);
        if (action == "split-restore")
        {
            if (game.GameProcesses().Any(p => p.ExecutablePath.Equals(layout.Exe,comparer))) new GameCopy(layout.Settings,game).Down();
            if (game.GameProcesses().Any(p => p.ExecutablePath.Equals(layout.Exe,comparer))) throw new InvalidOperationException("The named copy is still running.");
            foreach (var f in files) { var to=Path.Combine(layout.Bin,f.name); Replace(f.original,to); Check(to,f.originalHash); }
            Console.WriteLine("Restored both private libraries and verified their SHA-256.");
            return;
        }
        var processes=game.GameProcesses();
        if (processes.Count >= 4 || processes.Any(p=>p.ExecutablePath.Equals(layout.Exe,comparer))) throw new InvalidOperationException("Copy already running or four BG3 processes present.");
        foreach (var f in files) { Check(f.replacement,f.replacementHash); Check(Path.Combine(layout.Bin,f.name),f.originalHash); }
        try
        {
            foreach (var f in files) Replace(f.replacement,Path.Combine(layout.Bin,f.name));
            if (action == "split-prepare")
            {
                foreach (var f in files) Check(Path.Combine(layout.Bin,f.name),f.replacementHash);
                Console.WriteLine("Prepared private SDL diagnostic libraries for " + name + ". Run split-restore after the review.");
                return;
            }
            game.StartGame(new GameLaunch(layout.Exe, ["--skip-launcher","-testLoadLevel", (string)spec["level"]!], layout.Bin,
                layout.Instance.Root,layout.Game,layout.Settings.GameFolder,new Dictionary<string,string>
                    {["SDL_WINDOW_NO_ACTIVATION_WHEN_SHOWN"]="1",["SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS"]="1"}));
        }
        catch
        {
            foreach (var f in files) Replace(f.original,Path.Combine(layout.Bin,f.name));
            throw;
        }
        Console.WriteLine("Started private SDL diagnostic copy " + name + ". Run split-restore after the review.");
    }
}
