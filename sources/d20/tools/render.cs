// Draws the mod's variants outside the game, with WPF: the XAML engine of Windows, which the game's
// NoesisGUI follows closely. Paths, gradients, effects, transforms and storyboards look as in the game;
// small differences (antialiasing, blur) are possible, so the last look is always in the game.
//
//   dotnet run tools/render.cs                  a window with every variant side by side, alive; it
//                                               rebuilds and reloads when src/ or build.cs change
//   dotnet run tools/render.cs -- banner        docs/media/banner.webm and banner.gif: one 12 s cycle of
//                                               every variant, captioned, looping seamlessly
//       [--fps 25] [--size 180] [--game <Baldur's Gate 3 folder>]
//
// It reads what `dotnet run build.cs` leaves in dist/ (each variant's Resources.xaml and variants.tsv).
// The captions are in the game's own bold typeface, Quadraat Offc Pro, read once from the installed
// game's Data/Game.pak into dist/fonts (never committed: it is Larian's). The banner is encoded by
// ffmpeg, which must be on PATH.
//
// The game starts each storyboard with a behavior on Loaded; this draws without the behaviors (WPF
// would need the Microsoft.Xaml.Behaviors package), starting every storyboard itself instead: freely
// in the window, and seeked to each frame's exact time for the banner, so no frame is ever dropped.
#:property TargetFramework=net10.0-windows
#:property UseWPF=true
#:property PublishAot=false
#:property PublishTrimmed=false
#:project ../../gatekit/external/lslib-core/LSLib.Core.csproj

using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Text.RegularExpressions;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Markup;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using LSLib.LS;

var repo = Path.GetFullPath(Path.Combine(AppContext.GetData("EntryPointFileDirectoryPath") as string ?? ".", ".."));
var banner = args.Contains("banner");
string Arg(string name, string fallback) { var i = Array.IndexOf(args, name); return i >= 0 && i + 1 < args.Length ? args[i + 1] : fallback; }
var fps = int.Parse(Arg("--fps", "25"), CultureInfo.InvariantCulture);
var size = double.Parse(Arg("--size", banner ? "180" : "220"), CultureInfo.InvariantCulture);
var game = Arg("--game", Environment.GetEnvironmentVariable("BG3_GAME") ?? @"C:\Program Files (x86)\Steam\steamapps\common\Baldurs Gate 3");

const double Cycle = 12;          // every period in the die divides it (build.cs)
const double Settled = 12;        // past every storyboard's first start: the loop is taken from here

var thread = new Thread(() =>
{
    var app = new Application { ShutdownMode = ShutdownMode.OnMainWindowClose };
    var font = GameFont(repo, game);
    if (banner)
    {
        Banner(repo, font, size, fps);
        return;
    }
    var window = new Window { Title = "D20 Loading Indicator", Background = new SolidColorBrush(Color.FromRgb(8, 7, 10)), SizeToContent = SizeToContent.WidthAndHeight };
    void Load(string status)
    {
        try
        {
            var row = Row(repo, font, size, out var storyboards);
            window.Content = row;
            window.UpdateLayout();
            foreach (var (sb, fe) in storyboards) sb.Begin(fe, true);
            window.Title = "D20 Loading Indicator - " + status;
        }
        catch (Exception e) { window.Title = "D20 Loading Indicator - " + e.Message; }
    }
    Load("loaded " + DateTime.Now.ToString("HH:mm:ss", CultureInfo.InvariantCulture));

    // Rebuild and reload whenever the sources change (a burst of saves makes one rebuild).
    var timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(400) };
    timer.Tick += async (_, _) =>
    {
        timer.Stop();
        window.Title = "D20 Loading Indicator - building...";
        var (ok, output) = await Task.Run(() => Run("dotnet", ["run", Path.Combine(repo, "build.cs")], repo));
        if (ok) Load("rebuilt " + DateTime.Now.ToString("HH:mm:ss", CultureInfo.InvariantCulture));
        else window.Title = "D20 Loading Indicator - build failed: " + output.Split('\n').LastOrDefault(l => l.Contains("error")) ;
    };
    var watchers = new[] { new FileSystemWatcher(Path.Combine(repo, "src")), new FileSystemWatcher(repo, "build.cs") };
    foreach (var w in watchers)
    {
        w.Changed += (_, _) => window.Dispatcher.Invoke(() => { timer.Stop(); timer.Start(); });
        w.EnableRaisingEvents = true;
    }
    app.Run(window);
});
thread.SetApartmentState(ApartmentState.STA);
thread.Start();
thread.Join();

