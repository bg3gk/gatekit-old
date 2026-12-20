using System.CommandLine;
using System.Globalization;
using System.Diagnostics;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace GateKit.Testing;

/// <summary>Combine actual Present intervals from repeated captures of a named game copy.</summary>
public static class FrameViewCommand
{
    public static Command CreateCommand()
    {
        var current = new Argument<DirectoryInfo>("series") { Description = "Series containing <instance>-<scene> capture folders" };
        var instance = new Option<string>("--copy") { Required = true, Description = "Recorded instance label, for example staging" };
        var before = new Option<DirectoryInfo?>("--compare") { Description = "Optional series captured with the same settings and saves" };
        var output = new Option<FileInfo?>("--output") { Description = "Write JSON here instead of stdout" };
        var solo = new Option<bool>("--solo") { Description = "Require exactly one game and zero background games in every capture" };
        var command = new Command("frameview", "Validate FrameView CSVs, pool repeated captures and compare matched scenes")
        { current, instance, before, output, solo };
        command.Add(CaptureCommand());
        command.SetAction(r =>
        {
            var folder = r.GetValue(current)!.FullName;
            var copy = r.GetValue(instance)!;
            var previous = r.GetValue(before);
            var requireSolo = r.GetValue(solo);
            var result = ReadSeries(folder, copy, requireSolo);
            if (previous != null)
            {
                var reference = ReadSeries(previous.FullName, copy, requireSolo);
                if (!reference.Select(p => p.Key).SequenceEqual(result.Select(p => p.Key))) throw new InvalidDataException("Scene lists differ");
                var comparison = new JsonObject();
                foreach (var (id, value) in result)
                {
                    var a = Json(Path.Combine(previous.FullName, id, "conditions.json"));
                    var b = Json(Path.Combine(folder, id, "conditions.json"));
                    foreach (var key in new[] {"save_sha256","graphics_sha256","repetitions","seconds"})
                        if (!JsonNode.DeepEquals(a[key], b[key])) throw new InvalidDataException($"{id} differs in {key}");
                    var old = reference[id]!["pooled"]!;
                    var now = value!["pooled"]!;
                    comparison[id[(copy.Length + 1)..]] = new JsonObject
                    {
                        ["previous"]=old.DeepClone(), ["current"]=now.DeepClone(),
                        ["difference_ms"]=new JsonObject {["median_ms"]=(decimal)now["median_ms"]!-(decimal)old["median_ms"]!, ["p95_ms"]=(decimal)now["p95_ms"]!-(decimal)old["p95_ms"]!},
                        ["previous_package"]=a["package_sha256"]?.DeepClone(), ["current_package"]=b["package_sha256"]?.DeepClone(),
                        ["save_sha256"]=b["save_sha256"]?.DeepClone(), ["graphics_sha256"]=b["graphics_sha256"]?.DeepClone()
                    };
                }
                result=comparison;
            }
            var json=result.ToJsonString(new JsonSerializerOptions(JsonSerializerOptions.Default){WriteIndented=true})+Environment.NewLine;
            if (r.GetValue(output) is {} file) File.WriteAllText(file.FullName,json);
            else Console.Write(json);
        });
        return command;
    }

    static JsonObject Json(string path) => JsonNode.Parse(File.ReadAllText(path))!.AsObject();

