# D20 Loading Indicator's die on the first loading screen with a native DLL and no Script Extender

**Answer: yes, it can be done.** A small native DLL can run the game's own merge block at the client's first StartLoading. That is the same thing the fork's EarlyModInterface does. The DLL needs no Script Extender, and nothing is left in the game afterwards: its own merge at the end of LoadModule runs as always.

You cannot lift the fork's code as-is. It sits on SE's CoreLib: the symbol mapper and BinaryMappings.xml, the `Array<Module>`/`ls::Module` layouts, the `EoCClient` and mod manager accessors, the hook wrappers, the timeline and the logging. About 400–600 lines of it are worth porting.

## 1. How native DLLs get into BG3 without SE

| Route | How it loads | Notes |
|---|---|---|
| **DWrite.dll proxy** (SE's way) | `bin\DWrite.dll` is statically imported by the game, so Windows loads the one next to the exe first. SE's loader is `(Script Extender) BG3Updater` (`dllmain.cpp` + `DWriteWrapper.cpp`). It loads the real `%SystemRoot%\System32\DWrite.dll` and forwards `DWriteCreateFactory`, then starts the updater thread that loads `BG3ScriptExtender.dll`. | **Taken by SE.** A second DWrite.dll would replace SE's. Avoid this route, or chain to SE (call it as the "real" DLL). |
| **bink2w64.dll proxy** (Kassent's Native Mod Loader, Nexus #944) | Replaces the game's `bin\bink2w64.dll` (the real one is renamed). Plugins go in `bin\NativeMods`. | Game updates and Steam "verify files" put the original back. It touches the install. Source of the fork: https://github.com/gottyduke/NativeModLoader (also the PluginTemplate). |
| **Yet Another BG3 Native Mod Loader** (MolotovCherry, Nexus #3052) | Three modes: a watcher that injects into bg3 when it starts, a one-shot injector, and an "autostart" mode that needs small registry edits. It does not touch the install. Plugins go in `%LocalAppData%\Larian Studios\Baldur's Gate 3\Plugins`. | It is compatible with NativeModLoader plugins, and it works on Steam and GOG. https://github.com/MolotovCherry/Yet-Another-BG3-Native-Mod-Loader, https://www.nexusmods.com/baldursgate3/mods/3052 |
| Other proxies (version.dll, dxgi.dll, d3d11.dll, winmm.dll) | Generic proxy names. | **Not verified.** I did not read bg3_dx11.exe's import table, as briefed. Note that d3d11/dxgi only exist on the dx11 path and the Vulkan exe differs. |

**Recommendation:** ship the DLL as a NativeModLoader-style plugin. That gives a plain DLL with work in DllMain or an init thread, loaded by either NML or Yet Another BG3 NML. It also makes a proxy-name fight with SE impossible.

## 2. What the DLL must do

The fork's code to port:
- `(BG3GKSE) BG3Extender\Extender\Client\EarlyModUI.inl`: the `RunMergeBlock`, `ReadyForMerge`, `OnStartLoading` and `BeforeGameUIUpdate` logic and the GameUI offsets.
- `...\Extender\Client\GameModules.h/.inl`: at the first StartLoading, `LoadOrderedModules` is still empty. The fork calls `ls::ModManager::LoadModFromSettings` (+0x3BC88E0) once to fill it.
- `...\GameHooks\BinaryMappings.xml` around lines 619–740: the byte patterns.
- `...\GameHooks\EngineHooksFwdDecl.h` lines 56–65: the prototypes.
- `...\Extender\ScriptExtender.cpp` lines 188–190 and 540: the pre-hook on UpdateFromUI.
- `...\Extender\Client\ScriptExtenderClient.cpp` line 256: the call from the StartLoading listener.

Functions the DLL must find. All of them are prologue patterns, unique in bg3_dx11.exe build 25605617, each also found in bg3.exe:
- `gui::GameUI::UpdateFromUI` (+0x1210210): **hook it** (a pre-hook with Detours or MinHook). It runs on the interface's thread and holds the lock at GameUI+0x3038.
- `ui::ModManager::RegisterMods` (+0x20E56A0)
- `ui::TextureProvider::LoadTextureMetadataInternal` (+0x20F1260): needed if the die uses the mod's own textures.
- `Noesis::GUI::GetApplicationResources` (+0x4708D30)
- `Noesis::ResourceDictionary::GetMergedDictionaries` (+0x45C3E00)
- `gui::GameUI::ResetModdedLibs` (+0x12131F0)
- `ui::StateMachine::ApplyMods` (+0x20CC980)
- `ls::ModManager::LoadModFromSettings` (+0x3BC88E0)
- `ecl::gEoCClient`: an indirect reference via the `ecl::EoCClient::Update`/`GetEoCClient` patterns, BinaryMappings.xml around line 140. From it the DLL reads `client->ModManager` (`GetModManagerClient`, `GameDefinitions\Symbols.inl:3`) and the client's game state.

**Noesis:** nothing is exported. Noesis is statically linked, so every Noesis function has to be found by pattern. Besides the two above, the fork also maps `Noesis::GUI::LoadXaml`, through the call next to `"MainCanvas.xaml"` (BinaryMappings.xml line 1666; used in `Lua\Libs\ClientUI\NsHelpers.inl:1068`).

**Moment.** The fork splits the work in two:
1. At the first client StartLoading (its game-state listener), it takes the module set.
2. On the next `UpdateFromUI`, once the texture provider is set up (`GameUI+0x2B90 != null`, `+0x2D94 != 1`), it runs the block under `EnterCriticalSection(GameUI+0x3038)`. This happens before the state machine update that builds the loading screen widget.

A DLL without SE's game-state hook can do both steps inside the UpdateFromUI hook. Each call, it reads the client state (`EoCClient->GameStateMachine->CurrentState == StartLoading`). On the first such call where the GameUI is ready and the pending byte `+0x2D9A` is 0, it does three things once:
1. Calls `LoadModFromSettings` on the client manager.
2. Copies `LoadOrderedModules`, an `Array<ls::Module>` with a 0x118 stride.
3. Runs the block: `RegisterMods` → texture metadata loop → clear owner flag bit → `ResetModdedLibs(GetMergedDictionaries(GetApplicationResources()))` → `ApplyMods(ui+0x7C0, *(u32*)(ui+0x2D88))` → set the bit again → `ui[0x2D95] &= 0xF7`.

All of it goes inside `__try/__except`, as the fork does.

**Option (a) vs (b):**
- **(a) Call the game's own merge.** This is what the fork does and it is faithful: any enabled mod's GUI is merged the game's way, including the texture metadata and the state-machine mods. **Recommended.**
- **(b) Add one ResourceDictionary from D20 Loading Indicator's XAML.** This needs `GUI::LoadXaml` with a URI that the game's XamlProvider resolves into the mod's pak. I could not find how the game addresses a mod's GUI files outside `ui::ModManager` (they are registered by RegisterMods). Then `GetMergedDictionaries(appRes)->Add(dict)`; Noesis searches the last merged dictionary first. On top of that, the die's textures would still need `LoadTextureMetadataInternal`. Option (b) is narrower and more fragile, and it puts our own logic on top of the game. Only worth it if (a) misbehaves.

## 3. Risks

- **Game updates.** Every pattern and every GameUI offset (0x108/0x480/0x7C0/0x2B90/0x2D88..0x2D9A/0x3038, ModData 0xAA8) can move with a patch. The DLL must refuse to act if any symbol is missing or the exe's version or size is unknown. The game then merges at its own time; the fork does this with `AllowFail`. Offsets are the most fragile part: they are not pattern-derived.
- **dx11 vs Vulkan.** These are two executables at different addresses (bg3.exe+0x1211230 vs bg3_dx11.exe+0x1210210 for UpdateFromUI). The patterns match both, but the offsets have only been checked on dx11 build 25605617.
- **Steam vs GOG.** These are the same binaries per build as far as the loaders report: YABG3NML and SE both support both stores. GOG may lag Steam by a build, so pattern matching, not hardcoded RVAs, is what makes this work.
- **Anti-cheat.** BG3 has none. SE, NML and YABG3NML inject freely. Crossplay or multiplayer only needs the same mods (paks) on each side; a client-side UI merge does not change sync.
- **Conflict with SE (and the fork).** Do not use the DWrite.dll name. If `BG3ScriptExtender.dll` is loaded (`GetModuleHandleW`) and the fork has EarlyModInterface on, both would run RegisterMods early. The DLL should stand down when SE is present, or SE should stand down when the DLL is present. Otherwise the merge runs twice: probably harmless, since ResetModdedLibs resets first, but this is untested.
- **Crash dumps.** A fault inside the game's code under our call lands in Larian's crash reporter, with a foreign module on the stack. Wrapping each call in `__try/__except` contains faults but can leave the GameUI half-merged. In that case the game's own merge at the end of LoadModule repairs it.
- **Mod policy.** Larian's in-game mod manager (mod.io) ships paks only, never DLLs. D20 Loading Indicator's pak can stay on mod.io unchanged; the DLL would be an optional Nexus extra ("die from the first loading screen"). Without the DLL, the die appears from the second loading screen as now. Console players never get it.

## 4. Concrete plan

- **Files:**
  - `D20EarlyUI.dll`: a NativeModLoader plugin, so it works under NML (bink2w64) or Yet Another BG3 NML (no game files touched).
  - Optionally a bare proxy for users without a loader, under a name SE doesn't use. Which name is safe is unverified; check bg3_dx11.exe's imports on a copy.
- **Code:**
  1. A pattern scanner over the main module's `.text`, using the fork's patterns, plus the `EoCClient` global via its indirect `mov rax, cs:...` reference.
  2. MinHook or Detours (Detours is already in `(Script Extender) External\Detours`) on `UpdateFromUI`.
  3. A ported `EarlyModUI.inl` without SE types: raw offsets, plus a minimal `Array<T>{T* buf; u32 cap; u32 size;}` copy. Allocating `Array<Module>` must use the game's allocator, or the DLL must pass a pointer to the game's own `LoadOrderedModules`. **Simplest:** pass `&modManager->LoadOrderedModules` directly after `LoadModFromSettings`, and copy nothing.
  4. Bail-outs: unknown build, SE present, or a missing symbol.
  5. A log file next to the plugin.
- **Order of calls:**
  1. At DLL load, scan and hook (no game calls).
  2. In the `UpdateFromUI` pre-hook, find the first frame where the client state is StartLoading, the GameUI is ready and pending is 0.
  3. `LoadModFromSettings(clientModManager)`.
  4. `EnterCriticalSection(ui+0x3038)`.
  5. The merge block as above.
  6. `LeaveCriticalSection`.
  7. Never act again. The game's own merge follows at the end of LoadModule.
- **Effort:** about 1–2 days to port and verify on one build, using the GateKit start test (the d20 loading tests under `tests/startup/loading/`) with SE absent, plus about 0.5 day per later game patch for offsets. The pattern work is already done in the fork.
- **Lift as-is?** No. The logic and patterns lift almost line by line, but the SE scaffolding has to be replaced with roughly 150 lines of scanner, hook and raw structs.

**Not found or not verified:**
- bg3_dx11.exe's import table (other safe proxy names).
- The plugin ABI details of NML (Nexus #944 returned 403). The gottyduke PluginTemplate repo is the reference.
- How a mod's XAML URI resolves for option (b).

## Sources
- SE loader: `(Script Extender) BG3Updater\dllmain.cpp`, `(Script Extender) BG3Updater\DWriteWrapper.cpp`
- Fork: `(BG3GKSE) BG3Extender\Extender\Client\EarlyModUI.h/.inl`, `GameModules.h`, `GameHooks\BinaryMappings.xml`
- [Yet Another BG3 Native Mod Loader (GitHub)](https://github.com/MolotovCherry/Yet-Another-BG3-Native-Mod-Loader), [Nexus #3052](https://www.nexusmods.com/baldursgate3/mods/3052)
- [Native Mod Loader, Nexus #944](https://www.nexusmods.com/baldursgate3/mods/944) (bink2w64.dll; [GamePressure mirror](https://www.gamepressure.com/download/baldurs-gate-3-native-mod-loader-v1/z914938)), [gottyduke/NativeModLoader](https://github.com/gottyduke/NativeModLoader)
