// Included inside ecl::lua::visual. The character editor owns a private
// render scene. Its local props can request the same ordinary DDS detail as
// a nearby world visual without creating a second object in the level.
struct EditorTextureRequest
{
    std::vector<int64_t> Tokens;
    Visual* SubjectVisual;
    Visual* OwnerVisual;
    Scene* SceneInstance;
    void* Cache;
    void* RequestMap;
    std::vector<uint64_t> TextureKeys;
};

struct EditorItemProp
{
    EntityHandle Subject;
    EntityHandle Owner;
    std::optional<EditorTextureRequest> Request;
};

static std::vector<EditorItemProp> gEditorItemProps;
static int64_t gNextTextureToken{1};

template <class T>
static T ReadTextureCacheField(void const* value, size_t offset)
{
    return *reinterpret_cast<T const*>(static_cast<uint8_t const*>(value) + offset);
}

static void* GetDX11TextureCache(StaticSymbols const& sym)
{
    if (!sym.ls__BaseApp__TextureCacheOwner || !sym.ls__TextureCache__SystemIndex) return nullptr;
    auto app = *sym.ls__BaseApp__TextureCacheOwner;
    auto index = *sym.ls__TextureCache__SystemIndex;
    // These displacements are part of the optional mapping signature.
    auto context = app ? ReadTextureCacheField<void*>(app, 0x1D8) : nullptr;
    auto systems = context ? ReadTextureCacheField<void*>(context, 0x30) : nullptr;
    return systems && index < 2048 ? ReadTextureCacheField<void*>(systems, index * 0xF8) : nullptr;
}

struct AppliedTextureBindingDX11
{
    uint64_t CacheKey;
    FixedString Name;
    int16_t Index;
    bool IsStub;
    uint8_t Padding;
};
static_assert(sizeof(AppliedTextureBindingDX11) == 16);
static_assert(offsetof(AppliedMaterial, Texture2DParams) == 0x188);
static_assert(offsetof(RenderableObject, AppliedMaterials) == 0xB0);

static std::vector<uint64_t> CollectTextureKeys(Visual const& visual)
{
    std::vector<uint64_t> keys;
    for (auto const& desc : visual.ObjectDescs) {
        if (!desc.Renderable) return {};
        for (auto material : desc.Renderable->AppliedMaterials) {
            if (!material) continue;
            auto const& textures = material->Texture2DParams;
            // The shared property-map type has an extra Vulkan pointer.
            auto bindings = reinterpret_cast<AppliedTextureBindingDX11 const*>(textures.data());
            for (uint32_t i = 0; i < textures.size(); ++i) {
                if (!bindings[i].IsStub) keys.push_back(bindings[i].CacheKey);
            }
        }
    }
    return keys;
}

static void RetireTextureRequest(EditorItemProp& prop)
{
    if (!prop.Request) return;
    auto const& request = *prop.Request;
    auto const& sym = GetStaticSymbols();
    auto cache = GetDX11TextureCache(sym);
    if (cache && cache == request.Cache && ReadTextureCacheField<void*>(cache, 0x23F0) == request.RequestMap) {
        // Native Visual::SetTextureLOD counts every non-stub binding, even
        // when multiple renderables refer to the same texture. Release exactly
        // that multiset; the scene or its current material may already be gone.
        for (auto key : request.TextureKeys) sym.ls__TextureCache__UpdateTextureLOD(cache, key, 0, 3, {});
    }
    prop.Request.reset();
}

std::optional<int64_t> AcquireVisualTextureLOD(lua_State* L, EntityHandle subject, EntityHandle owner)
{
    auto it = std::find_if(gEditorItemProps.begin(), gEditorItemProps.end(), [&](auto const& prop) {
        return prop.Subject == subject && prop.Owner == owner;
    });
    if (it == gEditorItemProps.end()) return {};
    auto& helpers = State::FromLua(L)->GetEntitySystemHelpers();
    auto scene = ResolveDummyScene(helpers, owner);
    if (!scene || ResolveDummyScene(helpers, subject) != scene) return {};
    auto visual = helpers.GetComponent<VisualComponent>(subject)->Visual;
    auto ownerVisual = helpers.GetComponent<VisualComponent>(owner)->Visual;
    if (it->Request) {
        auto& request = *it->Request;
        if (request.SubjectVisual == visual && request.OwnerVisual == ownerVisual && request.SceneInstance == scene) {
            auto token = gNextTextureToken++;
            request.Tokens.push_back(token);
            return token;
        }
        RetireTextureRequest(*it);
    }
    auto const& sym = GetStaticSymbols();
    if (!sym.ls__Visual__SetTextureLOD || !sym.ls__TextureCache__UpdateTextureLOD) return {};
    auto cache = GetDX11TextureCache(sym);
    auto map = cache ? ReadTextureCacheField<void*>(cache, 0x23F0) : nullptr;
    if (!map) return {};
    auto keys = CollectTextureKeys(*visual);
    if (keys.empty()) return {};
    auto id = gNextTextureToken++;
    it->Request.emplace(EditorTextureRequest{{id},visual,ownerVisual,scene,cache,map,std::move(keys)});
    sym.ls__Visual__SetTextureLOD(visual, 3, 0, {});
    return id;
}

bool ReleaseVisualTextureLOD(int64_t token)
{
    for (auto& prop : gEditorItemProps) {
        if (!prop.Request) continue;
        auto& tokens = prop.Request->Tokens;
        auto it = std::find(tokens.begin(), tokens.end(), token);
        if (it == tokens.end()) continue;
        tokens.erase(it);
        if (tokens.empty()) RetireTextureRequest(prop);
        return true;
    }
    return false;
}

static void UpdateEditorTextureRequests(ecs::EntitySystemHelpersBase& helpers)
{
    for (auto it = gEditorItemProps.begin(); it != gEditorItemProps.end();) {
        if (!helpers.GetComponent<TLPreviewDummy>(it->Subject)
            || !helpers.GetComponent<character_creation::DummyComponent>(it->Owner)) {
            RetireTextureRequest(*it);
            it = gEditorItemProps.erase(it);
            continue;
        }
        if (it->Request) {
            auto const& r = *it->Request;
            auto subject = helpers.GetComponent<VisualComponent>(it->Subject);
            auto owner = helpers.GetComponent<VisualComponent>(it->Owner);
            if (!subject || !owner || subject->Visual != r.SubjectVisual || owner->Visual != r.OwnerVisual
                || subject->Visual->Scene != r.SceneInstance || owner->Visual->Scene != r.SceneInstance
                || subject->Visual->SceneIndex < 0 || owner->Visual->SceneIndex < 0) RetireTextureRequest(*it);
        }
        ++it;
    }
}

void ClearEditorTextureRequests()
{
    for (auto& prop : gEditorItemProps) RetireTextureRequest(prop);
    gEditorItemProps.clear();
}
