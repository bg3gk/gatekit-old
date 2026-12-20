using System.Diagnostics;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace Geometry;

/// <summary>Read display-referred luma and saturation from named rectangles in an encoded capture.</summary>
static class VideoLuma
{
    public static void Measure(string movie,string manifest,string output)
    {
        var regions=JsonSerializer.Deserialize<Dictionary<string,int[]>>(File.ReadAllText(manifest))
            ?? throw new InvalidDataException("Expected named pixel rectangles.");
        using var csv=File.CreateText(output);
        csv.WriteLine("region,frame,ptsSeconds,meanLuma,p90Luma,maxLuma,meanSaturation");
        foreach(var (name,box) in regions)
        {
            if(box is not [var x,var y,var w,var h] || x<0 || y<0 || w<1 || h<1) throw new InvalidDataException("Invalid rectangle: "+name);
            var start=new ProcessStartInfo("ffmpeg") {UseShellExecute=false,RedirectStandardOutput=true,CreateNoWindow=true};
            foreach(var arg in new[]{"-nostdin","-v","error","-i",movie,"-an","-vf",$"crop={w}:{h}:{x}:{y},signalstats,metadata=mode=print:file=-","-fps_mode","passthrough","-enc_time_base","filter","-f","null","-"})
                start.ArgumentList.Add(arg);
            using var child=Process.Start(start) ?? throw new IOException("Could not run FFmpeg.");
            string? frame=null,time=null;
            var keys=new Dictionary<string,string>();
            string escapedName="\"" + name.Replace("\"","\"\"") + "\"";
            void Write()
            {
                if(frame==null) return;
                csv.WriteLine(string.Join(',',escapedName,frame,time,keys["YAVG"],keys["YHIGH"],keys["YMAX"],keys["SATAVG"]));
            }
            while(child.StandardOutput.ReadLine() is {} line)
            {
                if(line.StartsWith("frame:",StringComparison.Ordinal))
                {
                    Write();
                    var m=Regex.Match(line,@"^frame:(\d+)\s+pts:\s*-?\d+\s+pts_time:\s*(\S+)");
                    if(!m.Success) throw new InvalidDataException("Unrecognized frame stamp: "+line);
                    frame=m.Groups[1].Value;time=m.Groups[2].Value;keys.Clear();
                }
                else if(line.StartsWith("lavfi.signalstats.",StringComparison.Ordinal))
                {
                    var field=line["lavfi.signalstats.".Length..].Split('=',2);
                    keys[field[0]]=field[1];
                }
            }
            child.WaitForExit();
            if(child.ExitCode!=0||frame==null) throw new IOException("No decoded data for "+name);
            Write();
        }
    }
}
