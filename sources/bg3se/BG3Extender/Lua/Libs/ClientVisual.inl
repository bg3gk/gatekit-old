#include <unordered_map>
#include <GameDefinitions/Components/Timeline.h>
#include <GameDefinitions/Components/Visual.h>
#include <GameDefinitions/Animation.h>
#include <GameDefinitions/Skeleton.h>
#include <Extender/Client/IMGUI/ClothReadback.h>
#include <Extender/Client/IMGUI/VulkanRigidReadback.h>
#include <Extender/Client/IMGUI/VulkanClothReadback.h>
#include <Extender/Client/IMGUI/DX11VisualClip.h>
#include <Extender/Client/IMGUI/AttachmentClip.h>
#include <Extender/Client/IMGUI/ProjectedClipSurface.h>
#include <Lua/Libs/TriangleMeshQuery.h>
#include <GameDefinitions/Components/Effect.h>
#include <GameDefinitions/Components/Level.h>
#include <GameDefinitions/Components/Coverage.h>

/// <lua_module>Visual</lua_module>
BEGIN_NS(ecl::lua::visual)

// A figure that exists on the client only, built the way the game's timeline system builds the
// figures of a cinematic that have no entity of the level behind them (the adventurers of the
// main menu, the extras of a dialog): a timeline dummy made from a root template. The steps are
// the game's own, in its order:
//
//   ecl::TLPreviewDummyHelpers::CreateDummy          a new client entity with a uuid, a
//                                                    TimelineTransform and a TLPreviewDummy
//   ecl::TLPreviewDummyHelpers::SetupDummy           the components a dummy of that kind carries
//   ecl::TLPreviewDummyHelpers::PrePrepareDummy      the look of the template: visual resource,
//                                                    equipment, name
//   ecl::TLPreviewDummyHelpers::LoadDummy            asks the visual system to load the visual
//   ecl::TLPreviewDummyHelpers::AttachDummyToScene   once it is loaded, puts it into the level's
//                                                    scene (the timeline system does this in the
//                                                    callback of its load; here it is done on the
//                                                    client tick after the visual appears)
//
// No server entity is made and nothing is replicated. A level must be loaded on the client; the
// main menu has one.

// The object the game hands to LoadDummy to be told the load ended: a reference-counted holder of
// a function. `Block` points at `Functions` (the call, a copy, and a move that destroys when given
// no destination), `State` and `Event` are the game's, `RefCount` frees it at zero.
struct DummyLoadCallback
{
    void** Block;
    void* Functions[3];
    uint64_t Captures[4];
    uint32_t State;
    HANDLE Event;
    int32_t RefCount;
};

static_assert(sizeof(DummyLoadCallback) == 0x58, "the game allocates this object with 0x58 bytes");

void DummyLoadEnded()
{
    // Nothing: the tick looks for the loaded visual by itself
}

void** DummyLoadCallbackCopy(void*, void** from, void** to)
{
    to[0] = from[0];
    to[1] = from[1];
    to[2] = from[2];
    return to;
}

void** DummyLoadCallbackMove(void*, void** from, void** to)
{
    if (to == nullptr) return nullptr;
    return DummyLoadCallbackCopy(nullptr, from, to);
}

struct PendingDummy
{
    EntityHandle Entity;
    std::optional<glm::vec3> Position;
    std::optional<glm::quat> Rotation;
    std::optional<float> Scale;
    std::optional<EntityHandle> SceneOwner;
    bool TransformWritten{ false };
    uint32_t TicksUnseen{ 0 };
};

std::vector<PendingDummy> gPendingDummies;

// The visual scene of the level the client is in, where the game itself reads it for its dummies
void* GetClientLevelScene()
{
    auto levelManager = GetStaticSymbols().ecl__LevelManager;
    if (levelManager == nullptr || *levelManager == nullptr) return nullptr;
    auto level = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(*levelManager) + 0x90);
    if (level == nullptr) return nullptr;
    return *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(level) + 0x28);
}

// Resolve the live owner again after streaming. A preview scene can be
// destroyed while an equipment model is loading.
static Scene* ResolveDummyScene(ecs::EntitySystemHelpersBase& helpers, std::optional<EntityHandle> owner)
{
    if (!owner) return static_cast<Scene*>(GetClientLevelScene());
    auto visual = helpers.GetComponent<VisualComponent>(*owner);
    if (!visual || !visual->Visual || visual->Visual->SceneIndex < 0) return nullptr;
    return visual->Visual->Scene;
}

bool ShareVisualScene(lua_State* L, EntityHandle a, EntityHandle b)
{
    auto& helpers = State::FromLua(L)->GetEntitySystemHelpers();
    auto scene = ResolveDummyScene(helpers, a);
    return scene && scene == ResolveDummyScene(helpers, b);
}

#include "ClientVisualTextureLOD.inl"

// Cooperative writer ownership. Entity handles distinguish render copies; never
// retain or dereference an attachment array element across an engine rebuild.
struct AttachmentClaim {
    EntityHandle Parent;
    EntityHandle Child;
    Visual* ParentVisual;
    int64_t Token;
};
static std::unordered_map<Visual*, AttachmentClaim> gAttachmentClaims;
static std::unordered_map<int64_t, Visual*> gClaimSubjects;
static int64_t gNextClaimToken{1};

bool ReleaseAttachmentClaim(int64_t token)
{
    auto found = gClaimSubjects.find(token);
    if (found == gClaimSubjects.end()) return false;
    gAttachmentClaims.erase(found->second);
    gClaimSubjects.erase(found);
    return true;
}

void ClearAttachmentClaims()
{
    gAttachmentClaims.clear();
    gClaimSubjects.clear();
}

static UserReturn ClaimRefused(lua_State* L, char const* reason)
{
    push(L, nullptr);
    lua_pushstring(L, reason);
    return 2;
}

static bool HasAttachment(Visual* parent, Visual* child)
{
    if (parent) {
        for (auto const& attachment : parent->Attachments)
            if (attachment.Visual == child) return true;
    }
    return false;
}

UserReturn TryClaimAttachment(lua_State* L, EntityHandle parent, EntityHandle child)
{
    auto& helpers = State::FromLua(L)->GetEntitySystemHelpers();
    auto p = helpers.GetComponent<VisualComponent>(parent);
    auto c = helpers.GetComponent<VisualComponent>(child);
    if (!p || !c || !c->Visual || !HasAttachment(p->Visual,c->Visual)) return ClaimRefused(L,"unavailable");
    auto previous = gAttachmentClaims.find(c->Visual);
    if (previous != gAttachmentClaims.end()) {
        auto const& claim = previous->second;
        auto oldParent = helpers.GetComponent<VisualComponent>(claim.Parent);
        auto oldChild = helpers.GetComponent<VisualComponent>(claim.Child);
        if (oldParent && oldChild && oldParent->Visual == claim.ParentVisual
            && oldChild->Visual == c->Visual && HasAttachment(oldParent->Visual, c->Visual))
            return ClaimRefused(L,"busy");
        ReleaseAttachmentClaim(previous->second.Token);
    }
    auto token = gNextClaimToken++;
    gAttachmentClaims.emplace(c->Visual, AttachmentClaim{parent, child, p->Visual, token});
    gClaimSubjects.emplace(token, c->Visual);
    push(L, token);
    return 1;
}

