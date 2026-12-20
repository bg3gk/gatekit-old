# D20 Loading Indicator

A Baldur's Gate 3 mod that replaces the game's loading indicator with a living d20.

![The four variants](docs/media/banner.gif)

([webm](docs/media/banner.webm), one 12 s cycle that loops seamlessly; drawn by `tools/render.cs`.)

## Four variants

Each variant is the astral prism, the artifact at the heart of the story: dark facets carved with runes
strain to tear away from a blazing core, light breaks out past them in rays, and claws stand at the
corners. They differ in colour and temper. Every colour is one of the game's own
(`DefaultTheme.Colours.xaml`).

- **Astral Prism.** Red-black, as the game shows it, and straining hard: the game's colour for story
  items (`storyColor` `#ff5a00`, `storyGradientBottom` `#813B15`).
- **Arcane.** Violet-black, with sparks of magic flashing all around the die: the game's purple
  (`guestColor` `#B355FF`, `guestAccent100` `#D49EFF`, `guestAccent00` `#32213F`).
- **Vanilla.** Bronze-black and calm, in the colours of the game's own interface (`accent00`..`accent100`,
  `baseColor` `#af8768`). Its facets swell out slowly instead of tugging.
- **Honour.** Gold-black, rich and polished, with a glint running over the die now and then: the game's
  legendary gold (`LegendaryGradientBottom` `#D18F00`, `specialColor`, `extraspecialColor`,
  `tempHPColor`). The Honour mode screens themselves keep their gold in pictures, not colours.

The four are one mod to the game (one folder, one UUID). Install one; installing another replaces it.

## Ray-traced from the game's own model

