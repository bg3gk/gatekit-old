#include <stdafx.h>
#include <Extender/ScriptExtender.h>
#include <Extender/Shared/ExtensionState.h>
#include <Extender/Version.h>
#include <fstream>
#include <filesystem>
#include <set>
#include <CoreLib/JsonLibs.h>

namespace bg3se::lua::debug
{
    // Lua/Libs/Debug.inl
    void OnExtenderTick(bool server);
}

namespace bg3se
{
    std::unordered_set<std::string_view> ExtensionStateBase::sAllFeatureFlags = {
        "Osiris",
        "Lua",
        "Preprocessor"
    };

    char const* sContextNames[] = {
        "Uninitialized",
        "Game",
        "Load"
    };

    static_assert(std::size(sContextNames) == (unsigned)ExtensionStateContext::Max + 1);

    char const* ContextToString(ExtensionStateContext ctx)
    {
        return sContextNames[(unsigned)ctx];
    }

    ExtensionStateBase& ExtensionStateBase::FromLua(lua_State* L)
    {
        return lua::State::FromLua(L)->GetExtensionState();
    }

    ExtensionStateBase::ExtensionStateBase(bool isServer)
        : server_(isServer),
        entityHelpers_(isServer ? (ecs::EntitySystemHelpersBase&)gExtender->GetServer().GetEntityHelpers() : gExtender->GetClient().GetEntityHelpers()),
        userVariables_(isServer, entityHelpers_),
        modVariables_(isServer)
    {}

    ExtensionStateBase::~ExtensionStateBase()
    {}

    void ExtensionStateBase::Reset()
    {
        time_t tm;
        OsiRng.seed(time(&tm));
    }

    void ExtensionStateBase::LoadConfigs()
    {
        auto modManager = GetModManager();
        if (modManager == nullptr) {
            OsiErrorS("Mod manager not available");
            return;
        }

        unsigned numConfigs{ 0 };
        for (auto const& mod : modManager->LoadOrderedModules) {
            auto dir = mod.Info.Directory;
            auto configFile = "Mods/" + dir + "/ScriptExtender/Config.json";
            auto reader = GetStaticSymbols().MakeFileReader(configFile);

            if (reader.IsLoaded()) {
                ExtensionModConfig config;
                if (LoadConfig(mod, reader.ToString(), config)) {
                    std::stringstream featureFlags;
                    for (auto const & flag : config.FeatureFlags) {
                        featureFlags << flag << " ";
                    }

                    INFO("    '%s': SE v%d; flags: %s", mod.Info.Name.c_str(),
                        config.MinimumVersion, featureFlags.str().c_str());

                    if (config.MinimumVersion == 0) {
                        OsiError("Module '" << mod.Info.Name << ":");
                        OsiError("Specifying RequiredVersion in ScriptExtender/Config.json is mandatory.");
                        continue;
                    }

                    if (config.ModTable.empty()) {
                        OsiError("Module '" << mod.Info.Name << ":");
                        OsiError("Module must specify a ModTable in ScriptExtender/Config.json.");
                        continue;
                    }

                    if (config.MinimumVersion > CurrentVersion) {
                        OsiError("Module '" << mod.Info.Name << " is targeting version v" << config.MinimumVersion << " that's more recent than the current version!");
                    }

                    if (config.MinimumVersion != 0 && config.MinimumVersion > MergedConfig.MinimumVersion) {
                        MergedConfig.MinimumVersion = config.MinimumVersion;
                        HighestVersionMod = &mod;
                    }

                    for (auto const & flag : config.FeatureFlags) {
                        MergedConfig.FeatureFlags.insert(flag);
                    }

                    numConfigs++;

                    modConfigs_.insert(std::make_pair(mod.Info.ModuleUUIDString.GetString(), config));
                }
            }
        }

        if (numConfigs > 0) {
            std::stringstream featureFlags;
            for (auto const & flag : MergedConfig.FeatureFlags) {
                featureFlags << flag << " ";
            }

            DEBUG("Merged config: SE v%d; flags: %s",
                MergedConfig.MinimumVersion, featureFlags.str().c_str());
        }

        if (CurrentVersion < MergedConfig.MinimumVersion && HighestVersionMod != nullptr) {
            std::stringstream msg;
            msg << "Module \"" << HighestVersionMod->Info.Name << "\" requires extension version "
                << MergedConfig.MinimumVersion << "; current version is v" << CurrentVersion;
            gExtender->GetLibraryManager().ShowStartupError(msg.str().c_str(), false, true);
        }
    }