// Called on every client tick: writes the place asked for and attaches each dummy whose visual
// has been loaded to the level's scene, as the timeline system does when its load ends.
void UpdateDummies(ecs::EntitySystemHelpersBase& helpers)
{
    if (!gEditorItemProps.empty()) UpdateEditorTextureRequests(helpers);
    if (gPendingDummies.empty()) return;

    auto const& sym = GetStaticSymbols();
    ecs::EntityWorld* world = helpers.GetEntityWorld();
    if (sym.ecl__TLPreviewDummyHelpers__AttachDummyToScene == nullptr || world == nullptr) {
        gPendingDummies.clear();
        return;
    }

    for (auto it = gPendingDummies.begin(); it != gPendingDummies.end(); ) {
        auto dummy = helpers.GetComponent<TLPreviewDummy>(it->Entity);
        if (dummy == nullptr) {
            // Not there yet (made this frame), or destroyed
            if (++it->TicksUnseen > 120) {
                it = gPendingDummies.erase(it);
            } else {
                ++it;
            }
            continue;
        }

        it->TicksUnseen = 0;
        if (!it->TransformWritten) {
            auto transform = helpers.GetComponent<TransformComponent>(it->Entity);
            if (transform != nullptr) {
                if (it->Position) transform->Transform.Translate = *it->Position;
                if (it->Rotation) transform->Transform.RotationQuat = *it->Rotation;
                it->TransformWritten = true;
            }
        }

        auto visual = helpers.GetComponent<VisualComponent>(it->Entity);
        if (visual == nullptr || visual->Visual == nullptr) {
            ++it;
            continue;
        }

        auto scene = ResolveDummyScene(helpers, it->SceneOwner);
        if (!scene) {
            sym.ecl__TLPreviewDummyHelpers__DestroyDummy(&world, it->Entity.Handle);
            it = gPendingDummies.erase(it);
            continue;
        }
        if (it->Position) visual->Visual->SetWorldTranslate(*it->Position);
        if (it->Rotation) visual->Visual->SetWorldRotate(*it->Rotation);
        if (it->Scale) visual->Visual->SetWorldScale(glm::vec3(*it->Scale));
        sym.ecl__TLPreviewDummyHelpers__AttachDummyToScene(&world, dummy, scene);
        it = gPendingDummies.erase(it);
    }
}

/// Ext.ClientVisual.CreateDummy(template, [position], [rotation], [timelineType])
///
/// Builds a figure on the client only, from a character root template, with the functions the
/// game's timeline system builds its own dummies with (the adventurers of the main menu are such
/// dummies). Answers the new entity at once; its `Visual` is filled a few frames later, when the
/// game has loaded the look, and the figure is then put into the level's scene at `position`
/// ({x, y, z}) turned by `rotation` (a quaternion {x, y, z, w}). `timelineType` is the game's
/// `eoc::timeline::ETimelineType` the dummy is made for (default 1, what a dialog's dummies carry).
///
/// The entity carries `TLPreviewDummy`, `TimelineActorData`, `Visual`, `AnimationBlueprint` and
/// the other components of a timeline dummy; no timeline owns it, so nothing moves or hides it:
/// move it with `entity.Visual.Visual:SetWorldTranslate` and `:SetWorldRotate`. The server knows
/// nothing of it and it is not saved. Remove it with `Ext.ClientVisual.DestroyDummy`.
///
/// `nil` and an error line when the template is not a character root template, when no level is
/// loaded on the client, or when the game's functions were not found.
enum class TemplateDummyKind { Character, Item, Light, Scenery };

static std::optional<EntityHandle> CreateTemplateDummy(lua_State* L, FixedString templateId, std::optional<glm::vec3> position,
    std::optional<glm::quat> rotation, std::optional<uint8_t> timelineType, TemplateDummyKind what, std::optional<float> scale = {}, std::optional<EntityHandle> sceneOwner = {})
{
    if (scale && (!std::isfinite(*scale) || *scale <= 0)) return {};
    if (sceneOwner && !GetStaticSymbols().ecl__TLPreviewDummyHelpers__DestroyDummy) return {};
    auto const& sym = GetStaticSymbols();
    if (sym.ecl__TLPreviewDummyHelpers__CreateDummy == nullptr || sym.ecl__TLPreviewDummyHelpers__SetupDummy == nullptr
        || sym.ecl__TLPreviewDummyHelpers__PrePrepareDummy == nullptr || sym.ecl__TLPreviewDummyHelpers__LoadDummy == nullptr
        || sym.ecl__TLPreviewDummyHelpers__AttachDummyToScene == nullptr
        || sym.ls__gGlobalResourceManager == nullptr || *sym.ls__gGlobalResourceManager == nullptr) {
        ERR("CreateDummy(): not available in this version of the game");
        return {};
    }

    auto bank = sym.GetGlobalTemplateBank();
    auto tmpl = bank != nullptr ? bank->Templates.get_or_default(templateId) : nullptr;
    if (tmpl == nullptr) {
        ERR("CreateDummy(): no root template '%s'", templateId.GetString());
        return {};
    }

    auto type = tmpl->GetType();
    auto const expectedType = what == TemplateDummyKind::Character ? "character"
        : what == TemplateDummyKind::Item ? "item" : what == TemplateDummyKind::Light ? "light" : "scenery";
    if (type == nullptr || *type != FixedString(expectedType)) {
        ERR("CreateDummy(): '%s' is not a %s template", templateId.GetString(), expectedType);
        return {};
    }

    auto& helpers = State::FromLua(L)->GetEntitySystemHelpers();
    auto scene = ResolveDummyScene(helpers, sceneOwner);
    ecs::EntityWorld* world = helpers.GetEntityWorld();
    if (scene == nullptr || world == nullptr) {
        ERR("CreateDummy(): no level is loaded on the client");
        return {};
    }

    auto kind = timelineType.value_or(1);
    auto uuid = Guid::Generate();
    auto dummy = sym.ecl__TLPreviewDummyHelpers__CreateDummy(&uuid, kind);
    if (dummy == nullptr) {
        ERR("CreateDummy(): the game made no dummy");
        return {};
    }

    auto entity = dummy->field_30;
    // Native timeline setup masks for an item prop and a character respectively.
    auto mask = what == TemplateDummyKind::Character ? 0x1fc7 : what == TemplateDummyKind::Light ? 8 : 0x1005;
    sym.ecl__TLPreviewDummyHelpers__SetupDummy(&entity, mask, nullptr, kind);
    sym.ecl__TLPreviewDummyHelpers__PrePrepareDummy(&world, *sym.ls__gGlobalResourceManager, scene, dummy, tmpl);
    // PrePrepareDummy attaches a light to the scene directly. There is no visual resource to load.
    if (what == TemplateDummyKind::Light) {
        auto light = helpers.GetComponent<LightComponent>(entity);
        if (position && light != nullptr) light->SetWorldTranslate(*position);
        return entity;
    }

    auto callback = static_cast<DummyLoadCallback*>(GameAllocRaw(sizeof(DummyLoadCallback)));
    memset(callback, 0, sizeof(DummyLoadCallback));
    callback->Functions[0] = &DummyLoadEnded;
    callback->Functions[1] = &DummyLoadCallbackCopy;
    callback->Functions[2] = &DummyLoadCallbackMove;
    callback->Block = callback->Functions;
    callback->RefCount = 1;

    void* reference = callback;
    sym.ecl__TLPreviewDummyHelpers__LoadDummy(&world, dummy, &reference);
    if (InterlockedDecrement(reinterpret_cast<LONG volatile*>(&callback->RefCount)) == 0) {
        if (callback->Event != nullptr) CloseHandle(callback->Event);
        GameFree(callback);
    }

    gPendingDummies.push_back(PendingDummy{ entity, position, rotation, scale, sceneOwner });
    return entity;
}

std::optional<EntityHandle> CreateDummy(lua_State* L, FixedString templateId, std::optional<glm::vec3> position,
    std::optional<glm::quat> rotation, std::optional<uint8_t> timelineType)
{
    return CreateTemplateDummy(L, templateId, position, rotation, timelineType, TemplateDummyKind::Character);
}