    static Command CaptureCommand()
    {
        var reader=new Option<FileInfo>("--reader"){Required=true,Description="Compiled NVIDIA SDK reader, taking pid, seconds and CSV path"};
        var sdk=new Option<DirectoryInfo>("--sdk"){Required=true,Description="Folder containing the public FvSDK_x64.dll"};
        var target=new Option<FileInfo>("--exe"){Required=true,Description="Absolute path of the named copy's game executable"};
        var scene=new Option<string>("--scene"){Required=true};
        var copy=new Option<string>("--copy"){Required=true};
        var profileKey=new Option<string?>("--profile-key"){Description="Optional profile key in the input series reference manifest (defaults to the copy label)"};
        var runtimeKey=new Option<string>("--runtime-key"){DefaultValueFactory=_=>"GateKit",Description="Save group in the reference manifest"};
        var series=new Option<DirectoryInfo>("--series"){Required=true};
        var settings=new Option<FileInfo>("--settings"){Required=true};
        var extender=new Option<FileInfo?>("--extender"){Description="The actual extender used by this copy"};
        var package=new Option<FileInfo?>("--package"){Description="The actual mod package in this profile, if any"};
        var native=new Option<bool>("--native"){Description="Verify that no Script Extender DLL or Windows loader is present"};
        var save=new Option<FileInfo>("--save"){Required=true};
        var seconds=new Option<int>("--seconds"){DefaultValueFactory=_=>60};
        var repeats=new Option<int>("--repeats"){DefaultValueFactory=_=>2};
        var cmd=new Command("capture","Capture a solo named game with the public FrameView service and explicit input files")
        {reader,sdk,target,scene,copy,profileKey,runtimeKey,series,settings,extender,package,native,save,seconds,repeats};
        cmd.SetAction(r=>
        {
            var name=r.GetValue(copy)!;
            var level=r.GetValue(scene)!;
            if(new[]{name,level}.Any(x=>x.Length==0 || x.IndexOfAny(Path.GetInvalidFileNameChars())>=0)) throw new ArgumentException("Invalid label");
            var directory=Path.Combine(r.GetValue(series)!.FullName,name+"-"+level);
            var exe=r.GetValue(target)!.FullName;
            int duration=r.GetValue(seconds), count=r.GetValue(repeats);
            if(duration<2 || duration>600 || count<1 || count>10) throw new ArgumentException("Unsupported capture duration or repeat count");
            static string Hash(string path){using var stream=File.OpenRead(path);return Convert.ToHexString(SHA256.HashData(stream));}
            static void Write(string path,object value)=> File.WriteAllText(path,JsonSerializer.Serialize(value,new JsonSerializerOptions{WriteIndented=true}));
            static int Solo(string exe)
            {
                var games=Process.GetProcessesByName("bg3_dx11").Concat(Process.GetProcessesByName("bg3")).ToArray();
                try
                {
                    if(games.Length!=1 || !string.Equals(games[0].MainModule?.FileName,exe,StringComparison.OrdinalIgnoreCase)) throw new InvalidDataException("Named copy is not the only active game");
                    return games[0].Id;
                }
                finally {foreach(var p in games)p.Dispose();}
            }
            int pid=Solo(exe);
            Directory.CreateDirectory(directory);
            var saved=r.GetValue(save)!;
            var noExtender=r.GetValue(native);
            if(noExtender && (r.GetValue(extender)!=null || new[]{"BG3ScriptExtender.dll","DWrite.dll"}.Any(d=>File.Exists(Path.Combine(Path.GetDirectoryName(exe)!,d)))))
                throw new InvalidDataException("Unexpected extender or loader in native copy");
            if(!noExtender && r.GetValue(extender)==null) throw new ArgumentException("Specify --extender or --native");
            var metadata=new {instance=name,scene=level,pid,executable=exe,graphics_sha256=Hash(r.GetValue(settings)!.FullName), seconds=duration,repetitions=count,
                active_games=new[]{new {Id=pid,Path=exe}}, package_sha256=r.GetValue(package) is {} pfile?Hash(pfile.FullName):null,
                extender_sha256=r.GetValue(extender) is {} dll?Hash(dll.FullName):null,
                save_name=saved.Directory!.Name,save_sha256=Hash(saved.FullName).ToLowerInvariant()};
            var manifest=Path.Combine(r.GetValue(series)!.FullName,"reference.json");
            if(File.Exists(manifest))
            {
                var reference=Json(manifest);
                string profile=r.GetValue(profileKey)??name;
                bool Matches(string? sha,JsonNode? expected)=>string.Equals(sha,(string?)expected,StringComparison.OrdinalIgnoreCase);
                if(!Matches(metadata.graphics_sha256,reference["graphicsSha256"]) || (!noExtender && !Matches(metadata.extender_sha256,reference["extenderSha256"])) ||
                    !Matches(metadata.package_sha256,reference["profiles"]?[profile]?["sha256"]) || !Matches(metadata.save_sha256,reference["scenes"]?[level]?[r.GetValue(runtimeKey)!]?["sha256"]))
                    throw new InvalidDataException("Input hashes differ from the series reference manifest");
            }
            Write(Path.Combine(directory,"conditions.json"),metadata);
            for(int i=1;i<=count;i++)
            {
                var path=i==1?directory:Path.Combine(directory,$"repeat-{i}");
                Directory.CreateDirectory(path);
                var csv=Path.Combine(path,"frames.csv");
                if(File.Exists(Path.Combine(path,"summary.json"))) throw new IOException($"Existing capture in {path}");
                var info=new ProcessStartInfo(r.GetValue(reader)!.FullName){UseShellExecute=false,CreateNoWindow=true};
                info.ArgumentList.Add(pid.ToString(CultureInfo.InvariantCulture));info.ArgumentList.Add(duration.ToString(CultureInfo.InvariantCulture));info.ArgumentList.Add(csv);
                info.Environment["PATH"]=r.GetValue(sdk)!.FullName+Path.PathSeparator+Environment.GetEnvironmentVariable("PATH");
                var utc=DateTime.UtcNow;
                using var process=Process.Start(info)??throw new IOException("Could not start FrameView SDK reader");
                int checks=0;
                try {while(!process.WaitForExit(1000)){if(Solo(exe)!=pid) throw new InvalidDataException("Game PID changed");checks++;}}
                finally {if(!process.HasExited)process.Kill();}
                if(process.ExitCode!=0 || Solo(exe)!=pid || checks<duration*.8)throw new InvalidDataException($"Capture failed or incomplete: {csv}");
                var chains=new Dictionary<string,Dictionary<long,decimal>>();
                foreach(var line in File.ReadLines(csv).Skip(1))
                {
                    var row=line.Split(',');
                    if(int.Parse(row[0],CultureInfo.InvariantCulture)!=pid)throw new InvalidDataException("Unexpected process");
                    if(!chains.TryGetValue(row[1],out var chain))chains[row[1]]=chain=[];
                    long stamp=long.Parse(row[2],CultureInfo.InvariantCulture);
                    decimal val=decimal.Parse(row[3],CultureInfo.InvariantCulture);
                    if(chain.TryGetValue(stamp,out var old)&&old!=val)throw new InvalidDataException("Conflicting repeated interval");
                    chain[stamp]=val;
                }
                var primary=chains.MaxBy(x=>x.Value.Count);
                primary.Value.Remove(primary.Value.Keys.Min());
                var stats=Describe(primary.Value.Values.Where(v=>v>0).ToList());
                var summary=new {instance=name,label=$"{level}-{i}",executable=exe,pid,reader_started_utc=utc,requested_seconds=duration,
                    background_samples=checks,background=Array.Empty<object>(),games_at_start=1,games_at_end=1,sdk_dll_sha256=Hash(Path.Combine(r.GetValue(sdk)!.FullName,"FvSDK_x64.dll")),
                    metric="MsBetweenPresents",source="NVIDIA FrameView SDK CSV",primary=new {swapchain=primary.Key,valid_intervals=(int)stats["count"]!,median_ms=(decimal)stats["median_ms"]!,p95_ms=(decimal)stats["p95_ms"]!}};
                Write(Path.Combine(path,"summary.json"),summary);
                Console.WriteLine($"{level} {i}/{count}: {stats["count"]} intervals; median {stats["median_ms"]}; p95 {stats["p95_ms"]}");
            }
        });
        return cmd;
    }