    using namespace rapidjson;

    bool LoadModConfig(Module const& mod, Document& json, ExtensionModConfig& config);

    bool ExtensionStateBase::LoadConfig(Module const & mod, STDString const & configText, ExtensionModConfig & config)
    {
        Document root;
        if (root.Parse(configText.data()).HasParseError()) {
            OsiError("Unable to parse configuration for mod '" << mod.Info.Name << "'");
            return false;
        }

        return LoadModConfig(mod, root, config);
    }

    std::optional<bool> GetConfigBool(Value const& node, std::string_view const& key)
    {
        auto v = node.FindMember(key.data());
        if (v != node.MemberEnd()) {
            if (v->value.IsBool()) {
                return v->value.GetBool();
            } else {
                OsiError("Config option '" << key << "' should be a boolean.");
            }
        }

        return {};
    }

    std::optional<int32_t> GetConfigInt(Value const& node, std::string_view const& key)
    {
        auto v = node.FindMember(key.data());
        if (v != node.MemberEnd()) {
            if (v->value.IsInt()) {
                return v->value.GetInt();
            } else {
                OsiError("Config option '" << key << "' should be an integer.");
            }
        }

        return {};
    }

    std::optional<STDString> GetConfigString(Value const& node, std::string_view const& key)
    {
        auto v = node.FindMember(key.data());
        if (v != node.MemberEnd()) {
            if (v->value.IsString()) {
                return v->value.GetString();
            } else {
                OsiError("Config option '" << key << "' should be a string.");
            }
        }

        return {};
    }

    bool LoadModConfig(Module const & mod, Document& json, ExtensionModConfig & config)
    {
        auto version = GetConfigInt(json, "RequiredVersion");
        if (version) {
            config.MinimumVersion = (uint32_t)*version;
        }

        auto modTable = GetConfigString(json, "ModTable");
        if (modTable) {
            config.ModTable = *modTable;
        }

        auto featureFlags = json.FindMember("FeatureFlags");
        if (featureFlags != json.MemberEnd() && featureFlags->value.IsArray()) {
            for (auto const & flag : featureFlags->value.GetArray()) {
                if (flag.IsString()) {
                    auto flagStr = flag.GetString();
                    if (ExtensionStateBase::sAllFeatureFlags.find(flagStr) != ExtensionStateBase::sAllFeatureFlags.end()) {
                        config.FeatureFlags.insert(STDString(flagStr));
                    } else {
                        ERR("Feature flag '%s' not supported!", flagStr);
                    }
                } else {
                    ERR("Garbage found in FeatureFlags array");
                }
            }
        }

        return true;
    }

    bool ExtensionStateBase::HasFeatureFlag(char const * flag) const
    {
        return MergedConfig.FeatureFlags.find(flag) != MergedConfig.FeatureFlags.end();
    }

    void ExtensionStateBase::OnGameSessionLoading()
    {
        modVariables_.OnSessionLoading();

        LuaVirtualPin lua(*this);
        if (lua) {
            lua->OnGameSessionLoading();
        }
    }

    void ExtensionStateBase::OnGameSessionLoaded()
    {
        LuaVirtualPin lua(*this);
        if (lua) {
            lua->OnGameSessionLoaded();
        }
    }

    void ExtensionStateBase::OnModuleLoadStarted()
    {
        lua::EmptyEventParams params;
        ThrowEvent<ModuleLoadStartedEvent>(params);
    }

    void ExtensionStateBase::OnStatsStructureLoaded()
    {
        lua::EmptyEventParams evt;
        ThrowEvent<StatsStructureLoadedEvent>(evt);
    }