/// Create a client-only prop using the item's actual template visual; release it with DestroyDummy.
std::optional<EntityHandle> CreateItemDummy(lua_State* L, FixedString templateId, std::optional<glm::vec3> position,
    std::optional<glm::quat> rotation, std::optional<float> scale)
{
    return CreateTemplateDummy(L, templateId, position, rotation, {}, TemplateDummyKind::Item, scale);
}

/// Create a local light from a light template. Change the entity's Light and release it with DestroyDummy.
std::optional<EntityHandle> CreateLightDummy(lua_State* L, FixedString templateId, std::optional<glm::vec3> position)
{
    return CreateTemplateDummy(L, templateId, position, {}, {}, TemplateDummyKind::Light);
}

std::optional<EntityHandle> CreateSceneryDummy(lua_State* L, FixedString templateId, std::optional<glm::vec3> position)
{
    return CreateTemplateDummy(L, templateId, position, {}, {}, TemplateDummyKind::Scenery);
}

/// Submit a loaded preview visual's single complete world transform.
bool SetDummyTransform(lua_State* L, EntityHandle entity, glm::vec3 position, glm::quat rotation, glm::vec3 scale)
{
    auto& helpers = State::FromLua(L)->GetEntitySystemHelpers();
    auto visual = helpers.GetComponent<VisualComponent>(entity);
    if (!visual || !visual->Visual || !helpers.GetComponent<TLPreviewDummy>(entity)) return false;
    for (unsigned axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(position[axis]) || !std::isfinite(scale[axis]) || scale[axis] <= 0) return false;
    }
    auto norm2 = glm::dot(rotation, rotation);
    if (!std::isfinite(norm2) || norm2 < 1e-8f) return false;
    Transform transform;
    transform.Translate = position;
    transform.RotationQuat = glm::normalize(rotation);
    transform.Scale = scale;
    visual->Visual->SetWorldTransform(transform);
    return true;
}

/// Create a client-only item prop in the actual render scene of a live visual.
std::optional<EntityHandle> CreateItemDummyInScene(lua_State* L, EntityHandle owner, FixedString root,
    std::optional<glm::vec3> position, std::optional<glm::quat> rotation, std::optional<float> scale)
{
    auto item = CreateTemplateDummy(L, root, position, rotation, {}, TemplateDummyKind::Item, scale, owner);
    auto& helpers = State::FromLua(L)->GetEntitySystemHelpers();
    if (item && gExtender->GetLibraryManager().IsDX11() && helpers.GetComponent<character_creation::DummyComponent>(owner))
        gEditorItemProps.push_back({*item, owner, {}});
    return item;
}

/// Enable a local dummy's point light. Changes only the instance, without writing to its shared template.
bool SetLightDummy(lua_State* L, EntityHandle entity, glm::vec3 position, glm::vec3 colour, float intensity, float radius)
{
    auto& helpers = State::FromLua(L)->GetEntitySystemHelpers();
    auto light = helpers.GetComponent<LightComponent>(entity);
    auto scene = static_cast<Scene*>(GetClientLevelScene());
    if (scene == nullptr || light == nullptr || helpers.GetComponent<TLPreviewDummy>(entity) == nullptr
        || light->LightType != LightType::Point || !std::isfinite(radius) || radius <= 0.0f
        || !std::isfinite(intensity) || intensity < 0.0f) return false;
    for (unsigned axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(position[axis]) || !std::isfinite(colour[axis]) || colour[axis] < 0.0f) return false;
    }
    light->Color = colour;
    light->Radius = radius;
    light->Intensity = intensity;
    light->Flags = LightFlags::Enabled;
    light->LightChannelFlag = 191;
    auto transform = helpers.GetComponent<TransformComponent>(entity);
    if (transform != nullptr) transform->Transform.Translate = position;
    light->SetWorldTranslate(position);
    // LightSystem::SetLightEnabled registers SceneAttach; the render-side ECS
    // observer assigns the index. Attaching the moveable alone leaves index -1.
    if (!helpers.GetComponent<SceneAttachComponent>(entity)) {
        auto component = static_cast<SceneAttachComponent*>(helpers.CreateComponentRaw(entity, ExtComponentType::SceneAttach));
        if (!component) return false;
        component->Scene = scene;
    }
    return true;
}

/// Ext.ClientVisual.DestroyDummy(entity)
///
/// Removes a dummy made with `CreateDummy`, with the function the timeline system removes its own
/// with: the visual, the physics and the light are unloaded and the entity is destroyed at the end
/// of the frame. False when the entity is not a timeline dummy.
bool DestroyDummy(lua_State* L, EntityHandle entity)
{
    auto const& sym = GetStaticSymbols();
    if (sym.ecl__TLPreviewDummyHelpers__DestroyDummy == nullptr) {
        ERR("DestroyDummy(): not available in this version of the game");
        return false;
    }

    auto& helpers = State::FromLua(L)->GetEntitySystemHelpers();
    ecs::EntityWorld* world = helpers.GetEntityWorld();
    if (world == nullptr || helpers.GetComponent<TLPreviewDummy>(entity) == nullptr) return false;

    std::erase_if(gEditorItemProps, [&](auto& prop) {
        if (prop.Subject != entity && prop.Owner != entity) return false;
        RetireTextureRequest(prop);
        return true;
    });

    for (auto it = gPendingDummies.begin(); it != gPendingDummies.end(); ) {
        if (it->Entity == entity) {
            it = gPendingDummies.erase(it);
        } else {
            ++it;
        }
    }

    sym.ecl__TLPreviewDummyHelpers__DestroyDummy(&world, entity.Handle);
    return true;
}

// The game's EoCGE::ASAnimation, the argument of the gameplay event of the same name: a tuple of
// (start, loop, end, float, flag) that the compiler lays out last member first. A set is a
// virtual table, an "owned" flag and the array; the game takes the arrays out of the three sets.
struct ASAnimationEvent
{
    bool Flag{ false };
    float Time{ 0.0f };
    gn::TGenomeSet<FixedString> End;
    gn::TGenomeSet<FixedString> Loop;
    gn::TGenomeSet<FixedString> Start;
};

static_assert(sizeof(gn::TGenomeSet<FixedString>) == 0x18, "a genome set is a virtual table, a flag and a pointer");
static_assert(offsetof(ASAnimationEvent, Start) == 0x38 && sizeof(ASAnimationEvent) == 0x50, "the game reads the sets at +8, +0x20 and +0x38");

AnimationBlueprintSystem* GetAnimationSystem(lua_State* L, EntityHandle entity)
{
    auto& helpers = State::FromLua(L)->GetEntitySystemHelpers();
    if (helpers.GetComponent<AnimationBlueprintComponent>(entity) == nullptr) return nullptr;
    return helpers.GetSystem<AnimationBlueprintSystem>();
}

