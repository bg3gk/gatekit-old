# A mod's own texture in BG3's interface (NoesisGUI XAML)

Proven in a game copy (`d20tex`, patch 8 build 25605617 era, GateKit SE `v34-start-map-2`): the
loading screen's `BusyElement` drawn from the mod's own DDS textures, still pictures and sprite sheets,
with no message box.

## The recipe

Files in the package (the folder name is the mod's `Folder` from `meta.lsx`; here `D20LoadingIndicator`):

```
Mods/D20LoadingIndicator/meta.lsx
Mods/D20LoadingIndicator/GUI/Resources/Resources.xaml      the XAML (BusyElement and the rest)
Mods/D20LoadingIndicator/GUI/metadata.lsf                  binary LSF, one entry per texture (below)
Mods/D20LoadingIndicator/GUI/Assets/D20Tex/checker.DDS     the textures
Mods/D20LoadingIndicator/GUI/Assets/D20Tex/sheet.DDS
```

1. **The texture**: a `.DDS` file anywhere under `Mods/<Folder>/GUI/` (here `GUI/Assets/...`). Formats
   that load (all shown in photos): uncompressed 32-bit BGRA8 with the legacy header (pixel format
   flags RGB|ALPHAPIXELS, 32 bits, masks R 00ff0000 G 0000ff00 B 000000ff A ff000000), BC3/DXT5
   with the legacy header (fourcc `DXT5`), and BC7 with the DX10 header (DXGI 98 `BC7_UNORM`, dimension
   3, array size 1) as the game's own GUI textures are. One mip (`mipcount` 1) is enough.
2. **The metadata**: `Mods/<Folder>/GUI/metadata.lsf`, a binary LSF (an LSX text under that name does
   not load). Its LSX view, the shape of the game's own `DiceSet01.pak` `Mods/DiceSet_01/GUI/metadata.lsf`:

   ```xml
   <save>
     <version major="4" minor="0" revision="9" build="319" />
     <region id="config">
       <node id="config"><children>
         <node id="entries"><children>
           <node id="Object">
             <attribute id="MapKey" type="FixedString" value="Assets/D20Tex/checker.png" />
             <children>
               <node id="entries">
                 <attribute id="h" type="int16" value="256" />
                 <attribute id="mipcount" type="int8" value="1" />
                 <attribute id="w" type="int16" value="256" />
               </node>
             </children>
           </node>
           <!-- one Object per texture -->
         </children></node>
       </children></node>
     </region>
   </save>
   ```

   `MapKey` is the texture's path under `GUI/` **with the extension `.png`**, though the file in the
   package is `.DDS`. **The extension's case matters**: a file named `.dds` (as texconv writes it) is
   silently not drawn, the same texture renamed `.DDS` is (seen with a 2304x2176 BC7 sprite sheet,
   which also shows that BC7 sides need not be powers of two). `w`, `h` are its pixel size (int16), `mipcount` its mip count (int8).
3. **The XAML address**: `pack://application:,,,/<Folder>;component/<path under GUI with .png>`, e.g.
   `<Image Source="pack://application:,,,/D20LoadingIndicator;component/Assets/D20Tex/checker.png"/>`.
   The game's own XAML addresses its modules the same way (`/Core;component/...` = `Public/Game/GUI`,
   `/MainUI;component/...`, `/PhotoMode;component/...`).

`tex.cs` here does all of it: `dotnet run tex.cs -- pak <modDir> <out.pak> <stageDir> name:w:h:frames:format...`
writes the DDS files (bgra, bc3, bc7), the metadata (LSX, converted to LSF by LSLib) and packs the mod.

## Sprite sheets

Two ways, both shown playing in photos (`mod-basic`):

- **A clipped window**: a `Canvas` 128x128 with `Canvas.Clip` `RectangleGeometry 0,0,128,128`, holding an
  `Image` of the whole sheet whose `TranslateTransform` X and Y jump frame to frame with
  `DiscreteDoubleKeyFrame`s, the storyboard in `Image.Resources`, started by `b:ControlStoryboardAction`
  on `Loaded` (see `mod-basic/.../Resources.xaml`).