    void ExtensionStateBase::OnStatsLoaded()
    {
        lua::EmptyEventParams params;
        ThrowEvent<StatsLoadedEvent>(params);
    }

    void ExtensionStateBase::OnModuleResume()
    {
        lua::EmptyEventParams params;
        ThrowEvent<ModuleResumeEvent>(params);
    }

    void ExtensionStateBase::OnResetCompleted()
    {
        lua::EmptyEventParams params;
        ThrowEvent<ResetCompletedEvent>(params);
    }

    void ExtensionStateBase::OnUpdate(GameTime const& time)
    {
        time_ = time;

        // The memory instrument's watches and freezes are served every tick, with or without a
        // Lua state, so a load or a reset does not leave one armed and unserved
        lua::debug::OnExtenderTick(server_);

        LuaVirtualPin lua(*this);
        if (lua) {
            lua->OnUpdate(time);
        }

        userVariables_.Update();
        modVariables_.Update();
    }


    void ExtensionStateBase::IncLuaRefs()
    {
        luaMutex_.lock();
        if (++luaRefs_ == 1) {
            se_assert(owningThread_ == 0);
            owningThread_ = GetCurrentThreadId();
        } else {
            se_assert(owningThread_ == GetCurrentThreadId());
        }
    }

    void ExtensionStateBase::DecLuaRefs(bool releaseVm)
    {
        se_assert(luaRefs_ > 0);
        se_assert(owningThread_ == GetCurrentThreadId());
        if (--luaRefs_ == 0) {
            owningThread_ = 0;
        }

        if (luaRefs_ == 0 && LuaPendingDelete && releaseVm) {
            LuaResetInternal();
        }

        luaMutex_.unlock();
    }

    void ExtensionStateBase::RequestLuaReset(ExtensionStateContext nextContext, bool startup)
    {
        nextContext_ = nextContext;
        RequestLuaReset(startup);
    }

    void ExtensionStateBase::RequestLuaReset(bool startup)
    {
        if (LuaPendingDelete) {
            OsiWarn("State delete is already pending!");
        }

        LuaPendingDelete = true;
        if (startup) {
            LuaPendingStartup = true;
        }

        if (luaRefs_ == 0) {
            LuaResetInternal();
        } else {
            OsiWarn("Lua state deletion deferred (" << luaRefs_ << " references still alive)");
        }
    }

    void ExtensionStateBase::AddPostResetCallback(PostResetCallback callback)
    {
        luaPostResetCallbacks_.push_back(callback);
    }

    std::optional<STDString> ExtensionStateBase::ResolveModScriptPath(STDString const& modNameGuid, STDString const& fileName)
    {
        auto mod = GetModManager()->FindModByNameGuid(modNameGuid.c_str());
        if (mod == nullptr) {
            OsiError("Mod does not exist or is not loaded: " << modNameGuid);
            return {};
        }

        return ResolveModScriptPath(*mod, fileName);
    }

    STDString ExtensionStateBase::ResolveModScriptPath(Module const& mod, STDString const& fileName)
    {
        STDString path("Mods/");
        path += mod.Info.Directory;
        path += "/ScriptExtender/Lua/";
        path += fileName;
        return path;
    }

    std::optional<int> ExtensionStateBase::LuaLoadExternalFile(STDString const & path)
    {
        std::ifstream f(path.c_str(), std::ios::in | std::ios::binary);
        if (!f.good()) {
            OsiError("File does not exist: " << path);
            return {};
        }

        f.seekg(0, std::ios::end);
        auto length = f.tellg();
        f.seekg(0, std::ios::beg);
        STDString s((uint32_t)length, '\0');
        f.read(s.data(), length);
        f.close();

        LuaVirtualPin lua(*this);
        if (!lua) {
            OsiErrorS("Called when the Lua VM has not been initialized!");
            return {};
        }

        return lua->LoadScript(s, path);
    }