    static JsonObject Describe(List<decimal> values)
    {
        if (values.Count==0) throw new InvalidDataException("No valid Present intervals");
        values.Sort();
        int n=values.Count;
        return new JsonObject { ["count"]=n, ["median_ms"]=(values[(n-1)/2]+values[n/2])/2, ["p95_ms"]=values[(int)Math.Ceiling(.95m*n)-1] };
    }

    internal static JsonObject ReadSeries(string folder,string copy,bool solo)
    {
        if (copy.Length==0 || copy.IndexOfAny(Path.GetInvalidFileNameChars())>=0) throw new ArgumentException("Invalid capture label",nameof(copy));
        var result = new JsonObject();
        var settings = new HashSet<string>();
        var backgrounds = new HashSet<string>();
        foreach (var scene in Directory.GetDirectories(folder,copy+"-*").Where(x=>File.Exists(Path.Combine(x,"conditions.json"))).Order(StringComparer.Ordinal))
        {
            var conditions=Json(Path.Combine(scene,"conditions.json"));
            settings.Add((string)conditions["graphics_sha256"]!);
            int count=(int)conditions["repetitions"]!;
            if(count<1) throw new InvalidDataException($"No repetitions in {scene}");
            var runs=new JsonArray();
            var pool=new List<decimal>();
            for(int i=1;i<=count;i++)
            {
                string run=i==1?scene:Path.Combine(scene,$"repeat-{i}");
                var measured=Json(Path.Combine(run,"summary.json"));
                var other=measured["background"]!.AsArray();
                int games=(int)measured["games_at_start"]!, checks=(int)measured["background_samples"]!, seconds=(int)conditions["seconds"]!;
                if(games!=(int)measured["games_at_end"]! || (solo && (games!=1 || other.Count!=0)) || seconds!=(int)measured["requested_seconds"]! || checks<seconds*.8)
                    throw new InvalidDataException($"Incomplete isolation, timing or background observation in {run}");
                backgrounds.Add(string.Join("|",other.Select(x=>(string?)x!["executable"]).Order(StringComparer.OrdinalIgnoreCase)));
                var primary=measured["primary"]!;
                var unique=new Dictionary<long,decimal>();
                using var reader=File.OpenText(Path.Combine(run,"frames.csv"));
                var header=reader.ReadLine()!.Split(',');
                int Column(string name) => Array.IndexOf(header,name) is var at && at>=0 ? at : throw new InvalidDataException($"Missing {name}");
                int pid=Column("ProcessId"), chain=Column("SwapChainAddress"), qpc=Column("QpcTime"), ms=Column("MsBetweenPresents");
                while(reader.ReadLine() is {} line)
                {
                    var row=line.Split(',');
                    if(int.Parse(row[pid],CultureInfo.InvariantCulture)!=(int)measured["pid"]!) throw new InvalidDataException($"Unexpected PID in {run}");
                    if(row[chain]!=(string)primary["swapchain"]!) continue;
                    long stamp=long.Parse(row[qpc],CultureInfo.InvariantCulture);
                    decimal sample=decimal.Parse(row[ms],CultureInfo.InvariantCulture);
                    if(unique.TryGetValue(stamp,out var previous) && previous!=sample) throw new InvalidDataException($"Conflicting duplicate QPC in {run}");
                    unique[stamp]=sample;
                }
                if(unique.Count<2) throw new InvalidDataException($"Too few frames in {run}");
                unique.Remove(unique.Keys.Min());
                var values=unique.Values.Where(x=>x>0).ToList();
                var stats=Describe(values);
                if((int)stats["count"]! != (int)primary["valid_intervals"]! ||
                    Math.Abs((decimal)stats["median_ms"]!-(decimal)primary["median_ms"]!)>.0001m ||
                    Math.Abs((decimal)stats["p95_ms"]!-(decimal)primary["p95_ms"]!)>.0001m)
                    throw new InvalidDataException($"Raw CSV differs from capture summary in {run}");
                stats["background_checks"]=checks;
                runs.Add(stats);
                pool.AddRange(values);
            }
            var entry=new JsonObject { ["runs"]=runs,["pooled"]=Describe(pool) };
            if(File.Exists(Path.Combine(scene,"original-update-counts.json"))) entry["updates"]=Json(Path.Combine(scene,"original-update-counts.json"));
            if(File.Exists(Path.Combine(scene,"frames.txt"))) entry["release_counters"]=File.ReadAllText(Path.Combine(scene,"frames.txt")).Trim();
            result[Path.GetFileName(scene)]=entry;
        }
        if(result.Count==0 || settings.Count!=1 || backgrounds.Count!=1) throw new InvalidDataException($"No matching captures or inconsistent conditions in {folder}");
        return result;
    }
}