// Every variant side by side: the die (the mod's BusyElement, built by build.cs) over its name in the
// variant's colour. Hands back every storyboard of every die with the element it belongs to.
static StackPanel Row(string repo, FontFamily font, double size, out List<(Storyboard, FrameworkElement)> storyboards)
{
    storyboards = [];
    var row = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(size * 0.12) };
    foreach (var line in File.ReadAllLines(Path.Combine(repo, "dist", "variants.tsv")))
    {
        var (id, title, colour) = (line.Split('\t')[0], line.Split('\t')[1], line.Split('\t')[2]);
        var xaml = File.ReadAllText(Path.Combine(repo, "dist", "stage", id, "Mods", "D20LoadingIndicator", "GUI", "Resources", "Resources.xaml"));
        // Without the behaviors: their triggers go (they only start storyboards and hide the game's
        // percentage), and so do the namespaces only they and the game's own classes use.
        xaml = Regex.Replace(xaml, @"<b:Interaction\.Triggers>.*?</b:Interaction\.Triggers>", "", RegexOptions.Singleline);
        xaml = Regex.Replace(xaml, @"\s+xmlns:(b|ls)=""[^""]*""", "");
        var resources = (ResourceDictionary)XamlReader.Parse(xaml);
        var die = new Control { Template = (ControlTemplate)resources["BusyElement"], Width = 128, Height = 128 };
        var cell = new StackPanel { Margin = new Thickness(size * 0.14, 0, size * 0.14, 0) };
        cell.Children.Add(new Viewbox { Width = size, Height = size, Child = die });
        cell.Children.Add(new TextBlock
        {
            Text = title, FontFamily = font, FontWeight = FontWeights.Bold, FontSize = size * 0.15,
            Foreground = new SolidColorBrush((Color)ColorConverter.ConvertFromString(colour)),
            HorizontalAlignment = HorizontalAlignment.Center, Margin = new Thickness(0, size * 0.1, 0, 0),
        });
        row.Children.Add(cell);
        die.ApplyTemplate();
        die.Measure(new Size(128, 128));
        die.Arrange(new Rect(0, 0, 128, 128));
        Collect(die, storyboards);
    }
    return row;
}

// The storyboards in the Resources of an element and of everything under it.
static void Collect(DependencyObject node, List<(Storyboard, FrameworkElement)> found)
{
    if (node is FrameworkElement fe)
        foreach (var value in fe.Resources.Values)
            if (value is Storyboard sb) found.Add((sb, fe));
    for (var i = 0; i < VisualTreeHelper.GetChildrenCount(node); i++) Collect(VisualTreeHelper.GetChild(node, i), found);
}

