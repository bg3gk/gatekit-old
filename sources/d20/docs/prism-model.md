# The Astral Prism from the game's own model

`tools/prism.cs` ray-traces the artefact from the game's own model and material. Those are Larian's
and are not part of this repository: each person extracts them from their own installed game into
`dist/prism/`, and only the rendered loop goes into the mod.

## What the game has

- The item is the root template `UNI_CONT_DEVIL_PuzzleBox_A` (the "Mysterious Artefact"). Its visual is
  `QUEST_Mysterious_Puzzlebox_A`, model
  `Generated/Public/Shared/Assets/Quest/Quest_Mysterious_Puzzlebox_ABC/Resources/QUEST_Mysterious_Puzzlebox_A.GR2`
  in `Models.pak`, with a skeleton: a bone for each of the twenty plates (`Box_Face_01_M`..`20`) and for
  each of the twelve spikes (`Spike_01_M`..`12`). Next to it are `..._Cinematic.GR2`,
  `..._Retracted_Spikes_A.GR2`, and the animations `CINE_SpikesIn` and Lae'zel's camp scene, where it
  explodes.
- Its material is `Base_GM_Pulse_VT`: a virtual texture, GTex `701e67f542c55a9bb52da969d1a53a3e` in the
  tile set `Albedo_Normal_Physical_7` (2048x2048, three layers: albedo, normal, physical), plus the pulse
  mask `Generated/Public/Shared/Assets/Effects/Textures/VFX_BC4_QUEST_Mysterious_Puzzlebox_A_GM_01.DDS`
  in `Textures.pak`.

## Extracting it

You need an LSLib release (https://github.com/Norbyte/lslib/releases; it runs on .NET 8, or on a newer
runtime with `DOTNET_ROLL_FORWARD=Major`; copy its `granny2.dll` next to `Tools/Divine.exe`) and
texconv (https://github.com/microsoft/DirectXTex/releases). `G` is the game's `Data` folder.

```
Divine.exe -g bg3 -a extract-package -s G/Models.pak -d model -x "*Mysterious_Puzzlebox*"
Divine.exe -g bg3 -a convert-model -s model/Generated/.../QUEST_Mysterious_Puzzlebox_A.GR2 -d dist/prism/QUEST_Mysterious_Puzzlebox_A.glb
Divine.exe -g bg3 -a extract-package -s G/VirtualTextures_N.pak -d vt -x "*.gts"            (every N)
Divine.exe -g bg3 -a extract-package -s G/VirtualTextures_N.pak -d vt -x "*701e67f542c55a9bb52da969d1a53a3e*"
dotnet run --project tools/vtextract -p:LSLibTools=<LSLib>/Tools -- extract vt/Generated/Public/VirtualTextures/Albedo_Normal_Physical_7.gts 701e67f542c55a9bb52da969d1a53a3e tex
texconv -f R8G8B8A8_UNORM -ft dds -m 1 tex/701e..._0.dds   -> dist/prism/albedo.dds   (_1 normal.dds, _2 physical.dds)
Divine.exe -g bg3 -a extract-package -s G/Textures.pak -d tex -x "*VFX_BC4_QUEST_Mysterious_Puzzlebox_A_GM_01.DDS"
texconv -f R8G8B8A8_UNORM -ft dds -m 1 -w 2048 -h 2048 .../VFX_BC4_..._GM_01.DDS             -> dist/prism/pulse.dds
```

(`tools/vtextract find <gtsDir> <gtex>` names the tile set and the page file a texture is in.)

Arcane's motes and Honour's flashing stars are the game's own effect sprites, from `Textures.pak`
(`Generated/Public/Shared/Assets/Effects/Textures/`), shrunk to 64x64:

```
texconv -f R8G8B8A8_UNORM -ft dds -m 1 -w 64 -h 64 .../VFX_BC4_Mask_Glow_Spark.DDS   -> dist/prism/spark.dds
texconv -f R8G8B8A8_UNORM -ft dds -m 1 -w 64 -h 64 .../VFX_BC4_Star_Mask_01.DDS      -> dist/prism/star.dds
```

## Rendering

```
dotnet run build.cs -- scene                         the variants' motion and colours
dotnet run tools/prism.cs -- AstralPrism 192 25 4    300 frames, 192 px, 16 rays a pixel (about 30 s on an RTX 4090)
dotnet run build.cs -- raytraced AstralPrism 192 25  -> dist/D20LoadingIndicator-AstralPrism-Raytraced.pak
dotnet run tools/prism.cs -- banner                  the four loops side by side: docs/media/raytraced.webm, .gif
```

Each plate's bone lifts it along its normal and tips it about an axis of its own; the spikes are
shortened to half the game's length along their own bones. The mesh is skinned on the CPU and traced
on the GPU (ILGPU) with the game's material: albedo, normal map, metal, roughness and occlusion, and
the pulse mask glowing in the variant's colour. The core inside pulses every 3 s. After the trace,
what glows gets a bloom and rays drawn out from the centre, so light bursts from the cracks and runes.
Honour's plates are made fully metal and more polished than the game's, mirroring the dark, with a
tall light passing in front every 6 s so a glint runs across them, and stars flashing on the gold.
Arcane has motes of magic circling the die and rising past it, some flashing into stars, hidden
where the die is in front of them.
Frames are 192 px, shown at 128 in the saving notice and at 192 on the loading screen, so the larger
die is never upscaled. In the game, the frames play from one sprite sheet through `ls:AnimatedImage` over the dark disc,
with the vector mod's turning rays and breathing halo behind.