/// Ext.ClientVisual.PlayAnimation(entity, start, [loop], [finish], [time], [flag])
///
/// Makes an entity of the client play animations, with the gameplay event the game's own "play an
/// animation" action state (`ecl::ASAnimation`, what `Osi.PlayAnimation` and
/// `Osi.PlayLoopingAnimation` end in on the client) sends to the entity's animation blueprint:
/// `ls::AnimationBlueprintSystem::TriggerGameplayEvent<EoCGE::ASAnimation>`. `start`, `loop` and
/// `finish` are lists of animation short names (a list may be empty): the blueprint plays one of
/// `start`, then keeps playing one of `loop` until the animation is stopped, then one of `finish`.
/// A short name is looked up in the entity's animation sets (`entity.AnimationWaterfall`); `time`
/// and `flag` are the event's last two arguments, passed as given (the action state passes two
/// values of its own state).
///
/// Works on anything that carries `AnimationBlueprint`: a character, a timeline dummy made with
/// `CreateDummy`. Nothing is sent to the server. False when the entity has no animation blueprint
/// or the game's function was not found.
bool PlayAnimation(lua_State* L, EntityHandle entity, Array<FixedString> start, std::optional<Array<FixedString>> loop,
    std::optional<Array<FixedString>> finish, std::optional<float> time, std::optional<bool> flag)
{
    auto trigger = GetStaticSymbols().ls__AnimationBlueprintSystem__TriggerASAnimation;
    if (trigger == nullptr) {
        ERR("PlayAnimation(): not available in this version of the game");
        return false;
    }

    auto system = GetAnimationSystem(L, entity);
    if (system == nullptr) return false;

    ASAnimationEvent event;
    event.Flag = flag.value_or(false);
    event.Time = time.value_or(0.0f);
    for (auto const& name : start) event.Start.Values->push_back(name);
    if (loop) {
        for (auto const& name : *loop) event.Loop.Values->push_back(name);
    }
    if (finish) {
        for (auto const& name : *finish) event.End.Values->push_back(name);
    }

    trigger(system, &entity, &event);
    return true;
}

/// Ext.ClientVisual.StopAnimation(entity, [flag])
///
/// Ends what `PlayAnimation` started, with the event the action state sends when it is left:
/// `ls::AnimationBlueprintSystem::TriggerGameplayEvent<EoCGE::ASCancelAnimation>`; `flag` is the
/// event's one argument, passed as given. False when the entity has no animation blueprint or the
/// game's function was not found.
bool StopAnimation(lua_State* L, EntityHandle entity, std::optional<bool> flag)
{
    auto trigger = GetStaticSymbols().ls__AnimationBlueprintSystem__TriggerASCancelAnimation;
    if (trigger == nullptr) {
        ERR("StopAnimation(): not available in this version of the game");
        return false;
    }

    auto system = GetAnimationSystem(L, entity);
    if (system == nullptr) return false;

    bool event = flag.value_or(false);
    trigger(system, &entity, &event);
    return true;
}

// What ls::EffectsManager::PlayEffect answers: the game's reference to the new effect entity (the
// entity, its world and the components it found), 14 machine words.
struct EffectEntityRef
{
    EntityHandle Entity;
    void* World{ nullptr };
    uint64_t Rest[12]{};
};

