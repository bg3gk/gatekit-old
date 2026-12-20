using System.Net;
using System.Reflection.PortableExecutable;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;

namespace GateKit.Mods;

/// <summary>Reproducible release assembly from explicit sources. Never executes a payload.</summary>
public static class ModHandoff
{
    static readonly StringComparer Names=StringComparer.OrdinalIgnoreCase;
    static readonly JsonSerializerOptions Fields=new(){PropertyNameCaseInsensitive=true,WriteIndented=true};
    static readonly Regex Markdown=new(@"(!?)\[([^\]\n]*(?:\[[^\]\n]*\][^\]\n]*)*)\]\(([^)\n]+)\)",RegexOptions.CultureInvariant);
    static readonly HashSet<string> Media=new([".jpg",".jpeg",".png",".webp",".mp4"],Names);
    static readonly HashSet<string> Reject=new([".ps1",".psm1",".bat",".cmd",".js",".vbs",".py",".pyc",".pyo",".pyw",".pyi",".ipynb",".sh"],Names);
    static readonly HashSet<string> Binary=new([".exe",".dll",".sys",".so",".dylib",".pdb",".lib",".a",".pak",".zip",".7z",".lsv"],Names);
    public sealed record Rule(string From,string To,string[]? Extensions=null,string[]? Exclude=null,string? Before=null);
    public sealed record Gallery(string Manifest,string Directory,string Title,int MaxImages,int MaxVideos);
    public sealed record Package(string Folder,string Source);
    public sealed record Plan(Rule[] Files,Dictionary<string,string> Pins,Gallery Gallery,Package[] Packages,string[]? Amd64=null,string[]? LinkedRoots=null);
    sealed record Card(string File,string Title,string Caption);
    static string Rel(string root,string file)=>Path.GetRelativePath(root,file).Replace('\\','/');
    static string Hash(string file){using var stream=File.OpenRead(file);return Convert.ToHexString(SHA256.HashData(stream));}
    static bool Under(string root,string path)
    {
        string rel=Path.GetRelativePath(Path.GetFullPath(root),Path.GetFullPath(path));
        return rel!=".."&&!Path.IsPathRooted(rel)&&!rel.StartsWith(".."+Path.DirectorySeparatorChar,StringComparison.Ordinal);
    }
    static string Inside(string root,string path)
    {
        var full=Path.GetFullPath(path,root);
        if(!Under(root,full))throw new InvalidDataException("Path leaves source or delivery: "+path);
        return full;
    }
    static void ValidatePath(string file)
    {
        if(Reject.Contains(Path.GetExtension(file))||file.Split('/','\\').Any(x=>Names.Equals(x,"__pycache__")))throw new InvalidDataException("Excluded script or cache: "+file);
    }
    static void PlainFile(string root,string file)
    {
        for(var at=file;Under(root,at)&&!Names.Equals(at,root);at=Path.GetDirectoryName(at)!)
            if((File.GetAttributes(at)&FileAttributes.ReparsePoint)!=0)throw new InvalidDataException("Unexpected symbolic link: "+at);
    }
    public static string Stage(string config,string project,string? support,string destination)
    {
        project=Path.GetFullPath(project);support=support==null?null:Path.GetFullPath(support);
        var final=Path.GetFullPath(destination);
        if(!Under(project,final)||Names.Equals(project,final))throw new InvalidDataException("Output must be below the project.");
        var parent=Path.GetDirectoryName(final)!;
        Directory.CreateDirectory(parent);
        PlainFile(project,parent);
        if(Directory.Exists(final))
        {
            PlainFile(project,final);
            if(!File.Exists(Path.Combine(final,"SHA256SUMS.txt")))throw new InvalidDataException("Existing output has no release checksum index.");
        }
        var plan=JsonSerializer.Deserialize<Plan>(File.ReadAllText(config),Fields)??throw new InvalidDataException(config);
        string Input(string path)=>path.StartsWith("@support/",StringComparison.Ordinal)?Inside(support??throw new InvalidDataException("Missing --support"),path[9..]):Inside(project,path);
        foreach(var pkg in plan.Packages)ModPack.Verify(Input(pkg.Folder),Input(pkg.Source));
        var temp=final+".incoming-"+Guid.NewGuid().ToString("N");
        Directory.CreateDirectory(temp);
        var origins=new Dictionary<string,string>(Names);
        var aliases=new Dictionary<string,string>(Names);
        void Copy(string source,string relative,string? before=null)
        {
            var target=Inside(temp,relative);
            ValidatePath(relative);
            PlainFile(Under(project,source)?project:support!,source);
            if(origins.TryGetValue(target,out var previous))
            {
                if(!Names.Equals(previous,source))throw new InvalidDataException("Ambiguous release target: "+relative);
                return;
            }
            origins[target]=source;aliases.TryAdd(source,target);
            Directory.CreateDirectory(Path.GetDirectoryName(target)!);
            if(before==null)File.Copy(source,target);
            else
            {
                var text=File.ReadAllText(source);int end=text.IndexOf(before,StringComparison.Ordinal);
                if(end<0)throw new InvalidDataException("Missing document boundary: "+source);
                File.WriteAllText(target,text[..end].TrimEnd()+"\n");
            }
        }
        try
        {
            foreach(var rule in plan.Files)
            {
                var src=Input(rule.From);
                if(rule.Extensions==null){Copy(src,rule.To,rule.Before);continue;}
                PlainFile(Under(project,src)?project:support!,src);
                var opt=new EnumerationOptions{RecurseSubdirectories=true,AttributesToSkip=FileAttributes.ReparsePoint,IgnoreInaccessible=false};
                foreach(var file in Directory.EnumerateFiles(src,"*",opt))
                {
                    string rel=Rel(src,file);
                    if(!rule.Extensions.Contains(Path.GetExtension(file),Names)||rel.Split('/').Any(part=>part is "bin" or "obj" or "__pycache__")||
                       (rule.Exclude?.Any(p=>Names.Equals(p,rel)||Names.Equals(p,Path.GetFileName(rel)))??false))continue;
                    Copy(file,rule.To.TrimEnd('/')+"/"+rel);
                }
            }
            var gallery=plan.Gallery;
            var galleryDir=Inside(temp,gallery.Directory);Directory.CreateDirectory(galleryDir);
            var gallerySource=Input(gallery.Manifest);
            var cards=JsonSerializer.Deserialize<Card[]>(File.ReadAllText(gallerySource),Fields)??[];
            var seen=new Dictionary<string,string>(Names);
            int videos=0;
            var html=new StringBuilder("<!doctype html><html lang=\"ru\"><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">");
            var title=WebUtility.HtmlEncode(gallery.Title);
            html.Append($"<title>{title}</title><style>body{{max-width:1100px;margin:auto;padding:1rem;background:#171818;color:#eee;font:17px/1.5 system-ui}}figure{{margin:2rem 0}}img,video{{width:100%;height:auto}}</style><h1>{title}</h1>");
            foreach(var card in cards)
            {
                var src=Path.GetFullPath(card.File,Path.GetDirectoryName(gallerySource)!);
                if(!Under(project,src)||new FileInfo(src).Length==0||!Media.Contains(Path.GetExtension(src)))throw new InvalidDataException("Invalid media: "+src);
                var name=Path.GetFileName(src);
                if(!seen.TryAdd(name,Hash(src)))throw new InvalidDataException("Duplicate gallery name: "+name);
                Copy(src,gallery.Directory+"/"+name);
                string href=WebUtility.HtmlEncode(Uri.EscapeDataString(name)),heading=WebUtility.HtmlEncode(card.Title);
                string element=Path.GetExtension(name).Equals(".mp4",StringComparison.OrdinalIgnoreCase)?$"<video controls preload=\"none\" src=\"{href}\"></video>":$"<a href=\"{href}\"><img src=\"{href}\" alt=\"{heading}\"></a>";
                if(Path.GetExtension(name).Equals(".mp4",StringComparison.OrdinalIgnoreCase))videos++;
                html.Append($"<figure><h2>{heading}</h2>{element}<figcaption>{WebUtility.HtmlEncode(card.Caption)}</figcaption></figure>");
            }
            if(cards.Length==0||videos>gallery.MaxVideos||cards.Length-videos>gallery.MaxImages)throw new InvalidDataException("Gallery counts outside configured bounds.");
            File.WriteAllText(Path.Combine(galleryDir,"index.html"),html.Append("</html>\n").ToString());
            File.WriteAllText(Path.Combine(galleryDir,"sha256.json"),JsonSerializer.Serialize(seen,Fields));
            var pages=new HashSet<string>(Names);
            while(origins.Keys.FirstOrDefault(p=>Path.GetExtension(p).Equals(".md",StringComparison.OrdinalIgnoreCase)&&!pages.Contains(p)) is {} doc)
            {
                pages.Add(doc);
                var dir=Path.GetDirectoryName(doc)!;
                var text=File.ReadAllText(doc);
                string rewritten=Markdown.Replace(text,m=>{
                    var url=m.Groups[3].Value.Trim('<','>');var parts=url.Split('#',2);var path=Uri.UnescapeDataString(parts[0]);
                    if(path==""||url.StartsWith("https:")||url.StartsWith("http:")||url.StartsWith("mailto:"))return m.Value;
                    string target=Path.GetFullPath(path,dir);
                    if(!(Under(temp,target)&&(File.Exists(target)||Directory.Exists(target))))
                    {
                        var src=Path.GetFullPath(path,Path.GetDirectoryName(origins[doc])!);
                        if(aliases.TryGetValue(src,out var staged))target=staged;
                        else if(Media.Contains(Path.GetExtension(src)))
                        {
                            var display=Path.Combine(galleryDir,Path.GetFileName(src));
                            if(!File.Exists(display))return m.Groups[2].Value+" (архивный кадр)";
                            target=display;
                        }
                        else if(Reject.Contains(Path.GetExtension(src)))return m.Groups[2].Value+" (архивная команда)";
                        else if(support!=null&&Under(Path.Combine(support,"home","state","instances"),src)&&File.Exists(src)&&new[]{".json",".csv",".txt"}.Contains(Path.GetExtension(src),Names))
                        {
                            var dest="docs/evidence/run-records/"+Rel(Path.Combine(support,"home","state","instances"),src);
                            Copy(src,dest);target=Inside(temp,dest);
                        }
                        else if((plan.LinkedRoots??[]).Any(r=>Under(Input(r),src)) && File.Exists(src) && new[]{".json",".csv",".tsv",".txt",".md",".lua",".sql",".patch",".cs",".cpp",".h",".csproj",".svg"}.Contains(Path.GetExtension(src),Names))
                        {
                            var dest=Rel(project,src);Copy(src,dest);target=Inside(temp,dest);
                        }
                        else throw new InvalidDataException("Unresolved local link: "+Rel(temp,doc)+" -> "+url);
                    }
                    var href=Rel(dir,target)+(parts.Length==2?"#"+parts[1]:"");
                    if(href.Contains(' '))href="<"+href+">";
                    return m.Groups[1].Value+"["+m.Groups[2].Value+"]("+href+")";
                });
                if(text!=rewritten)File.WriteAllText(doc,rewritten);
            }
            File.WriteAllText(Path.Combine(temp,"handoff-integrity.json"),JsonSerializer.Serialize(new {pins=plan.Pins,amd64=plan.Amd64??[],gallery=gallery.Directory},Fields));
            var all=Directory.GetFiles(temp,"*",SearchOption.AllDirectories).OrderBy(x=>Rel(temp,x),StringComparer.Ordinal);
            File.WriteAllLines(Path.Combine(temp,"SHA256SUMS.txt"),all.Select(f=>Hash(f)+"  "+Rel(temp,f)));
            var result=Verify(temp);
            var backup=final+".previous-"+Guid.NewGuid().ToString("N");
            if(Directory.Exists(final))Directory.Move(final,backup);
            try{Directory.Move(temp,final);}catch{if(Directory.Exists(backup)&&!Directory.Exists(final))Directory.Move(backup,final);throw;}
            return $"{result} Published {final}";
        }
        finally{if(Directory.Exists(temp))Directory.Delete(temp,true);}
    }
    static IEnumerable<string> DeliveryFiles(string root)
    {
        var pending = new Stack<string>();
        pending.Push(root);
        while (pending.TryPop(out var directory))
        {
            foreach (var entry in new DirectoryInfo(directory).EnumerateFileSystemInfos())
            {
                if ((entry.Attributes & FileAttributes.ReparsePoint) != 0)
                    throw new InvalidDataException("Unexpected symbolic link: " + entry.FullName);
                if (entry is DirectoryInfo) pending.Push(entry.FullName);
                else yield return entry.FullName;
            }
        }
    }
    public static string Verify(string folder)
    {
        var root=Path.GetFullPath(folder);
        var policy=JsonNode.Parse(File.ReadAllText(Inside(root,"handoff-integrity.json")))!;
        var hashes=new Dictionary<string,string>(Names);
        foreach(var line in File.ReadLines(Inside(root,"SHA256SUMS.txt")))
        {
            if(line.Length<67||line.Substring(64,2)!="  "||!line[..64].All(Uri.IsHexDigit)||!hashes.TryAdd(line[66..].Replace('\\','/'),line[..64]))throw new InvalidDataException("Malformed checksum index.");
        }
        var pins=policy["pins"]!.AsObject();
        var gallery=Inside(root,(string)policy["gallery"]!);
        var media=JsonNode.Parse(File.ReadAllText(Inside(gallery,"sha256.json")))!.AsObject();
        var files=DeliveryFiles(root).ToArray();
        if(files.Length!=hashes.Count+1)throw new InvalidDataException("Unexpected number of delivered files.");
        int links=0;
        foreach(var f in files)
        {
            PlainFile(root,f);var rel=Rel(root,f);if(rel=="SHA256SUMS.txt")continue;
            ValidatePath(rel);
            if(!hashes.TryGetValue(rel,out var hash)||!Names.Equals(hash,Hash(f)))throw new InvalidDataException("Checksum mismatch: "+rel);
            if(Binary.Contains(Path.GetExtension(f))&&!pins.ContainsKey(rel))throw new InvalidDataException("Unpinned binary: "+rel);
            if(Path.GetExtension(f).Equals(".md",StringComparison.OrdinalIgnoreCase))foreach(Match m in Markdown.Matches(File.ReadAllText(f)))
            {
                var url=m.Groups[3].Value.Trim('<','>').Split('#')[0];if(url==""||url.StartsWith("https:")||url.StartsWith("http:")||url.StartsWith("mailto:"))continue;
                var t=Path.GetFullPath(Uri.UnescapeDataString(url),Path.GetDirectoryName(f)!);
                if(!Under(root,t)||!File.Exists(t)&&!Directory.Exists(t))throw new InvalidDataException("Broken link: "+rel+" -> "+url);
                links++;
            }
        }
        foreach(var (key,value) in pins)if(!hashes.TryGetValue(key,out var h)||!Names.Equals(h,(string?)value))throw new InvalidDataException("Release pin mismatch: "+key);
        foreach(var key in policy["amd64"]!.AsArray())
        {
            using var pe=new PEReader(File.OpenRead(Inside(root,key!.GetValue<string>())));
            if(pe.PEHeaders.CoffHeader.Machine!=Machine.Amd64)throw new InvalidDataException("Expected AMD64 binary: "+key);
        }
        var indexedMedia = new HashSet<string>(Names);
        foreach (var (name, value) in media)
        {
            if (Path.GetFileName(name) != name || !Media.Contains(Path.GetExtension(name)) || !indexedMedia.Add(name))
                throw new InvalidDataException("Invalid gallery entry: " + name);
            if (!Names.Equals(Hash(Inside(gallery, name)), (string?)value))
                throw new InvalidDataException("Gallery item mismatch: " + name);
        }
        var referencedMedia = new HashSet<string>(Names);
        var html = File.ReadAllText(Inside(gallery, "index.html"));
        foreach (Match match in Regex.Matches(html, "(?:src|href)=\"([^\"]+)\"", RegexOptions.IgnoreCase))
            referencedMedia.Add(Uri.UnescapeDataString(WebUtility.HtmlDecode(match.Groups[1].Value)));
        if (!indexedMedia.SetEquals(referencedMedia))
            throw new InvalidDataException("Gallery references differ from its media index.");
        var contents = files.Where(file => Under(gallery, file)).Select(file => Rel(gallery, file));
        if (!new HashSet<string>(contents, Names).SetEquals(indexedMedia.Concat(["index.html", "sha256.json"])))
            throw new InvalidDataException("Unexpected gallery contents.");
        return $"Verified {hashes.Count} files, {pins.Count} pinned artifacts, {media.Count} gallery items, {links} local links.";
    }
}


