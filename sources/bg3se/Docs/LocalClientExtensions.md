# Local client Lua extensions

Set `ClientExtensionDirectory` in the guest’s Script Extender settings to an absolute directory controlled by the user. Each UTF-8 text file named `<module UUID>.lua` in that directory is a self-contained client entry point. Use a unique lowercase UUID and keep this directory separate from downloads, game packages, and writable mod data. The default empty setting disables discovery.

Additional Lua files can live under a sibling directory named after the same UUID. For example, `Ext.Require("Client/Effects.lua")` resolves `<UUID>/Client/Effects.lua` within this extension. Use exact relative names and forward slashes. Results are cached per owner and Lua state. Reparse points are skipped.

For example, a file named `15834320-8924-43af-a763-b208041a3727.lua` can contain:

```lua
Ext.Events.SessionLoaded:Subscribe(function()
    Ext.Log.Print("Loaded local extension " .. ModuleUUID)
end)
```

The client runs each entry once per game Lua state in its own mod environment, in filename order. A campaign module with the same UUID takes precedence. Keep each entry within 4 MiB. This entry point supplies Lua and the ordinary client APIs. Custom game resource banks require separate support. It adds no campaign module and no client/server message. Joining a vanilla host requires separate in-game verification.

Queries against a live item's UI flags use the ordinary client API within `Ext.UI.Defer`. [Item view-model access](API.md#extuigetitemviewmodelbooleanitem-property)

## Effect and material banks

`Ext.Resource.Get` looks up an existing typed resource. Both `Ext.ClientVisual.PlayEffectInScene` and `Ext.System.Effect:AddMaterial` consume existing resource identifiers. The audio bank loader deals with sound. A Lua extension directory does not introduce an engine search root or register new Effect and Material records.

For example, the VSWS scroll halos require two `_merged.lsf` declarations and nine LSFX files. Testing a stock effect through the public API establishes neither that the declarations were registered nor that the effect payloads are readable.

The offline symbol index contains the following Toolkit methods. The offsets identify GameEngine.dll and cannot be used as addresses in the Windows DX11 game.

| Toolkit method | Toolkit RVA |
| --- | --- |
| `ls::ResourceBank::CreatePackage(Path const&, bool)` | `0x599B90` |
| `ls::ResourceBank::LoadPackage(ResourcePackage*)` | `0x59AB30` |
| `ls::ResourceBank::DestroyPackage(FixedString const&)` | `0x59A250` |

Reproduce the inventory with `gatekit symbols find ResourceBank::CreatePackage`, then repeat for LoadPackage and DestroyPackage. Query `gatekit registry show ls::ResourceBank::CreatePackage` and the corresponding load and destroy names. The exact names had no committed or live entry at inspection. Before exposing a client API, observe the normal campaign load of both banks on DX11, establish how each payload path resolves and when the engine releases its references, then verify two owners can release independent packages without disturbing an active effect.