/// Ext.ClientVisual.PlayEffect(effect, position, [rotation], [scale], [levelOf])
///
/// Plays an effect (VFX) on the client with the game's own `ls::EffectsManager::PlayEffect(effect,
/// level, scene, position, rotation, scale)`: a new client entity with `Effect`, `Visual` and
/// `Transform` is made from the effect resource `effect` (its id), put at `position` ({x, y, z})
/// turned by `rotation` (a quaternion, default none) in the scene of the level the client is in,
/// and started. `levelOf` is an entity of the level (a figure made with `CreateDummy` will do): the
/// effect entity gets its `Level` when given. Answers the effect entity, or `nil` when the
/// resource does not exist, no level is loaded or the game's function was not found.
///
/// Nothing is sent to the server. The effect entity is the caller's to end: `StopEffect`.
static std::optional<EntityHandle> PlayEffectAt(lua_State* L, FixedString effect, glm::vec3 position, std::optional<glm::quat> rotation,
    std::optional<float> scale, std::optional<EntityHandle> levelOf, std::optional<EntityHandle> sceneOf)
{
    auto play = GetStaticSymbols().ls__EffectsManager__PlayEffect;
    if (play == nullptr) {
        ERR("PlayEffect(): not available in this version of the game");
        return {};
    }

    auto& helpers = State::FromLua(L)->GetEntitySystemHelpers();
    auto manager = helpers.GetSystem<EffectsManager>();
    auto scene = ResolveDummyScene(helpers, sceneOf);
    if (manager == nullptr || scene == nullptr) {
        ERR("PlayEffect(): no level is loaded on the client");
        return {};
    }

    EntityHandle level{};
    if (levelOf) {
        auto component = helpers.GetComponent<LevelComponent>(*levelOf);
        if (component != nullptr) level = component->RootLevel;
    }

    EffectEntityRef made;
    auto turned = rotation.value_or(glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
    play(manager, &made, &effect, level.Handle, scene, &position, &turned, scale.value_or(1.0f));
    if (!made.Entity || made.World == nullptr) {
        ERR("PlayEffect(): the game made no effect from '%s'", effect.GetString());
        return {};
    }
    return made.Entity;
}

std::optional<EntityHandle> PlayEffect(lua_State* L, FixedString effect, glm::vec3 position, std::optional<glm::quat> rotation,
    std::optional<float> scale, std::optional<EntityHandle> levelOf)
{
    return PlayEffectAt(L, effect, position, rotation, scale, levelOf, {});
}

/// Play a native named effect in the visual owner's actual render scene and level.
std::optional<EntityHandle> PlayEffectInScene(lua_State* L, EntityHandle owner, FixedString effect, glm::vec3 position,
    std::optional<glm::quat> rotation, std::optional<float> scale)
{
    return PlayEffectAt(L, effect, position, rotation, scale, owner, owner);
}

/// Ext.ClientVisual.StopEffect(entity, [how])
///
/// Ends an effect entity by queueing one of the effects manager's own orders for it, as the
/// game's `ls::EffectsManager::StopEffect`, `ForceStopEffect` and `DestroyEffect` do: `how` is
/// "Stop" (default: the effect is told to end and plays out), "ForceStop" or "Destroy". False when
/// the entity carries no `Effect`.
bool StopEffect(lua_State* L, EntityHandle entity, std::optional<FixedString> how)
{
    auto& helpers = State::FromLua(L)->GetEntitySystemHelpers();
    auto manager = helpers.GetSystem<EffectsManager>();
    auto effect = helpers.GetComponent<EffectComponent>(entity);
    if (manager == nullptr || effect == nullptr) return false;

    EffectInvoke order;
    if (how && *how == FixedString("ForceStop")) {
        order.Invoke = EffectForceStopInvoke{};
    } else if (how && *how == FixedString("Destroy")) {
        order.Invoke = EffectDestroyInvoke{};
    } else {
        order.Invoke = EffectStopInvoke{};
    }
    // The salt the game stamps an order with: bits 6..12 of the effect's construction word
    order.Salt = (effect->ConstructFlagsAndSalt >> 6) & 0x7f;
    order.Effect = entity;
    manager->Invoke(std::move(order));
    return true;
}

/// Ext.ClientVisual.AttachToBone(parent, child, bone, [offset])
/// Attaches a loaded client visual at a named bone of the parent's primary skeleton.
/// Returns false if the attachment cannot be made. The child must be unparented.
bool AttachToBone(lua_State* L, EntityHandle parentEntity, EntityHandle childEntity,
    FixedString bone, std::optional<glm::vec3> offset)
{
    auto& symbols = GetStaticSymbols();
    if (!symbols.ls__Visual__AddAttachment || !symbols.ls__Visual__RemoveAttachment) return false;

    auto& helpers = State::FromLua(L)->GetEntitySystemHelpers();
    auto parentComponent = helpers.GetComponent<VisualComponent>(parentEntity);
    auto childComponent = helpers.GetComponent<VisualComponent>(childEntity);
    auto parent = parentComponent ? parentComponent->Visual : nullptr;
    auto child = childComponent ? childComponent->Visual : nullptr;
    if (!parent || !child || child->Parent || parent->SkeletonSlots.size() == 0) return false;
    for (auto ancestor = parent; ancestor; ancestor = ancestor->Parent) {
        if (ancestor == child) return false;
    }

    auto slot = parent->SkeletonSlots[0];
    auto skeleton = slot ? slot->Skeleton : nullptr;
    if (!skeleton) return false;
    auto index = skeleton->FindBoneIndex(bone);
    if (!index) return false;

    FixedString empty;
    symbols.ls__Visual__AddAttachment(parent, child, bone, *index,
        static_cast<uint32_t>(VisualAttachType::Bone), 0, empty, empty,
        offset.value_or(glm::vec3(0.0f)));
    return child->Parent == parent;
}

/// Ext.ClientVisual.DetachFromParent(parent, child)
/// Removes a direct visual attachment. The caller retains the child entity.
bool DetachFromParent(lua_State* L, EntityHandle parentEntity, EntityHandle childEntity)
{
    auto remove = GetStaticSymbols().ls__Visual__RemoveAttachment;
    if (!remove) return false;

    auto& helpers = State::FromLua(L)->GetEntitySystemHelpers();
    auto parentComponent = helpers.GetComponent<VisualComponent>(parentEntity);
    auto childComponent = helpers.GetComponent<VisualComponent>(childEntity);
    auto parent = parentComponent ? parentComponent->Visual : nullptr;
    auto child = childComponent ? childComponent->Visual : nullptr;
    if (!parent || !child || child->Parent != parent) return false;
    for (uint32_t i = 0; i < parent->Attachments.size(); ++i) {
        if (parent->Attachments[i].Visual != child) continue;
        remove(parent, i);
        return true;
    }
    return false;
}

// The simulated positions are the same renderer buffer copied by StoreDummyCloths.
struct ClothVertexLayout
{
    std::byte Unknown[0x38];
    int32_t VertexCount;
};

struct ClothModelData
{
    void* Unknown0;
    ClothVertexLayout const* Layout;
    void* Unknown10;
    void const* Positions;
};

template<class T>
static std::optional<T> ReadNativeValue(void const* address)
{
    T value{};
    SIZE_T read{};
    if (!address || !ReadProcessMemory(GetCurrentProcess(), address, &value, sizeof(value), &read)
        || read != sizeof(value)) return {};
    return value;
}

static void* ReadNativePointer(void const* address)
{
    return ReadNativeValue<void*>(address).value_or(nullptr);
}

static bool HasTriangleIndices(Model const& model)
{
    return model.IndexBuffer && model.Topology == 1 && model.IndexCount > 0 && model.IndexCount % 3 == 0
        && (model.IndexSize == 2 || model.IndexSize == 4);
}

static glm::mat4 ReadbackMatrix(Transform const& transform)
{
    auto matrix = glm::mat4_cast(transform.RotationQuat);
    for (int axis = 0; axis < 3; ++axis) matrix[axis] *= transform.Scale[axis];
    matrix[3] = glm::vec4(transform.Translate, 1.0f);
    return matrix;
}

static void SetReadbackIdentity(cloth_readback::Mesh& mesh, Visual const& visual, Model const& model,
    Transform const& world)
{
    mesh.visual = visual.VisualResource->Guid.GetString();
    mesh.model = model.LinkId.GetString();
    mesh.meshName = model.Name.GetString();
    mesh.transform = ReadbackMatrix(world);
}

static void SetReadbackIndices(cloth_readback::Mesh& mesh, Model const& model, ID3D11Buffer* buffer)
{
    mesh.indexCount = static_cast<uint32_t>(model.IndexCount);
    mesh.indexSize = static_cast<uint32_t>(model.IndexSize);
    mesh.indices.source = buffer;
    if (buffer) mesh.indices.requiredBindFlags = D3D11_BIND_INDEX_BUFFER;
    mesh.indices.bytes = static_cast<size_t>(mesh.indexCount) * mesh.indexSize;
}

std::optional<uint32_t> RequestClothVertices(lua_State* L, EntityHandle entity)
{
    auto const& symbols = GetStaticSymbols();
    auto findModel = symbols.ecl__StoreClothSystem__FindClothModel;
    auto dx11 = gExtender->GetLibraryManager().IsDX11();
    if (!findModel || (!dx11 && !vulkan_cloth_readback::instance.Ready())) return {};
    auto& helpers = State::FromLua(L)->GetEntitySystemHelpers();
    auto component = helpers.GetComponent<VisualComponent>(entity);
    if (!component || !component->Visual) return {};

    std::vector<Visual*> visuals{ component->Visual };
    std::vector<cloth_readback::Mesh> meshes;
    std::vector<vulkan_cloth_readback::Source> sources;
    std::vector<vulkan_rigid_readback::VisualPin> pins;
    auto manager = symbols.ls__gGlobalResourceManager ? *symbols.ls__gGlobalResourceManager : nullptr;
    size_t bytes = 0;
    for (size_t index = 0; index < visuals.size(); ++index) {
        auto visual = visuals[index];
        if (!visual->VisualResource) continue;
        bool pinned = false;
        for (auto const& attachment : visual->Attachments) {
            if (attachment.Visual && std::find(visuals.begin(), visuals.end(), attachment.Visual) == visuals.end())
                visuals.push_back(attachment.Visual);
        }
        for (auto const& object : visual->ObjectDescs) {
            auto model = static_cast<ClothModelData const*>(findModel(&object, visual->VisualResource));
            if (!model || !model->Layout || !model->Positions) continue;
            auto count = model->Layout->VertexCount;
            if (count <= 0 || !object.Renderable || !object.Renderable->Model) continue;

            cloth_readback::Mesh mesh{};
            auto renderModel = static_cast<Model const*>(object.Renderable->Model);
            SetReadbackIdentity(mesh, *visual, *renderModel, visual->WorldTransform);
            mesh.count = static_cast<uint32_t>(count);
            mesh.stride = cloth_readback::Stride;
            mesh.positions.bytes = static_cast<size_t>(count) * mesh.stride;
            auto position = dx11 ? ReadNativeValue<ID3D11Buffer*>(model->Positions).value_or(nullptr) : nullptr;
            if (dx11 && !position) continue;
            if (position) mesh.positions.source = position;
            VkBuffer vulkanIndices{};
            if (renderModel->VertexCount == count && HasTriangleIndices(*renderModel)) {
                auto index = ReadNativePointer(renderModel->IndexBuffer);
                if (dx11) {
                    auto positionVtable = ReadNativePointer(position);
                    if (positionVtable && ReadNativePointer(index) == positionVtable)
                        SetReadbackIndices(mesh, *renderModel, static_cast<ID3D11Buffer*>(index));
                } else if (index && manager) {
                    auto wrapper = static_cast<std::byte const*>(renderModel->IndexBuffer);
                    auto nativeCount = ReadNativeValue<int32_t>(wrapper + 0x1c);
                    auto nativeSize = ReadNativeValue<int32_t>(wrapper + 0x20);
                    if (nativeCount == renderModel->IndexCount && nativeSize == renderModel->IndexSize) {
                        if (!pinned && visual->VisualResource->IsLoaded() && visual->VisualResource->AcquireRef(manager)) {
                            pins.emplace_back(visual->VisualResource, vulkan_rigid_readback::ReleaseVisual{manager});
                            pinned = true;
                        }
                        if (pinned) {
                            vulkanIndices = reinterpret_cast<VkBuffer>(index);
                            SetReadbackIndices(mesh, *renderModel, nullptr);
                        }
                    }
                }
            }
            bytes += mesh.positions.bytes + mesh.indices.bytes;
            if (bytes > cloth_readback::ByteLimit) return {};
            if (!dx11) sources.push_back({model->Positions, vulkanIndices});
            meshes.push_back(std::move(mesh));
        }
    }
    return dx11 ? cloth_readback::Submit(std::move(meshes), cloth_readback::MeshKind::Cloth)
                : vulkan_cloth_readback::instance.Request(std::move(meshes), std::move(sources), std::move(pins));
}

static bool HasRigidPositionStream(Model const& model)
{
    if (!model.VertexBuffer || model.VertexCount <= 0 || model.VertexSize < 12 || model.Attributes.size() == 0)
        return false;

    auto const& position = model.Attributes[0];
    // This path handles a single interleaved stream with float3 POSITION0 at byte zero.
    if (position.Usage != 1 || position.UsageIndex != 0 || position.Format != 0 || position.Size != 3)
        return false;
    for (auto const& attribute : model.Attributes) {
        if (attribute.Stream != 0 || attribute.RefType != 0) return false;
    }
    return true;
}

// Ext.ClientVisual.RequestRigidMesh(entity[, attachmentIndex]) -> ticket?
// Takes the LOD0 triangle meshes of the visual or its direct numbered
// attachment. Vertex data remains in the original local mesh coordinates.
// The returned localTransform maps those coordinates into the requested
// visual's coordinates, independently of any subsequent motion.
std::optional<uint32_t> RequestRigidMesh(lua_State* L, EntityHandle entity, std::optional<uint32_t> attachmentIndex)
{
    auto dx11 = gExtender->GetLibraryManager().IsDX11();
    auto& helpers = State::FromLua(L)->GetEntitySystemHelpers();
    auto component = helpers.GetComponent<VisualComponent>(entity);
    auto visual = component ? component->Visual : nullptr;
    if (!visual) return {};
    if (attachmentIndex) {
        auto index = *attachmentIndex;
        if (!index || index > visual->Attachments.size()) return {};
        visual = visual->Attachments[index - 1].Visual;
    }
    if (!visual || !visual->VisualResource) return {};
    vulkan_rigid_readback::VisualPin pin;
    if (!dx11) {
        auto global = GetStaticSymbols().ls__gGlobalResourceManager;
        auto manager = global ? *global : nullptr;
        if (!vulkan_rigid_readback::ready || !manager || !visual->VisualResource->IsLoaded()
            || !visual->VisualResource->AcquireRef(manager)) return {};
        pin = vulkan_rigid_readback::VisualPin(visual->VisualResource, vulkan_rigid_readback::ReleaseVisual{manager});
    }
    auto world = ReadbackMatrix(visual->WorldTransform);
    auto determinant = glm::determinant(world);
    if (!std::isfinite(determinant) || std::abs(determinant) < 1e-12f) return {};
    auto localFromWorld = glm::inverse(world);

    std::vector<cloth_readback::Mesh> meshes;
    std::vector<vulkan_rigid_readback::Source> sources;
    size_t bytes = 0;
    for (auto const& object : visual->ObjectDescs) {
        if (object.LOD != 0 || !object.Renderable) continue;
        auto basic = object.Renderable->Model;
        if (!basic || basic->GetRTTI() != Model::StaticRTTI) return {};
        auto& model = *static_cast<Model*>(basic);
        if (model.IsSkinned() || model.IsBlendShape() || model.IsCloth()
            || !HasTriangleIndices(model) || !HasRigidPositionStream(model)) return {};

        // Both renderer backends have the native buffer handle at offset zero.
        auto vertices = ReadNativePointer(model.VertexBuffer);
        auto indices = ReadNativePointer(model.IndexBuffer);
        if (!vertices || !indices) return {};

        auto vertexBytes = static_cast<size_t>(model.VertexCount) * model.VertexSize;
        auto indexBytes = static_cast<size_t>(model.IndexCount) * model.IndexSize;
        bytes += vertexBytes + indexBytes;
        if (bytes > cloth_readback::ByteLimit) return {};

        cloth_readback::Mesh mesh{};
        SetReadbackIdentity(mesh, *visual, model, object.Renderable->WorldTransform);
        mesh.localTransform = localFromWorld * mesh.transform;
        mesh.count = static_cast<uint32_t>(model.VertexCount);
        mesh.stride = static_cast<uint32_t>(model.VertexSize);
        mesh.positions.bytes = vertexBytes;
        if (dx11) {
            auto vtable = ReadNativePointer(vertices);
            if (!vtable || ReadNativePointer(indices) != vtable) return {};
            mesh.positions.requiredBindFlags = D3D11_BIND_VERTEX_BUFFER;
            mesh.positions.source = static_cast<ID3D11Buffer*>(vertices);
            SetReadbackIndices(mesh, model, static_cast<ID3D11Buffer*>(indices));
        } else {
            auto vertexWrapper = static_cast<std::byte const*>(model.VertexBuffer);
            auto indexWrapper = static_cast<std::byte const*>(model.IndexBuffer);
            // The Vulkan vertex wrapper records its allocated byte count. The
            // index wrapper records the element count and index size.
            auto nativeVertexBytes = ReadNativeValue<uint32_t>(vertexWrapper + 0x1c);
            auto nativeIndexCount = ReadNativeValue<int32_t>(indexWrapper + 0x1c);
            auto nativeIndexSize = ReadNativeValue<int32_t>(indexWrapper + 0x20);
            if (!nativeVertexBytes || *nativeVertexBytes != vertexBytes
                || nativeIndexCount != model.IndexCount || nativeIndexSize != model.IndexSize) return {};
            SetReadbackIndices(mesh, model, nullptr);
            sources.push_back({reinterpret_cast<VkBuffer>(vertices), reinterpret_cast<VkBuffer>(indices)});
        }
        meshes.push_back(std::move(mesh));
    }
    return dx11 ? cloth_readback::Submit(std::move(meshes), cloth_readback::MeshKind::Rigid)
                : vulkan_rigid_readback::Submit(std::move(pin), std::move(meshes), std::move(sources));
}

static Visual* GetClipVisual(lua_State* L, EntityHandle entity)
{
    auto& helpers = State::FromLua(L)->GetEntitySystemHelpers();
    auto component = helpers.GetComponent<VisualComponent>(entity);
    return component ? component->Visual : nullptr;
}

static Visual* GetClipOwner(lua_State* L, EntityHandle owner, uint32_t index)
{
    auto visual = GetClipVisual(L, owner);
    return index != 0 && visual && index <= visual->Attachments.size() ? visual : nullptr;
}

bool IsAttachmentClipAvailable()
{
    return gExtender->GetLibraryManager().IsDX11() ? dx11_visual_clip::IsAvailable()
                                                  : attachment_clip::VulkanPlaneAvailable.load();
}

static bool ReadClipPlanes(attachment_clip::Shape& shape, Array<glm::vec4> const& planes, bool worldSpace)
{
    if (planes.size() > attachment_clip::PlaneCapacity) return false;
    shape.WorldSpace = worldSpace;
    shape.Count = static_cast<uint32_t>(planes.size());
    for (uint32_t i = 0; i < shape.Count; ++i) {
        auto const& p = planes[i];
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) || !std::isfinite(p.w))
            return false;
        shape.Planes[i] = p;
    }
    return true;
}