    std::optional<int> ExtensionStateBase::LuaLoadGameFile(FileReaderPin & reader, STDString const & scriptName, int globalsIdx)
    {
        if (!reader.IsLoaded()) {
            OsiErrorS("Attempted to load script from invalid file reader");
            return {};
        }

        LuaVirtualPin lua(*this);
        if (!lua) {
            OsiErrorS("Called when the Lua VM has not been initialized!");
            return {};
        }

        return lua->LoadScript(reader.ToString(), scriptName, globalsIdx);
    }

    std::optional<int> ExtensionStateBase::LuaLoadGameFile(STDString const & path, STDString const & scriptName, 
        bool warnOnError, int globalsIdx)
    {
        auto reader = GetStaticSymbols().MakeFileReader(path);
        if (!reader.IsLoaded()) {
            if (warnOnError) {
                OsiError("Script file could not be opened: " << path);
            }
            return {};
        }

        loadedFiles_.insert(std::make_pair(scriptName, path));
        auto fullPath = GetStaticSymbols().ToPath(path, PathRootType::Data);
        loadedFileFullPaths_.insert(std::make_pair(scriptName, fullPath));

        auto result = LuaLoadGameFile(reader, scriptName.empty() ? path : scriptName, globalsIdx);

        if (!result) {
            auto it = loadedFiles_.find(scriptName);
            if (it != loadedFiles_.end()) {
                loadedFiles_.erase(it);
            }

            auto fit = loadedFileFullPaths_.find(scriptName);
            if (fit != loadedFileFullPaths_.end()) {
                loadedFileFullPaths_.erase(fit);
            }
        }

        return result;
    }

    std::optional<int> ExtensionStateBase::LuaLoadModScript(STDString const & modNameGuid, STDString const & fileName, 
        bool warnOnError, int globalsIdx)
    {
        auto mod = GetModManager()->FindModByNameGuid(modNameGuid.c_str());
        if (mod == nullptr) {
            OsiError("Mod does not exist or is not loaded: " << modNameGuid);
            return {};
        }

        auto path = ResolveModScriptPath(*mod, fileName);

        STDString scriptName = mod->Info.Directory;
        if (scriptName.length() > 37) {
            // Strip GUID from end of dir
            scriptName = scriptName.substr(0, scriptName.length() - 37);
        }
        scriptName += "/" + fileName;

        return LuaLoadGameFile(path, scriptName, warnOnError, globalsIdx);
    }

    std::optional<int> ExtensionStateBase::LuaLoadBuiltinFile(STDString const & path, bool warnOnError, int globalsIdx)
    {
        auto file = gExtender->GetLuaBuiltinBundle().GetResource(path);
        if (!file) {
            if (warnOnError) {
                OsiError("Builtin Lua script file could not be opened: " << path);
            }
            return {};
        }

        LuaVirtualPin lua(*this);
        if (!lua) {
            OsiErrorS("Called when the Lua VM has not been initialized!");
            return {};
        }

        auto scriptName = STDString("builtin://") + path;
        return lua->LoadScript(*file, scriptName, globalsIdx);
    }

    std::optional<int> ExtensionStateBase::LuaLoadFile(STDString const & path, STDString const & scriptName, 
        bool warnOnError, int globalsIdx)
    {
        if (path.starts_with("builtin://")) {
            return LuaLoadBuiltinFile(path.substr(10), warnOnError, globalsIdx);
        } else {
            return LuaLoadGameFile(path, scriptName, warnOnError, globalsIdx);
        }
    }

    void ExtensionStateBase::LuaResetInternal()
    {
        OPTICK_EVENT(Optick::Category::IO);
        // Make sure that we won't get destroyed during startup/shutdown
        IncLuaRefs();

        if (IsServer()) {
            gExtender->GetClient().UpdateServerProgress("Lua Init");
        } else {
            gExtender->GetClient().UpdateClientProgress("Lua Init");
        }

        se_assert(LuaPendingDelete);
        se_assert(luaRefs_ == 1);

        LuaPendingDelete = false;

        // Destroy previous instance first to make sure that no dangling
        // references are made to the old state while constructing the new
        ShutdownLuaState();
        OsiMsg("LUA VM reset");
        InitializeLuaState();

        if (LuaPendingStartup) {
            LuaPendingStartup = false;
            BootstrapLua();
        }

        for (auto const& cb : luaPostResetCallbacks_) {
            cb();
        }

        luaPostResetCallbacks_.clear();

        // Prevent Lua state deletion during startup; it would most likely lead to an infinite delete loop
        if (LuaPendingDelete) {
            LuaPendingDelete = false;
            OsiError("Lua state deletion requested during startup? Weird");
        }

        DecLuaRefs(false);
    }