- **The game's own player, `ls:AnimatedImage`** (`DefaultShared.Styles.xaml`, used by the dice rolls):
  `<ls:AnimatedImage Template="{StaticResource BaseAnimatedImage}" ClipSize="128,128" Time="0:0:0.1"
  RepeatBehavior="Forever" Visibility="Visible" Source="pack://.../sheet.png"/>`. It plays the frames
  row by row (left to right, top to bottom) on its own, one per `Time`; `BaseAnimatedImage` draws a frame
  at its pixel size (`ClipSize`), `SizedAnimatedImage` stretches it into `Width`/`Height`. Other
  properties: `Frame`, `LastFrame`, `HoldLastFrame`, `RepeatBehavior="1x"`, trigger `AnimationEnded`.
  No storyboard, no key frames: the better choice for a pre-rendered animation.

## Limits and sizes

Measured in the copy (`mod-limits`, photos r2_*):

| texture | format | file (raw DDS) | result |
|---|---|---|---|
| 256x256 checker | BC7 | 65,684 B | drawn |
| 256x256 checker | BC3/DXT5 | 65,664 B | drawn |
| 512x512, 4x4 frames | BC7 | 262,292 B | drawn, played by the clipped window |
| 4096x4096, 8x8 frames of 512 | BGRA8 | 67,108,992 B | drawn, played by ls:AnimatedImage |
| 8192x8192, 8x8 frames of 1024 | BC7 | 67,109,012 B | drawn, played |
| 8192x8192, 8x8 frames of 1024 | BGRA8 | 268,435,584 B | drawn, played |
| 16384x16384, 8x8 frames of 2048 | BC7 | 268,435,604 B | **not drawn** (silently: empty place, no box, no log line) |

- **Largest texture that shows: 8192x8192.** 16384 does not, in BC7 at least (the BGRA 16384 would be 1 GB
  and was not tried). Keep a sheet at 8192 or below; the game's own largest GUI sheet is 2048x2048.
- Bytes per pixel: BGRA8 4, BC7 and BC3 1 (BC7 is the game's own choice, better quality than BC3).
  A 2048x2048 sheet (e.g. 8x8 frames of 256, or 4x4 of 512) is 16 MB in BGRA8, 4 MB in BC7.
- In the .pak (LZ4): the synthetic test pictures shrink to almost nothing (`mod-basic`: 1.3 MB of DDS ->
  171,640 B pak; `mod-limits`: about 720 MB of DDS -> 6.5 MB pak). Real rendered art compresses far less:
  plan with the raw sizes above. Real BC7 data barely compresses.
- Time: no clear cost measured. Playable after 31 s (small mod), 54 s (the 720 MB limits mod), 101 s
  (small mod again): the copy's start time varies more than the textures change it.

**The metadata entry is required, its sizes are not checked** (`tex.cs` spec field 6, photos r3_*):
a texture left out of `metadata.lsf` is not drawn (nothing shows, no box); a texture listed with a
wrong `w`/`h` (64x64 for a 256x256) is drawn whole and right. A GUI `Assets` folder with no
`metadata.lsf` at all raises the blocking "No metadata" message box (earlier attempt).

The interface texture metadata of all mods was loaded early by GateKit's Script Extender here
("Early mods' interface: ... 12 mods' texture metadata loaded" in the log). Without that Script
Extender the game loads mods' interfaces later (README: the very first loading screen shows the
game's spinner); not tested here.

## Photos

In `E:\bg3gk\home\scratch\d20tex\photos` (1942x1136 window frames, the indicator at the bottom right,
each 128-unit picture drawn about 64 px wide at 1920x1080):

- `r1_05.png`, `r1_06.png`, `r1_07.png` (`mod-basic`): left to right the checker (BGRA8 still), the
  sheet through the clipped window, the sheet in `ls:AnimatedImage`; the sheets change frame between
  photos (violet, blue, cyan, the white bar walking).
- `r2_08.png`, `r2_09.png`, `r2_11.png` (`mod-limits`): left to right G (512 BC7, clipped window),
  F (8192 BGRA8), an empty place where E (16384 BC7) should be, D (BC3 checker), C (BC7 checker),
  B (4096 BGRA8), A (8192 BC7); every sheet changes frame between photos, E never appears.
- `r3_08.png`, `r3_10.png` (metadata test): the checker with a wrong size in its metadata shows; the
  sheet left out of the metadata shows nowhere (the game's percentage text is no longer covered).
