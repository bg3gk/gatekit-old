# 3D in the game's interface: what Transform3D does

The game's NoesisGUI can draw an interface element as a plane in 3D, in perspective. This mod
tried it as a way to draw the die and kept its own traced projection instead. Here is what was
found in the game (patch 8 hotfix 9, DirectX 11), and why.

![Three probe squares on a loading screen](photos/noesis-3d-probe.png)

## How to write it

The 3D transforms are NoesisGUI's extensions, not WPF's. The game registers them as
`NoesisGUIExtensions.Element` (the attached property), `NoesisGUIExtensions.CompositeTransform3D` and
`NoesisGUIExtensions.MatrixTransform3D`. Its own XAML never uses them.

```xml
xmlns:noesis="clr-namespace:NoesisGUIExtensions;assembly=Noesis.GUI.Extensions"

<Grid>
    <noesis:Element.Transform3D>
        <noesis:CompositeTransform3D CenterX="50" CenterY="50" RotationY="60"/>
    </noesis:Element.Transform3D>
</Grid>

<DoubleAnimation Storyboard.TargetProperty="(noesis:Element.Transform3D).(noesis:CompositeTransform3D.RotationY)" .../>
```

Written as `UIElement.Transform3D` with an unprefixed `CompositeTransform3D`, the XAML loads without
an error and nothing turns: the type is not found under that name.

## What it does

- **It works and animates.** The red square is turned 60 degrees about Y. The green one turns
  continuously, a storyboard on `RotationY`, shown here mid-turn. Both are drawn in true perspective,
  per pixel.
- **The camera is the screen's.** The perspective is the view's own, its eye on the centre of the
  screen. An element in a corner of the screen, as the loading indicator is, is seen from the side: the
  red square is sheared towards the screen's centre rather than narrowed in place. Anything that moves
  towards the viewer also drifts towards the corner instead of growing in place.
- **No camera of one's own.** `MatrixTransform3D` (the blue square, given a perspective term) changed
  nothing visible: it takes an affine matrix, so an element cannot bring its own projection.

## Why the die does not use it

Drawn this way, the die would be seen obliquely from the middle of the screen, differently in every
widget that shows it: on the loading screen, in the saving notice and in the save list. Its lifting
faces would slide towards the corner. The die keeps its own camera instead. `build.cs` moves each face
in 3D and projects it through a camera centred on the die, then writes the exact 2D change of each face
as ordinary transforms (translation, rotation, skew, scale). That matches a true projection exactly at
every corner of every face, so at the die's size the difference inside a face cannot be seen. It also
draws the same in WPF, so `tools/render.cs` can show the die outside the game.