static bool SetPlaneClip(Visual* owner, Visual* target, Array<glm::vec4> const& planes, bool worldSpace)
{
    if (!planes.empty() && !IsAttachmentClipAvailable()) return false;
    attachment_clip::Shape shape;
    return ReadClipPlanes(shape, planes, worldSpace) && attachment_clip::Set(owner, target, std::move(shape));
}

bool SetAttachmentClip(lua_State* L, EntityHandle owner, uint32_t index, Array<glm::vec4> const& planes, bool worldSpace)
{
    auto visual = GetClipOwner(L, owner, index);
    return visual && SetPlaneClip(visual, visual->Attachments[index - 1].Visual, planes, worldSpace);
}

bool SetVisualClip(lua_State* L, EntityHandle entity, Array<glm::vec4> const& planes, bool worldSpace)
{
    auto visual = GetClipVisual(L, entity);
    return visual && SetPlaneClip(visual->Parent, visual, planes, worldSpace);
}

using ClipSurface = projected_clip_surface::Surface;
static std::unordered_map<uint32_t, std::shared_ptr<ClipSurface const>> gClipSurfaces;
static uint32_t gClipSurfaceSerial{};
static size_t gClipSurfaceBytes{};
static std::unordered_map<uint32_t, triangle_mesh_query::Mesh> gQueryMeshes;
static uint32_t gQueryMeshSerial{};
static size_t gQueryMeshBytes{};

