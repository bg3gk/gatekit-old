using System.CommandLine;
using System.Diagnostics;
using System.Text.Json;
using GateKit.Platform;

namespace GateKit.Testing;

/// <summary>Compose captured game frames into a labelled raster via explicit destination rectangles.</summary>
public static class ScreenshotSheetCommand
{
    public sealed record Region(string Image, int X, int Y, int Width, int Height);
    public sealed record Layout(string Background, Region[] Regions);
    public sealed record Panel(string Image, int[] Crop, string Caption);
    public sealed record Grid(int Width, int Height, int Columns, Panel[] Panels);

    public static Command CreateCommand()
    {
        var layout = new Argument<FileInfo>("layout");
        var destination = new Argument<FileInfo>("output");
        var grid = new Option<bool>("--captioned-grid") { Description = "Compose labelled crops from a declarative panel grid." };
        var cmd = new Command("screenshot-sheet","Place captured frames into rectangles, preserving image proportions.") { layout, destination, grid };
        cmd.SetAction(r => {
            if (r.GetValue(grid)) RenderGrid(r.GetValue(layout)!.FullName,r.GetValue(destination)!.FullName);
            else Render(r.GetValue(layout)!.FullName,r.GetValue(destination)!.FullName);
        });
        return cmd;
    }

    static Screenshot Read(string file) => ImageReader.Read(File.ReadAllBytes(file));

    private static void RenderGrid(string layoutPath, string output)
    {
        var spec=JsonSerializer.Deserialize<Grid>(File.ReadAllText(layoutPath),new JsonSerializerOptions{PropertyNameCaseInsensitive=true})
            ?? throw new InvalidDataException("Missing grid.");
        if(spec.Panels is not { Length: > 0 } || spec.Columns<1 || spec.Columns>spec.Panels.Length
            || spec.Width<100 || spec.Height<60) throw new InvalidDataException("Invalid grid dimensions.");
        var dir=Path.GetDirectoryName(layoutPath)!;
        var temp=Directory.CreateTempSubdirectory("gatekit-sheet");
        var staged=Path.Combine(Path.GetDirectoryName(output)!,Guid.NewGuid()+Path.GetExtension(output));
        static string Escape(string path)=>path.Replace('\\','/').Replace(":","\\:").Replace("'","'\\''");
        try
        {
            var ffmpeg=new ProcessStartInfo("ffmpeg") { UseShellExecute=false,CreateNoWindow=true };
            void Add(params string[] args) { foreach(var arg in args) ffmpeg.ArgumentList.Add(arg); }
            Add("-nostdin","-v","error");
            var filters=new List<string>();
            var font=OperatingSystem.IsWindows()? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Fonts),"arial.ttf") : "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";
            for(var i=0;i<spec.Panels.Length;i++)
            {
                var p=spec.Panels[i];
                var file=Path.GetFullPath(p.Image,dir);
                var image=Read(file);
                if(p.Crop is not [var x,var y,var w,var h] || x<0 || y<0 || w<1 || h<1 || (long)x+w>image.Width || (long)y+h>image.Height)
                    throw new InvalidDataException("Crop must fit captured frame: "+file);
                Add("-i",file);
                var label=Path.Combine(temp.FullName,$"{i}.txt");
                File.WriteAllText(label,p.Caption);
                filters.Add($"[{i}:v]crop={w}:{h}:{x}:{y},scale={spec.Width}:{spec.Height}:force_original_aspect_ratio=decrease,"+
                    $"pad={spec.Width}:{spec.Height+48}:(ow-iw)/2:({spec.Height}-ih)/2:color=0x12161c,setsar=1,"+
                    $"drawtext=fontfile='{Escape(font)}':textfile='{Escape(label)}':expansion=none:fontsize=23:fontcolor=white:x=14:y={spec.Height+10}[p{i}]");
            }
            var indices=Enumerable.Range(0,spec.Panels.Length);
            var arrangement=string.Join("|",indices.Select(i=>$"{i%spec.Columns*(spec.Width+4)}_{i/spec.Columns*(spec.Height+52)}"));
            var stack=spec.Panels.Length==1?"null":$"xstack=inputs={spec.Panels.Length}:layout={arrangement}:fill=0x12161c";
            filters.Add(string.Concat(indices.Select(i=>$"[p{i}]"))+stack+"[sheet]");
            Add("-filter_complex",string.Join(";",filters),"-map","[sheet]","-frames:v","1","-q:v","2",staged);
            using var child=Process.Start(ffmpeg) ?? throw new IOException("Could not launch FFmpeg.");
            child.WaitForExit();
            if(child.ExitCode!=0) throw new IOException("Could not compose grid.");
            _=Read(staged);
            File.Move(staged,output,true);
        }
        finally { temp.Delete(true); if(File.Exists(staged)) File.Delete(staged); }
    }

    public static void Render(string layoutPath, string output)
    {
        var dir = Path.GetDirectoryName(Path.GetFullPath(layoutPath))!;
        var layout = JsonSerializer.Deserialize<Layout>(File.ReadAllText(layoutPath),
            new JsonSerializerOptions { PropertyNameCaseInsensitive=true }) ?? throw new InvalidDataException("Missing sheet layout.");
        var sheet=Read(Path.GetFullPath(layout.Background,dir));
        foreach(var region in layout.Regions)
        {
            if(region.X < 0 || region.Y < 0 || region.Width < 1 || region.Height < 1 ||
                (long)region.X + region.Width > sheet.Width || (long)region.Y + region.Height > sheet.Height)
                throw new InvalidDataException("Frame exceeds sheet bounds: "+region.Image);
            var image=Read(Path.GetFullPath(region.Image,dir));
            double ratio=Math.Min((double)region.Width/image.Width,(double)region.Height/image.Height);
            int w=Math.Max(1,(int)Math.Round(image.Width*ratio)), h=Math.Max(1,(int)Math.Round(image.Height*ratio));
            int marginX=(region.Width-w)/2, marginY=(region.Height-h)/2;
            for(int y=0;y<region.Height;y++)
                for(int x=0;x<region.Width;x++)
                {
                    int pos=4*((region.Y+y)*sheet.Width+region.X+x);
                    int u=x-marginX,v=y-marginY;
                    if(u<0||v<0||u>=w||v>=h) { sheet.Bgra.AsSpan(pos,3).Clear(); continue; }
                    double sx=Math.Clamp((u+.5)*image.Width/w-.5,0,image.Width-1);
                    double sy=Math.Clamp((v+.5)*image.Height/h-.5,0,image.Height-1);
                    int x0=(int)sx, y0=(int)sy, x1=Math.Min(x0+1,image.Width-1), y1=Math.Min(y0+1,image.Height-1);
                    for(int c=0;c<3;c++)
                    {
                        double a=image.Bgra[4*(y0*image.Width+x0)+c]*(1-sx+x0)+image.Bgra[4*(y0*image.Width+x1)+c]*(sx-x0);
                        double b=image.Bgra[4*(y1*image.Width+x0)+c]*(1-sx+x0)+image.Bgra[4*(y1*image.Width+x1)+c]*(sx-x0);
                        sheet.Bgra[pos+c]=(byte)Math.Round(a*(1-sy+y0)+b*(sy-y0));
                    }
                }
        }
        ImageFiles.Save(sheet,output,jpegQuality:96);
        Console.WriteLine($"Composed {layout.Regions.Length} frames on {sheet.Width}x{sheet.Height} sheet: {output}");
    }
}