// One 12 s cycle, frame by frame: every storyboard seeked to the frame's time, the row drawn, the
// frames encoded to webm and GIF.
static void Banner(string repo, FontFamily font, double size, int fps)
{
    var row = Row(repo, font, size, out var storyboards);
    var root = new Border { Background = new SolidColorBrush(Color.FromRgb(8, 7, 10)), Child = row };
    root.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
    root.Arrange(new Rect(root.DesiredSize));
    var (w, h) = ((int)Math.Ceiling(root.ActualWidth / 2) * 2, (int)Math.Ceiling(root.ActualHeight / 2) * 2);
    foreach (var (sb, fe) in storyboards) sb.Begin(fe, true);

    var frames = Path.Combine(repo, "dist", "frames");
    if (Directory.Exists(frames)) Directory.Delete(frames, true);
    Directory.CreateDirectory(frames);
    var count = (int)Math.Round(Cycle * fps);
    RenderTargetBitmap Draw(double seconds)
    {
        var t = TimeSpan.FromSeconds(seconds);
        foreach (var (sb, fe) in storyboards) sb.SeekAlignedToLastTick(fe, t, TimeSeekOrigin.BeginTime);
        root.UpdateLayout();
        var bitmap = new RenderTargetBitmap(w, h, 96, 96, PixelFormats.Pbgra32);
        bitmap.Render(root);
        return bitmap;
    }
    byte[] Pixels(BitmapSource b) { var p = new byte[w * h * 4]; b.CopyPixels(p, w * 4, 0); return p; }
    byte[]? first = null;
    for (var i = 0; i < count; i++)
    {
        var bitmap = Draw(Settled + i / (double)fps);
        if (i == 0) first = Pixels(bitmap);
        var png = new PngBitmapEncoder();
        png.Frames.Add(BitmapFrame.Create(bitmap));
        using var file = File.Create(Path.Combine(frames, $"f{i:0000}.png"));
        png.Save(file);
    }
    // The seam: the frame one cycle after the first must be the first again, or the loop jumps.
    var again = Pixels(Draw(Settled + Cycle));
    var differ = Enumerable.Range(0, w * h).Count(p => Enumerable.Range(0, 4).Any(c => Math.Abs(again[p * 4 + c] - first![p * 4 + c]) > 2));
    Console.WriteLine($"{count} frames, {w}x{h}, {fps} fps; the seam: {differ} of {w * h} pixels differ between the first frame and one cycle later");

    var media = Path.Combine(repo, "docs", "media");
    Directory.CreateDirectory(media);
    var input = Path.Combine(frames, "f%04d.png");
    var rate = fps.ToString(CultureInfo.InvariantCulture);
    Encode(["-y", "-framerate", rate, "-i", input, "-c:v", "libvpx-vp9", "-b:v", "0", "-crf", "30", "-pix_fmt", "yuv420p", Path.Combine(media, "banner.webm")]);
    Encode(["-y", "-framerate", rate, "-i", input, "-vf", "fps=20,scale=720:-1:flags=lanczos,split[a][b];[a]palettegen=stats_mode=full[p];[b][p]paletteuse=dither=sierra2_4a", "-loop", "0", Path.Combine(media, "banner.gif")]);
    foreach (var f in new[] { "banner.webm", "banner.gif" })
        Console.WriteLine($"{Path.Combine(media, f)} ({new FileInfo(Path.Combine(media, f)).Length / 1024} KB)");

    static void Encode(string[] arguments)
    {
        var (ok, output) = Run("ffmpeg", arguments, null);
        if (!ok) throw new InvalidOperationException("ffmpeg failed:\n" + output);
    }
}

// The game's bold typeface: Quadraat Offc Pro, read from the installed game's Game.pak once.
static FontFamily GameFont(string repo, string game)
{
    var fonts = Path.Combine(repo, "dist", "fonts");
    string[] wanted = ["QuadraatOffcPro.ttf", "QuadraatOffcPro-Bold.ttf"];
    if (!wanted.All(f => File.Exists(Path.Combine(fonts, f))))
    {
        Directory.CreateDirectory(fonts);
        using var package = new PackageReader().Read(Path.Combine(game, "Data", "Game.pak"));
        foreach (var f in wanted)
        {
            var entry = package.Files.First(e => e.Name == "Public/Game/GUI/Assets/Fonts/QuadraatOffcPro/" + f);
            using var from = entry.CreateContentReader();
            using var to = File.Create(Path.Combine(fonts, f));
            from.CopyTo(to);
        }
    }
    return new FontFamily(new Uri(fonts + Path.DirectorySeparatorChar), "./#Quadraat Offc Pro");
}

static (bool Ok, string Output) Run(string file, string[] arguments, string? directory)
{
    var start = new ProcessStartInfo(file) { RedirectStandardOutput = true, RedirectStandardError = true, UseShellExecute = false, CreateNoWindow = true };
    if (directory is not null) start.WorkingDirectory = directory;
    foreach (var a in arguments) start.ArgumentList.Add(a);
    using var process = Process.Start(start)!;
    var output = process.StandardOutput.ReadToEndAsync();
    var error = process.StandardError.ReadToEndAsync();
    process.WaitForExit();
    return (process.ExitCode == 0, output.Result + error.Result);
}