static size_t ClipSurfaceBytes(ClipSurface const& surface)
{
    return surface.Triangles.capacity() * sizeof(projected_clip_surface::Triangle)
        + (surface.TileOffsets.capacity() + surface.TriangleIndices.capacity()) * sizeof(uint32_t);
}

void ClearClipSurfaces()
{
    attachment_clip::Clear();
    gClipSurfaces.clear();
    gClipSurfaceBytes = 0;
    gQueryMeshes.clear();
    gQueryMeshBytes = 0;
}

std::optional<uint32_t> CreateTriangleMeshQuery(Array<glm::vec3> const& positions, Array<uint32_t> const& indices)
{
    constexpr size_t max = 3 * triangle_mesh_query::Mesh::MaxTriangles;
    if (gQueryMeshes.size() >= 256 || positions.empty() || positions.size() > max
        || indices.empty() || indices.size() > max) return {};
    auto mesh = triangle_mesh_query::Mesh::Build({&positions[0], positions.size()}, {&indices[0], indices.size()});
    if (!mesh) return {};
    auto bytes = mesh->Bytes();
    if (gQueryMeshBytes + bytes > 64 * 1024 * 1024) return {};
    do {
        gQueryMeshSerial = gQueryMeshSerial == UINT32_MAX ? 1 : gQueryMeshSerial + 1;
    } while (gQueryMeshes.contains(gQueryMeshSerial));
    gQueryMeshes.emplace(gQueryMeshSerial, std::move(*mesh));
    gQueryMeshBytes += bytes;
    return gQueryMeshSerial;
}

bool ReleaseTriangleMeshQuery(uint32_t id)
{
    auto found = gQueryMeshes.find(id);
    if (found == gQueryMeshes.end()) return false;
    gQueryMeshBytes -= found->second.Bytes();
    gQueryMeshes.erase(found);
    return true;
}

UserReturn TraceTriangleMeshSegment(lua_State* L, uint32_t id, glm::vec3 start, glm::vec3 end)
{
    auto found = gQueryMeshes.find(id);
    if (found == gQueryMeshes.end()) return 0;
    auto range = found->second.Trace(start, end);
    if (!range.found) return 0;
    lua_pushnumber(L, range.first);
    lua_pushnumber(L, range.last);
    return 2;
}

std::optional<uint32_t> CreateProjectedClipSurface(Array<glm::vec3> const& positions, Array<uint32_t> const& indices)
{
    if (gClipSurfaces.size() >= 256 || positions.size() > 3 * projected_clip_surface::MaxTriangles
        || indices.size() > 3 * projected_clip_surface::MaxTriangles) return {};
    std::vector<projected_clip_surface::Vertex> vertices;
    vertices.reserve(positions.size());
    for (auto const& position : positions) {
        vertices.push_back({position.x, position.y, position.z});
    }
    auto indexData = indices.empty() ? nullptr : &indices[0];
    auto surface = projected_clip_surface::Build(vertices, {indexData, indices.size()}, 16, 16);
    if (!surface) return {};
    auto bytes = ClipSurfaceBytes(*surface);
    if (gClipSurfaceBytes + bytes > 64 * 1024 * 1024) return {};
    do {
        gClipSurfaceSerial = gClipSurfaceSerial == UINT32_MAX ? 1 : gClipSurfaceSerial + 1;
    } while (gClipSurfaces.contains(gClipSurfaceSerial));
    gClipSurfaces.emplace(gClipSurfaceSerial, std::make_shared<ClipSurface>(std::move(*surface)));
    gClipSurfaceBytes += bytes;
    return gClipSurfaceSerial;
}

bool ReleaseProjectedClipSurface(uint32_t id)
{
    auto found = gClipSurfaces.find(id);
    if (found == gClipSurfaces.end()) return false;
    attachment_clip::DropSurface(found->second.get());
    gClipSurfaceBytes -= ClipSurfaceBytes(*found->second);
    gClipSurfaces.erase(found);
    return true;
}

UserReturn QueryProjectedClipSurface(lua_State* L, uint32_t id, glm::vec2 point)
{
    auto found = gClipSurfaces.find(id);
    if (found == gClipSurfaces.end()) return 0;
    auto range = found->second->Query(point.x, point.y);
    if (!range) return 0;
    lua_pushnumber(L, range->Nearest);
    lua_pushnumber(L, range->Farthest);
    return 2;
}

bool IsProjectedAttachmentClipAvailable()
{
    return gExtender->GetLibraryManager().IsDX11() ? dx11_visual_clip::IsAvailable()
                                                  : attachment_clip::ProjectedSurfaceAvailable.load();
}

static bool SetProjectedClip(Visual* owner, Visual* target, uint32_t id,
    glm::mat4 const& worldToSurface, float bias, std::optional<Array<glm::vec4>> const& fallback,
    std::optional<uint32_t> anchorIndex = {})
{
    if (!IsProjectedAttachmentClipAvailable() || !std::isfinite(bias)) return false;
    auto found = gClipSurfaces.find(id);
    if (!target || found == gClipSurfaces.end()) return false;
    for (uint32_t column = 0; column < 4; ++column) {
        for (uint32_t row = 0; row < 4; ++row) {
            if (!std::isfinite(worldToSurface[column][row])) return false;
        }
    }
    constexpr float affineTolerance = 1e-6f;
    if (std::abs(worldToSurface[0].w) > affineTolerance || std::abs(worldToSurface[1].w) > affineTolerance
        || std::abs(worldToSurface[2].w) > affineTolerance
        || std::abs(worldToSurface[3].w - 1.0f) > affineTolerance) return false;
    auto determinant = glm::determinant(glm::mat3(worldToSurface));
    if (!std::isfinite(determinant) || std::abs(determinant) < 1e-12f) return false;
    if (gExtender->GetLibraryManager().IsDX11() && !dx11_visual_clip::SupportsSurface(found->second, bias))
        return false;
    attachment_clip::Shape shape;
    if (fallback && !ReadClipPlanes(shape, *fallback, true)) return false;
    shape.Surface = found->second;
    shape.WorldToSurface = worldToSurface;
    for (int column = 0; column < 4; ++column) {
        shape.WorldToSurface[column].w = column == 3 ? 1.0f : 0.0f;
    }
    shape.SurfaceBias = bias;
    if (anchorIndex) {
        if (!owner || !*anchorIndex || *anchorIndex > owner->Attachments.size()) return false;
        auto anchor = owner->Attachments[*anchorIndex - 1].Visual;
        if (!anchor || anchor == target || anchor->Parent != owner) return false;
        shape.SurfaceAnchor = anchor;
        shape.SurfaceAnchorIndex = *anchorIndex - 1;
    }
    return attachment_clip::Set(owner, target, std::move(shape));
}

bool SetAttachmentProjectedClip(lua_State* L, EntityHandle owner, uint32_t index, uint32_t id,
    glm::mat4 const& worldToSurface, float bias, std::optional<Array<glm::vec4>> fallback)
{
    auto visual = GetClipOwner(L, owner, index);
    return visual && SetProjectedClip(visual, visual->Attachments[index - 1].Visual, id, worldToSurface, bias, fallback);
}

