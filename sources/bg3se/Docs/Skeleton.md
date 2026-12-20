# Skeleton bone lookup

`Skeleton:FindBoneIndex(name)` returns the zero-based index of a named bone in this
instantiated skeleton, or Lua `nil` if it has no bone of that name. Index 0 is valid.
Names use engine spelling and case. The lookup reads the skeleton's own bone array
and takes O(number of bones). Cache results for the lifetime of that rig if needed.

The index applies to bone attachments on this skeleton. Socket targets address a
separate array. Resolve the name again after the model or skeleton changes.

```lua
local visual = actor.Visual and actor.Visual.Visual
local slot = visual and visual.SkeletonSlots[1]
local skeleton = slot and slot.Skeleton
if skeleton then
    local hip = skeleton:FindBoneIndex("Dummy_Sheath_Hip_L")
    if hip ~= nil then
        Ext.Utils.Print("Left hip bone index", hip)
    end
end
```

The GateKit integration test `tests/equipment/skeleton_bones.lua` checks a missing
name and compares resolved indices against native bone attachments on a live actor.

## Reading an animated bone

`Skeleton:GetBoneModelTransform(index)` copies the current bone pose into a Lua
matrix. Pass the zero-based index returned by `FindBoneIndex`. Granny reads its
backup pose when no current pose exists. The method returns `nil` for an
invalid index, a missing pose or an unsupported skeleton implementation.

The result uses the standard Extender 4×4 format, a flat table in column-major
order. Elements 13 through 15 hold the translation in the visual's model space.
To express a point in world space, apply the owning visual's scale, rotation
and translation. Each call returns an independent snapshot of the current
animation. Keep the index only while the same skeleton owns it.

```lua
local skeleton = actor.Visual.Visual.SkeletonSlots[1].Skeleton
local chest = skeleton:FindBoneIndex("Chest_M")
local pose = chest and skeleton:GetBoneModelTransform(chest)
if pose then
    Ext.Utils.Print("Chest model position", pose[13], pose[14], pose[15])
end
```

The integration test `tests/equipment/skeleton_pose.lua` covers bounds,
snapshot ownership and live animation.