    void ExtensionStateBase::BootstrapLua()
    {
        OPTICK_EVENT(Optick::Category::IO);
        LuaVirtualPin lua(*this);
        if (!lua) {
            OsiErrorS("Called when the Lua VM has not been initialized!");
            return;
        }

        auto modManager = GetModManager();
        if (modManager == nullptr) {
            OsiErrorS("Could not bootstrap Lua modules - mod manager not available");
            return;
        }

        lua::Restriction restriction(*lua, lua::RestrictionFlag::All);
        for (auto const& mod : modManager->LoadOrderedModules) {
            auto configIt = modConfigs_.find(mod.Info.ModuleUUIDString);
            if (configIt != modConfigs_.end()) {
                auto const & config = configIt->second;
                if (config.FeatureFlags.find("Lua") != config.FeatureFlags.end()) {
                    if (gExtender->GetClient().IsInContext()) {
                        gExtender->GetClient().UpdateClientProgress(mod.Info.Name);
                    } else {
                        gExtender->GetClient().UpdateServerProgress(mod.Info.Name);
                    }

                    if (context_ == ExtensionStateContext::Game) {
                        LuaLoadGameBootstrap(config, mod);
                    } else if (context_ == ExtensionStateContext::Load) {
                        LuaLoadPreinitBootstrap(config, mod);
                    } else {
                        ERR("Bootstrap request with Uninitialized extension context?");
                    }
                }
            }
        }

        auto const& configured = gExtender->GetConfig().ClientExtensionDirectory;
        if (!IsServer() && context_ == ExtensionStateContext::Game) {
            OsiMsg("Local client extension discovery: " << (configured.empty() ? STDString("(disabled)") : ToUTF8(configured)));
        }
        if (!IsServer() && context_ == ExtensionStateContext::Game && !configured.empty()) {
            // Read only the explicitly trusted directory outside the game's virtual FS.
            // Campaign packages cannot replace a local bootstrap of the same name.
            namespace fs = std::filesystem;
            std::error_code ec;
            fs::path root(configured);
            std::set<fs::path> files;
            if (root.is_absolute()) {
                for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
                    if (it->path().extension() == L".lua" && fs::is_regular_file(it->symlink_status(ec))
                            && !(GetFileAttributesW(it->path().c_str()) & FILE_ATTRIBUTE_REPARSE_POINT)) {
                        files.insert(it->path());
                    }
                }
            }
            if (!root.is_absolute() || ec) {
                OsiErrorS("ClientExtensionDirectory must be an accessible absolute directory");
            } else for (auto const& file : files) {
                auto id = ToUTF8(file.stem().wstring());
                if (id.size() != 36 || !Guid::ParseGuidString(id.c_str())) {
                    OsiError("Invalid local client extension UUID: " << id);
                    continue;
                }
                bool conflict = false;
                for (auto const& mod : modManager->LoadOrderedModules) {
                    if (mod.Info.ModuleUUIDString && _stricmp(mod.Info.ModuleUUIDString.GetString(), id.c_str()) == 0) {
                        conflict = true;
                        break;
                    }
                }
                if (conflict) {
                    OsiError("Local extension UUID already belongs to a campaign module: " << id);
                    continue;
                }
                auto readSource = [](fs::path const& path) -> std::optional<STDString> {
                    std::ifstream input(path, std::ios::binary | std::ios::ate);
                    auto length = input.tellg();
                    if (length < 0 || length > 4 * 1024 * 1024) return {};
                    STDString source(static_cast<uint32_t>(length), '\0');
                    input.seekg(0);
                    if (!input.read(source.data(), static_cast<std::streamsize>(length)) || source.find('\0') != STDString::npos) return {};
                    return source;
                };
                auto source = readSource(file);
                if (!source) {
                    OsiError("Cannot read local client extension: " << id);
                    continue;
                }
                auto directory = file.parent_path() / file.stem();
                bool valid = true;
                if (fs::exists(directory, ec)) {
                    valid = fs::is_directory(fs::symlink_status(directory, ec))
                        && !(GetFileAttributesW(directory.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT);
                    for (fs::recursive_directory_iterator it(valid ? directory : fs::path{}, ec), end;
                            valid && !ec && it != end; it.increment(ec)) {
                        auto const& path = it->path();
                        if (GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) {
                            it.disable_recursion_pending();
                            continue;
                        }
                        if (path.extension() != L".lua" || !it->is_regular_file(ec)) continue;
                        auto contents = readSource(path);
                        if (!contents) { valid = false; break; }
                        auto key = ToUTF8(path.lexically_relative(directory).generic_wstring());
                        if (!lua->CallExt("_RegisterLocalClientSource", lua::RestrictionFlag::All,
                            id.c_str(), key.c_str(), contents->c_str())) {
                            OsiError("Could not register local Lua source " << id << "/" << key);
                            valid = false;
                            break;
                        }
                    }
                }
                if (!valid || ec) {
                    OsiError("Cannot load local client source directory: " << id);
                    ec.clear();
                    continue;
                }
                if (lua->CallExt("_LoadLocalClientExtension", lua::RestrictionFlag::All, id.c_str(), source->c_str())) {
                    OsiMsg("Loaded local client extension " << id);
                } else {
                    OsiError("Failed to bootstrap local client extension " << id);
                }
            }
        }
        lua->FinishStartup();
    }