![The four variants ray-traced from the game's model](docs/media/raytraced.gif)

([webm](docs/media/raytraced.webm), one 12 s loop.) Each variant also comes ray-traced from the
artefact's own model and material in the game: its twenty plates lift off on their own bones, the
core inside pulses and its light leaks through the cracks as rays. Arcane has motes of magic circling
it, and Honour's plates are polished gold with a glint running across them and stars flashing on it;
both use the game's own effect sprites. The loop is pre-rendered on the GPU by `tools/prism.cs` and
played in the game from one sprite sheet by the game's own `ls:AnimatedImage`
([docs/prism-model.md](docs/prism-model.md)).

They carry the frames, 300 of them, so each comes in three sizes. All are in BC7, the compressed format
the game uses for its own interface, and all keep the full 25 frames a second:

| Package | Frames | Size | Looks |
|---|---|---|---|
| `-Raytraced-Fine.pak` | 192 px | 5.6 to 10 MB | as rendered (42 to 44 dB PSNR against the uncompressed frames) |
| `-Raytraced-Balanced.pak` | 160 px | 4 to 6.8 MB | a little softer up close; the same at the size the game draws it |
| `-Raytraced-Compact.pak` | 128 px | 2.5 to 4.4 MB | softer still up close, upscaled on the loading screen at 4K |

Arcane is the largest of each, as its motes leave little of the sheet empty. Uncompressed, the frames
took 15 to 33 MB.

![One frame, two times larger: the uncompressed render, Fine, Balanced, Compact](docs/photos/compression.png)

On the loading screen, either kind of die is drawn half as large again. The saving notice and the save
list keep it at its normal size.

![On the loading screen, and in the saving notice](docs/photos/sizes-in-game.png)

![The Astral Prism on a loading screen in the game](docs/photos/loading-screen.jpg)

## How it looks

- **A real d20 whose faces lift off.** The die is an icosahedron in perspective, one face to the viewer.
  In its own rhythm (every 1.5 to 3 s) each face lifts off as a face of a real die would if something
  inside pushed it out. It flies out along its own normal, tipping a little about an axis of its own,
  hangs for a moment, and the die pulls it home with a small bounce. Each face has a little thickness,
  its edge showing as it lifts, and its light comes from its angle to a light at the top left. The
  calm Vanilla swells its faces out and back slowly instead.
- A soft dark disc lies under the whole die, as the game's own indicator has one, so the die reads on
  any loading art.
- Where facets draw apart, the cuts open on the light inside the die, which pulses slowly too.
- Each facet carries a rune and a bevelled frame, after the astral prism's glyphs. The runes glow, and
  flare when their facet tears.
- The die shows no number, and the game's own percentage beside the indicator is hidden.

## Install

1. Get one of `D20LoadingIndicator-AstralPrism.pak`, `-Arcane.pak`, `-Vanilla.pak` or `-Honour.pak` (from
   the releases, or build them: see below).
2. Put it into the game's mods folder:
   `%LOCALAPPDATA%\Larian Studios\Baldur's Gate 3\Mods`.
3. Enable **D20 Loading Indicator** in the game's mod manager (or with BG3 Mod Manager), then restart
   the game.

It is an interface-only mod. It changes no game data, adds nothing to saves, and can be turned off at
any time.

## Script Extender: when the die appears

The mod needs no Script Extender. What differs is *when* the game applies mods' interfaces:

| Setup | The first loading screen after the game starts | Every load after that |
|---|---|---|
| No Script Extender, or the upstream [Script Extender](https://github.com/Norbyte/bg3se) | the game's own spinner, because the game merges mods' interfaces only when it has finished loading its modules, a few seconds into the load of the main menu | the die |
| GateKit's Script Extender build (BG3GKSE, with its `EarlyModInterface`) | the die, from the first frame | the die |

With the plain game you see the game's spinner once, during the very first load after the game
starts. From then on every loading screen and waiting notice shows the die.
[docs/native-dll.md](docs/native-dll.md) describes how a small native DLL could bring the die to the first
loading screen without any Script Extender. That DLL is not built.

## How it works

The game merges every enabled mod's `GUI/Resources/Resources.xaml` into the interface's application
resources. A key defined there replaces the game's key of the same name. This mod defines
`BusyElement`, the template every waiting widget draws its spinner from
(`Public/Game/GUI/Theme/DefaultShared.Styles.xaml`), so one file covers every place the game waits.

- The die is drawn with `Path`s, because this game's NoesisGUI draws no `Polygon`. Its animations are
  storyboards started on `Loaded`, as the game's own are. `build.cs` moves each face's corners in 3D
  every 40 ms of a lift, projects them, and writes the exact 2D change of the face as key frames on four
  nested transforms about its centroid (scale, skew, rotation, translation) and on its brush (the
  light). Its underside, the thickness, is traced the same way. The light inside and the halo are
  opacity pulses, and the rays, the sparks and the glint move or fade as whole shapes. All of these are
  cheap for the renderer.
- Every period divides 12 s, so after its first starts the whole die repeats itself every 12 s.
- The die is a real icosahedron in perspective, traced in `build.cs` into ordinary 2D transforms. The
  game can also draw elements in 3D itself, but from the screen's own camera, so a die in a corner would
  be seen from the side. [docs/noesis-3d.md](docs/noesis-3d.md) has what was tried and found.
- The rays and claws reach past the die, so the die is drawn smaller inside the indicator's square,
  and on a `Canvas`: a `Grid` clips each shape to its cell, which cut them off.
- The die's shadow is a still shape of its own, not an effect over the facets. NoesisGUI keeps an
  effect's result until what it covers changes, so a shadow over ten living facets would be drawn
  again on every frame, and the facets would stutter.
- The game's percentage text is hidden by the die itself. When the die loads inside the loading
  screen's `StackPanel` named `LoadingProgress`, a behavior collapses that panel's first child, the
  game's percentage `TextBlock`. The game's `LoadingScreen.xaml` is not replaced, so the mod works
  alongside other loading-screen mods and keeps working when the game changes that file.

```
src/Resources.xaml   BusyElement: the die, a template with a variant's palette and facets left as tokens
src/meta.lsx         the module: folder D20LoadingIndicator, UUID aafa91d8-ceb2-4cc1-a1a6-2c398676760f
build.cs             the variants' palettes, the facets (tones, pulls, runes, frames), claws, rays,
                     sparks, glint; packs
tools/render.cs      draws the variants outside the game: a live window, or the banner
tools/prism.cs       ray-traces the game's model on the GPU into a variant's loop, and the ray-traced banner
tools/vtextract/     pulls the model's texture out of the game's virtual textures
```

The loading screen's larger die comes from the same behavior that hides the percentage: inside
`LoadingProgress` it also sets the die's `ScaleTransform` to 1.5. Elsewhere the scale stays 1.

A packed variant holds `Mods/D20LoadingIndicator/meta.lsx` and
`Mods/D20LoadingIndicator/GUI/Resources/Resources.xaml`.

## Build

```
dotnet run build.cs
```

This writes `dist/D20LoadingIndicator-AstralPrism.pak`, `-Arcane.pak`, `-Vanilla.pak` and `-Honour.pak`
and needs the .NET 10 SDK. A variant is a palette in `build.cs`. The build fills the template's tokens with it,
computing each facet's two tones from the variant's base colour and the facet's light. The packages
are in the same format as the game's own: LSLib's version 18, LZ4-compressed. `build.cs` compiles
[LSLib](https://github.com/Norbyte/lslib) from source through a GateKit checkout next to this
repository (`../gatekit`). Without GateKit, LSLib's own command-line tool packs a variant's folder,
which the build leaves in `dist/stage/`:

```
Divine.exe -g bg3 -a create-package -s dist/stage/AstralPrism -d dist/D20LoadingIndicator-AstralPrism.pak -c lz4
```

The ray-traced packages (the model and textures are Larian's, so each person extracts them from their own
game first, see [docs/prism-model.md](docs/prism-model.md)):

```
dotnet run build.cs -- scene
dotnet run tools/prism.cs -- Honour 192 25 4         the loop, 192 px a frame (about 30 s on an RTX 4090)
dotnet run build.cs -- raytraced Honour 192 25 Fine  -> dist/D20LoadingIndicator-Honour-Raytraced-Fine.pak
                                                        (Balanced, Compact; no level: uncompressed BGRA)
dotnet run tools/prism.cs -- banner                  docs/media/raytraced.webm and .gif from dist/rt/*.rgba
```

The levels need [texconv](https://github.com/microsoft/DirectXTex/releases) on `PATH` or named by
`TEXCONV`. It encodes BC7 at its best quality on the GPU in a few seconds. Balanced and Compact are
area-resampled from the 192 px frames first, averaging with alpha so a glow's faint edge keeps its
colour. The sheet's DDS has to be named `.DDS`: under `.dds` the game silently draws nothing.

## Seeing it without the game

```
dotnet run tools/render.cs
```

This opens a window with every variant side by side, alive. It watches `src/` and `build.cs`: save
a change and the window rebuilds the mod and shows it a few seconds later. It draws with WPF, the XAML
engine of Windows, which the game's NoesisGUI follows closely, so the look is the game's up to small
differences in antialiasing and blur. The last check is always in the game.

```
dotnet run tools/render.cs -- banner     [--fps 25] [--size 180]
```

This writes `docs/media/banner.webm` and `banner.gif`: one 12 s cycle of every variant, captioned in
the variant's colour, which loops seamlessly. Every storyboard is set to each frame's exact time, so
no frame is dropped, and the tool reports how many pixels differ across the seam. The captions are
in the game's bold typeface, Quadraat Offc Pro, which the tool reads from the installed game's
`Data/Game.pak` into `dist/fonts`. It is never committed. Encoding needs ffmpeg.

## Compatibility

- Any other mod that defines `BusyElement` conflicts with this one, and **the one later in the load order
  wins**: the game merges mods' resources in load order, and a key is looked up from the last merged
  dictionary back. Checked with a test mod drawing a red square, in both orders. With this mod last,
  the die shows and the game's percentage is hidden. With the other mod last, its indicator shows
  and the game's percentage is back (this mod's template is never made, so nothing hides it).
  Nothing breaks either way.
- Loading-screen mods that replace `LoadingScreen.xaml` work alongside it, as long as they keep the
  game's `BusyElement` control. If they also drop the panel named `LoadingProgress`, their own percentage
  stays visible next to the die.
- Tested on patch 8 (hotfix 9), DirectX 11, with GateKit's Script Extender build.