bool SetAnchoredAttachmentProjectedClip(lua_State* L, EntityHandle owner, uint32_t index, uint32_t anchorIndex,
    uint32_t id, glm::mat4 const& anchorToSurface, float bias, std::optional<Array<glm::vec4>> fallback)
{
    auto visual = GetClipOwner(L, owner, index);
    return visual && SetProjectedClip(visual, visual->Attachments[index - 1].Visual,
        id, anchorToSurface, bias, fallback, anchorIndex);
}

bool SetVisualProjectedClip(lua_State* L, EntityHandle entity, uint32_t id,
    glm::mat4 const& worldToSurface, float bias, std::optional<Array<glm::vec4>> fallback)
{
    auto visual = GetClipVisual(L, entity);
    return visual && SetProjectedClip(visual->Parent, visual, id, worldToSurface, bias, fallback);
}

UserReturn GetAttachmentClipCounts(lua_State* L)
{
    if (!gExtender->GetConfig().DeveloperMode) return 0;
    std::array<uint64_t, 7> counts{};
    if (gExtender->GetLibraryManager().IsDX11()) {
        counts = dx11_visual_clip::Counts();
    } else {
        auto vulkan = attachment_clip::VulkanCounts();
        std::copy(vulkan.begin(), vulkan.end(), counts.begin());
    }
    lua_createtable(L, static_cast<int>(counts.size()), 0);
    for (size_t i = 0; i < counts.size(); ++i) {
        lua_pushinteger(L, counts[i]);
        lua_rawseti(L, -2, static_cast<int>(i + 1));
    }
    return 1;
}

static UserReturn PollMeshReadback(lua_State* L, uint32_t ticket, cloth_readback::MeshKind kind)
{
    auto result = gExtender->GetLibraryManager().IsDX11()
        ? cloth_readback::Take(ticket, kind)
        : (kind == cloth_readback::MeshKind::Rigid ? vulkan_rigid_readback::Take(ticket)
                                                   : vulkan_cloth_readback::instance.Take(ticket));
    if (!result || result->failed) {
        push(L, nullptr);
        lua_pushstring(L, result ? "readback failed" : "pending or expired");
        return 2;
    }
    lua_createtable(L, static_cast<int>(result->meshes.size()), 0);
    int index = 0;
    for (auto const& mesh : result->meshes) {
        lua_createtable(L, 0, 7);
        lua_pushlstring(L, mesh.visual.data(), mesh.visual.size());
        lua_setfield(L, -2, "visual");
        lua_pushlstring(L, mesh.model.data(), mesh.model.size());
        lua_setfield(L, -2, "model");
        lua_pushlstring(L, mesh.meshName.data(), mesh.meshName.size());
        lua_setfield(L, -2, "meshName");
        push(L, mesh.transform);
        lua_setfield(L, -2, "worldTransform");
        if (mesh.localTransform) {
            push(L, *mesh.localTransform);
            lua_setfield(L, -2, "localTransform");
        }
        lua_pushinteger(L, mesh.count);
        lua_setfield(L, -2, "vertexCount");
        lua_createtable(L, static_cast<int>(mesh.count), 0);
        auto vertices = mesh.positions.data.data();
        for (uint32_t i = 0; i < mesh.count; ++i, vertices += mesh.stride) {
            float position[3];
            std::memcpy(position, vertices, sizeof(position));
            push(L, glm::vec3(position[0], position[1], position[2]));
            lua_rawseti(L, -2, i + 1);
        }
        lua_setfield(L, -2, "positions");
        if (mesh.indexCount) {
            lua_createtable(L, static_cast<int>(mesh.indexCount), 0);
            auto indices = mesh.indices.data.data();
            for (uint32_t i = 0; i < mesh.indexCount; ++i, indices += mesh.indexSize) {
                uint32_t vertex{};
                std::memcpy(&vertex, indices, mesh.indexSize);
                lua_pushinteger(L, vertex);
                lua_rawseti(L, -2, i + 1);
            }
            lua_setfield(L, -2, "indices");
        }
        lua_rawseti(L, -2, ++index);
    }
    return 1;
}

UserReturn PollClothVertices(lua_State* L, uint32_t ticket)
{
    return PollMeshReadback(L, ticket, cloth_readback::MeshKind::Cloth);
}

bool CancelClothVertices(uint32_t ticket)
{
    return gExtender->GetLibraryManager().IsDX11()
        ? cloth_readback::Cancel(ticket, cloth_readback::MeshKind::Cloth)
        : vulkan_cloth_readback::instance.Cancel(ticket);
}

// Ext.ClientVisual.PollRigidMesh(ticket) -> meshes?
// Each row exposes visual, model, meshName, vertexCount, mesh-local positions,
// zero-based triangle indices, and the captured worldTransform and localTransform.
UserReturn PollRigidMesh(lua_State* L, uint32_t ticket)
{
    return PollMeshReadback(L, ticket, cloth_readback::MeshKind::Rigid);
}

void RegisterVisualLib()
{
    DECLARE_MODULE(Visual, Client)
    BEGIN_MODULE()
    MODULE_FUNCTION(CreateDummy)
    MODULE_FUNCTION(ShareVisualScene)
    MODULE_FUNCTION(AcquireVisualTextureLOD)
    MODULE_FUNCTION(TryClaimAttachment)
    MODULE_FUNCTION(ReleaseAttachmentClaim)
    MODULE_FUNCTION(ReleaseVisualTextureLOD)
    MODULE_FUNCTION(CreateItemDummyInScene)
    MODULE_FUNCTION(CreateItemDummy)
    MODULE_FUNCTION(CreateLightDummy)
    MODULE_FUNCTION(CreateSceneryDummy)
    MODULE_FUNCTION(SetDummyTransform)
    MODULE_FUNCTION(SetLightDummy)
    MODULE_FUNCTION(DestroyDummy)
    MODULE_FUNCTION(PlayAnimation)
    MODULE_FUNCTION(StopAnimation)
    MODULE_FUNCTION(PlayEffect)
    MODULE_FUNCTION(PlayEffectInScene)
    MODULE_FUNCTION(StopEffect)
    MODULE_FUNCTION(AttachToBone)
    MODULE_FUNCTION(DetachFromParent)
    MODULE_FUNCTION(SetAttachmentClip)
    MODULE_FUNCTION(SetVisualClip)
    MODULE_FUNCTION(IsAttachmentClipAvailable)
    MODULE_FUNCTION(CreateProjectedClipSurface)
    MODULE_FUNCTION(CreateTriangleMeshQuery)
    MODULE_FUNCTION(TraceTriangleMeshSegment)
    MODULE_FUNCTION(ReleaseTriangleMeshQuery)
    MODULE_FUNCTION(QueryProjectedClipSurface)
    MODULE_FUNCTION(ReleaseProjectedClipSurface)
    MODULE_FUNCTION(IsProjectedAttachmentClipAvailable)
    MODULE_FUNCTION(SetAttachmentProjectedClip)
    MODULE_FUNCTION(SetAnchoredAttachmentProjectedClip)
    MODULE_FUNCTION(SetVisualProjectedClip)
    MODULE_FUNCTION(GetAttachmentClipCounts)
    MODULE_FUNCTION(RequestClothVertices)
    MODULE_FUNCTION(PollClothVertices)
    MODULE_FUNCTION(CancelClothVertices)
    MODULE_FUNCTION(RequestRigidMesh)
    MODULE_FUNCTION(PollRigidMesh)
    END_MODULE()
}

END_NS()