    void ExtensionStateBase::LuaLoadGameBootstrap(ExtensionModConfig const& config, Module const& mod)
    {
        auto bootstrapFileName = GetBootstrapFileName();
        auto const& sym = GetStaticSymbols();

        auto bootstrapPath = ResolveModScriptPath(mod, bootstrapFileName);
        if (!bootstrapPath.empty() && sym.FileExists(bootstrapPath)) {
            LuaVirtualPin lua(*this);
            auto L = lua->GetState();
            lua::push(L, mod.Info.ModuleUUIDString);
            lua_setglobal(L, "ModuleUUID");

            OsiMsg("Loading bootstrap script: " << bootstrapPath);
            PerfTimer timer;
            lua->LoadBootstrap(bootstrapFileName, config.ModTable);
            auto took = timer.time();
            if (PERF_SHOULD_REPORT(Load, took)) {
                PERF_REPORT(Load, took, "Loading %s for mod %s took %lld ms", bootstrapFileName, mod.Info.Name.c_str(), took / 1000);
            }

            lua::push(L, nullptr);
            lua_setglobal(L, "ModuleUUID");
        }
    }

    void ExtensionStateBase::LuaLoadPreinitBootstrap(ExtensionModConfig const& config, Module const& mod)
    {
        auto bootstrapFileName = "BootstrapModule.lua";
        auto const& sym = GetStaticSymbols();

        auto path = ResolveModScriptPath(mod, bootstrapFileName);
        if (!sym.FileExists(path)) {
            return;
        }

        LuaVirtualPin lua(*this);
        auto L = lua->GetState();
        lua::push(L, mod.Info.ModuleUUID);
        lua_setglobal(L, "ModuleUUID");

        OsiMsg("Loading preinit bootstrap script: " << path);
        PerfTimer timer;
        lua->LoadBootstrap(bootstrapFileName, config.ModTable);
        auto took = timer.time();
        if (PERF_SHOULD_REPORT(Load, took)) {
            PERF_REPORT(Load, took, "Loading %s for mod %s took %lld ms", bootstrapFileName, mod.Info.Name.c_str(), took / 1000);
        }

        lua::push(L, nullptr);
        lua_setglobal(L, "ModuleUUID");
    }

    ExtensionStateBase* GetCurrentExtensionState()
    {
        return gExtender->GetCurrentExtensionState();
    }
}
