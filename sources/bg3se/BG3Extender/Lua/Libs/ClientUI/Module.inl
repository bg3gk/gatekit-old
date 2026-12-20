#include <Lua/Libs/ClientUI/Builtins.inl>
#include <Lua/Libs/ClientUI/NsHelpers.inl>
#include <Lua/Libs/ClientUI/CustomProperties.inl>
#include <NsGui/UIElementCollection.h>
#include <NsCore/Boxing.h>
#include <NsCore/String.h>
#include <NsGui/IList.h>
#include <GameDefinitions/DragDrop.h>
#include <GameDefinitions/Picking.h>
#include <GameDefinitions/Components/Coverage.h>
#include <Extender/Client/ItemConsumption.h>
#include <atomic>
#include <map>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

BEGIN_NS(lua)

#define FOR_NOESIS_TYPE(T) if (typeName == Noesis::StaticSymbol<T>()) { \
    MakeDirectObjectRef(L, static_cast<T*>(obj), lifetime); return; \
}

void NoesisPush(lua_State* L, Noesis::BaseObject* obj, LifetimeHandle lifetime)
{
    Noesis::gStaticSymbols.Initialize();

    auto cls = obj->GetClassType();

    do {
        auto typeName = cls->GetTypeId();
        FOR_EACH_NOESIS_TYPE()
        cls = cls->GetBase();
    } while (cls != nullptr);

    MakeDirectObjectRef(L, obj, lifetime);
}

#undef FOR_NOESIS_TYPE

#define FOR_NOESIS_TYPE(T) void MakePolymorphicRef(lua_State* L, T* value, LifetimeHandle lifetime) { \
    NoesisPush(L, value, lifetime); \
}

FOR_EACH_NOESIS_TYPE()
#undef FOR_NOESIS_TYPE

void MakePolymorphicRef(lua_State* L, Noesis::RoutedEventArgs* value, LifetimeHandle lifetime)
{
    auto evtName = value->routedEvent->GetName();
    auto const& events = Noesis::gStaticSymbols.Events;

    #define DEFN_EVENT(e, args) if (evtName == events.e) { MakeDirectObjectRef(L, static_cast<Noesis::args##Args*>(value), lifetime); return; }
    #include <Lua/Libs/ClientUI/Events.inl>
    #undef DEFN_EVENT

    MakeDirectObjectRef(L, value, lifetime);
}

END_NS()

/// <lua_module>UI</lua_module>
BEGIN_NS(ecl::lua::ui)

// Scope a template/style to one control. The dictionary is held by a detached
// FrameworkElement while the dependency property takes its own strong reference.
STDString TryApplyXamlResource(lua_State* L, Noesis::FrameworkElement* element,
    FixedString property, char const* expectedKey, char const* source, char const* key)
{
    if (!ClientState::FromLua(L)->GetDeferredUIEvents().IsDispatchingOnRenderThread()) {
        return "WrongThread";
    }
    Noesis::gStaticSymbols.Initialize();
    auto dp = Noesis::TypeHelpers::GetDependencyProperty(element->GetClassType(), property);
    if (!dp || !Noesis::TypeHelpers::IsDescendantOf(dp->GetType(), Noesis::gStaticSymbols.TypeClasses.BaseObject.Type)) {
        return "IncompatibleProperty";
    }
    auto stored = element->mValues.Find(dp);
    if (stored == element->mValues.End() || !stored->value->flags.isInitialized || stored->value->flags.isComplex) {
        return "NoLiteralValue";
    }
    auto expected = element->FindNodeResource(expectedKey, true);
    if (!expected || stored->value->value.simple != expected) return "DifferentValue";
    auto container = Noesis::LoadXaml(source);
    if (!container) return "MissingLibrary";
    auto value = container->FindNodeResource(key, false);
    if (value == expected) return "MissingCustomResource";
    if (!value || !Noesis::TypeHelpers::IsDescendantOf(value->GetClassType(), static_cast<Noesis::TypeClass const*>(dp->GetType()))) {
        return "IncompatibleResource";
    }
    bg3se::lua::NoesisPush(L, value, bg3se::lua::GetCurrentLifetime(L));
    bg3se::lua::AnyRef resource;
    resource.Index = lua_gettop(L);
    Noesis::DependencyObjectHelpers::SetDependencyProperty(L, element, dp, resource);
    lua_pop(L, 1);
    return "Applied";
}

// Use the game's collection rather than appending a bare visual child. The
// collection updates both parents and invalidates the panel's layout.
static Noesis::BaseCollection* GetWritablePanelChildren(lua_State* L, Noesis::FrameworkElement* panel)
{
    if (!panel || !ClientState::FromLua(L)->GetDeferredUIEvents().IsDispatchingOnRenderThread()) return nullptr;
    Noesis::gStaticSymbols.Initialize();
    auto& symbols = Noesis::gStaticSymbols;
    auto type = panel->GetClassType();
    auto panelType = Noesis::Reflection::GetType(Noesis::MakeNoesisSymbol("Panel"));
    if (!panelType || !Noesis::TypeHelpers::IsDescendantOf(type, static_cast<Noesis::TypeClass const*>(panelType))) return nullptr;

    // ItemsControl owns the generated children of an items host.
    auto itemsHost = Noesis::TypeHelpers::GetDependencyProperty(type, FixedString("IsItemsHost"));
    if (!itemsHost || itemsHost->GetType() != symbols.Types.Bool.Type) return nullptr;
    auto effective = static_cast<bool const*>(itemsHost->GetValue(panel));
    if (!effective || *effective) return nullptr;

    auto children = Noesis::TypeHelpers::GetProperty(type, FixedString("Children"));
    if (!children) return nullptr;
    auto propertyType = children->GetContentType()->GetClassType();
    Noesis::BaseObject* collection = nullptr;
    if (propertyType == symbols.Types.TypePointer.Type) {
        children->GetCopy(panel, &collection);
    } else if (propertyType == symbols.Types.TypePtr.Type) {
        auto stored = static_cast<Noesis::Ptr<Noesis::BaseRefCounted> const*>(children->Get(panel));
        if (stored) collection = stored->GetPtr();
    }
    auto collectionType = Noesis::Reflection::GetType(Noesis::MakeNoesisSymbol("UIElementCollection"));
    if (!collection || !collectionType || !Noesis::TypeHelpers::IsDescendantOf(collection->GetClassType(),
        static_cast<Noesis::TypeClass const*>(collectionType))) return nullptr;
    return static_cast<Noesis::BaseCollection*>(collection);
}

Noesis::FrameworkElement* AppendPanelXaml(lua_State* L, Noesis::FrameworkElement* panel, char const* source)
{
    auto children = GetWritablePanelChildren(L, panel);
    if (!children) return nullptr;
    auto child = Noesis::LoadXaml(source);
    if (!child || children->AddComponent(child.GetPtr()) < 0) return nullptr;
    return child.GetPtr();
}

bool RemovePanelChild(lua_State* L, Noesis::FrameworkElement* panel, Noesis::FrameworkElement* child)
{
    auto children = GetWritablePanelChildren(L, panel);
    if (!children || !child) return false;
    auto index = children->IndexOfComponent(child);
    if (index < 0) return false;
    children->RemoveItem(static_cast<uint32_t>(index));
    return true;
}

Noesis::FrameworkElement* GetRoot(lua_State* L)
{
    Noesis::gStaticSymbols.Initialize();

    if (!ClientState::FromLua(L)->GetDeferredUIEvents().IsDispatchingOnRenderThread()) {
        WARN_ONCE(
            "Accessing Noesis state (Ext.UI.GetRoot()) from the global context carries a risk of crashing; "
            "use Ext.UI.Defer(...) to ensure Noesis is only accessed from a deferred context."
        );
    }

    return (*GetStaticSymbols().ls__gGlobalResourceManager)->UI->NoesisUIManager.MainCanvas;
}

bg3se::ui::UIStateMachine* GetStateMachine()
{
    Noesis::gStaticSymbols.Initialize();
    return (*GetStaticSymbols().ls__gGlobalResourceManager)->UI->StateMachine.StateMachineComponent;
}

using FireStateEventProc = void(bg3se::ui::UIStateMachine*, bg3se::ui::UIStateMachine::EventResult&, bg3se::ui::UIStateMachine::EntityContext const&, bg3se::ui::UIStateMachine::EventArgs const&);

void SetState(lua_State* L, FixedString state, std::optional<FixedString> subState, std::optional<bool> clearState, std::optional<int16_t> playerId)
{
    ERR("Ext.UI.SetState(): Deprecated");
}

bool RegisterType(lua_State* L, StringView name, HashMap<FixedString, bg3se::ui::CustomPropertyDefn> properties,
    std::optional<StringView> wrappedContextType)
{
    Noesis::gStaticSymbols.Initialize();
    auto clsName = ClassDefinitionBuilder::MakeFullName(name);

    // Fixup names
    for (auto& prop : properties) {
        prop.Value().Name = prop.Key();
    }

    // Name conflicts with an existing Noesis type?
    if (Noesis::Reflection::GetType(clsName) != nullptr) {
        
        auto dynClass = gDynamicClasses.try_get(FixedString(clsName.Str()));
        if (!dynClass) {
            // Not an SE type, cannot replace
            luaL_error(L, "A Noesis type already exists with this name: %s", name.data());
            return false;
        }

        // If the definition didn't change, just replace the handlers without modifying the class defn
        if ((*dynClass)->MatchesDefinition(properties, wrappedContextType)) {
            (*dynClass)->UpdateHandlers(properties);
            return true;
        }

        if (gExtender->GetConfig().DeveloperMode) {
            WARN("Re-registering Noesis type '%s' with different definition - this is only supported in developer mode!", clsName.Str());
        } else {
            luaL_error(L, "Attempted to re-register Noesis type '%s' with different definition", clsName.Str());
            return false;
        }
    }

    return ClassDefinitionBuilder::RegisterNew(L, clsName, properties, wrappedContextType);
}

Noesis::BaseComponent* Instantiate(lua_State* L, STDString name, std::optional<Noesis::BaseComponent*> wrappedContext)
{
    if (name.substr(0, 4) != "se::") {
        name = "se::" + name;
    }

    auto cls = gDynamicClasses.try_get(FixedString(name));
    if (!cls) {
        luaL_error(L, "No custom class found with name '%s'", name.c_str());
        return nullptr;
    }

    auto inst = (*cls)->Construct(wrappedContext.value_or(nullptr));
    if (!inst) {
        luaL_error(L, "Unable to construct data context '%s' - invalid parameters", name.c_str());
        return nullptr;
    }

    return inst;
}

// Puts a Lua string, boolean or number in a Noesis box (BoxedValue), the way XAML passes a
// CommandParameter, e.g. widget.DataContext.CustomEvent:Execute(Ext.UI.Box("OpenOptions")).
// The box is kept alive until the end of the frame; the UI keeps its own reference to a box it holds
// on to (e.g. a property's value).
Noesis::BaseComponent* Box(lua_State* L, lua::AnyRef value)
{
    Noesis::Ptr<Noesis::BoxedValue> boxed;
    switch (lua_type(L, value.Index)) {
    case LUA_TSTRING:
        boxed = Noesis::Boxing::Box(Noesis::String(lua::get<char const*>(L, value.Index)));
        break;

    case LUA_TBOOLEAN:
        boxed = Noesis::Boxing::Box(lua_toboolean(L, value.Index) != 0);
        break;

    case LUA_TNUMBER:
        if (lua_isinteger(L, value.Index)) {
            auto n = lua_tointeger(L, value.Index);
            if (n < INT32_MIN || n > INT32_MAX) {
                luaL_error(L, "Ext.UI.Box: integer out of the 32-bit range");
                return nullptr;
            }
            boxed = Noesis::Boxing::Box((int32_t)n);
        } else {
            boxed = Noesis::Boxing::Box((float)lua_tonumber(L, value.Index));
        }
        break;

    default:
        luaL_error(L, "Ext.UI.Box: expected a string, a boolean or a number");
        return nullptr;
    }

    auto ptr = boxed.GetPtr();
    ecl::lua::ClientState::FromLua(L)->GetBoxedValues().push_back(Noesis::Ptr<Noesis::BaseComponent>(ptr));
    return ptr;
}

PlayerPickingHelper* GetPickingHelper(lua_State* L, uint16_t playerIndex)
{
    auto picking = ecl::lua::ClientState::FromLua(L)->GetEntitySystemHelpers().GetSystem<ecl::PickingHelperManager>();
    auto it = picking->PlayerHelpers.find(playerIndex);
    if (it != picking->PlayerHelpers.end()) {
        return it.Value();
    }
    else {
        return nullptr;
    }
}

ecl::CursorControl* GetCursorControl()
{
    auto cc = GetStaticSymbols().ecl__gCursorControl;
    if (cc && *cc) {
        return *cc;
    } else {
        return nullptr;
    }
}

ecl::PlayerDragData* GetDragDrop(uint16_t playerId)
{
    auto dragDrop = GetStaticSymbols().ls__gDragDropManager;
    if (dragDrop && *dragDrop) {
        return (*dragDrop)->PlayerData.try_get(playerId);
    }

    return nullptr;
}

void NoesisErrorHandler(const char* file, uint32_t line, const char* message, bool fatal)
{
    ERR("[Noesis] %s", message);
}

void EnableErrorReporting(bool enable)
{
    auto handler = (Noesis::ErrorHandler*)GetStaticSymbols().Noesis__gErrorHandler;
    if (enable) {
        *handler = &NoesisErrorHandler;
    } else {
        *handler = nullptr;
    }
}

void Defer(lua_State* L, FunctionRef callback)
{
    ClientState::FromLua(L)->GetDeferredUIEvents().DeferNoesisThreadCallback(
        RegistryEntry(L, callback.Index)
    );
}

// Read the engine's current VM for this exact item handle (including salt).
// Do not instantiate a view-model or retain its pointer across Lua calls.
static Noesis::BaseComponent* GetCurrentItemModel(lua_State* L, EntityHandle item)
{
    auto client = ClientState::FromLua(L);
    if (!client->GetDeferredUIEvents().IsDispatchingOnRenderThread()) {
        luaL_error(L, "Item view-model access requires Ext.UI.Defer");
    }
    auto& ecs = client->GetEntitySystemHelpers();
    auto registry = ecs.GetSingleton<bg3se::gui::registration::VMItemDataSingletonComponent>();
    if (!registry) return {};
    auto entry = registry->Objects.try_get(item);
    if (!entry || !*entry) return {};

    Noesis::gStaticSymbols.Initialize();
    auto model = static_cast<Noesis::BaseComponent*>(*entry);
    auto cls = model->GetClassType();
    if (!cls) return {};
    auto typeId = cls->GetTypeId().Str();
    if (!typeId) return {};
    std::string_view name(typeId);
    if (name != "VMItem" && name != "ls.VMItem" && name != "gui.VMItem"
        && name != "gui::VMItem" && name != "ls::VMItem") return {};

    return model;
}

static Noesis::TypeProperty const* GetBooleanProperty(Noesis::BaseComponent* model, FixedString property)
{
    if (!model) return nullptr;
    auto field = Noesis::gClassCache.GetClass(model->GetClassType()).Names.try_get(property);
    if (!field || !field->Property ||
        field->Property->GetContentType() != Noesis::gStaticSymbols.Types.Bool.Type) return {};
    return field->Property;
}

std::optional<bool> GetItemViewModelBoolean(lua_State* L, EntityHandle item, FixedString property)
{
    auto model = GetCurrentItemModel(L, item);
    auto field = GetBooleanProperty(model, property);
    if (!field) return {};
    bool value{};
    field->GetCopy(model, &value);
    return value;
}

// PropertyChanged may run on the render thread or synchronously inside an engine
// setter. Queue only numeric IDs here; no Lua call or VM pointer crosses threads.
static std::mutex itemNotificationsMutex;
static std::unordered_set<uint64_t> pendingItemNotifications;
static std::atomic_bool hasItemNotifications{};
static uint64_t nextItemWatchId{};

struct ItemBooleanWatch
{
    uint64_t Id;
    EntityHandle Item;
    Noesis::Ptr<Noesis::BaseComponent> Target;
    Noesis::INotifyPropertyChanged* Observable;
    Noesis::Symbol Property;
    RegistryEntry Callback;

    void Changed(Noesis::BaseComponent*, Noesis::PropertyChangedEventArgs const& args)
    {
        if (args.propertyName != Noesis::Symbol() && args.propertyName != Property) return;
        std::lock_guard lock(itemNotificationsMutex);
        pendingItemNotifications.insert(Id);
        hasItemNotifications.store(true);
    }

    ~ItemBooleanWatch()
    {
        Observable->PropertyChanged().Remove(Noesis::MakeDelegate(this, &ItemBooleanWatch::Changed));
    }
};

// Only accessed while holding the client Lua state pin. Heap allocation keeps
// each delegate target stable through changes to the collection.
static std::unordered_map<uint64_t, std::unique_ptr<ItemBooleanWatch>> itemWatches;

std::optional<uint64_t> SubscribeItemViewModelBoolean(lua_State* L, EntityHandle item, FixedString property, FunctionRef callback)
{
    auto model = GetCurrentItemModel(L, item);
    auto field = GetBooleanProperty(model, property);
    if (!field) return {};
    auto observable = Noesis::DynamicCast<Noesis::INotifyPropertyChanged*, Noesis::BaseComponent*>(model);
    if (!observable) return {};
    auto id = ++nextItemWatchId;
    auto watch = std::make_unique<ItemBooleanWatch>();
    watch->Id = id;
    watch->Item = item;
    watch->Target.Reset(model);
    watch->Observable = observable;
    watch->Property = field->GetName();
    watch->Callback = RegistryEntry(L, callback.Index);
    observable->PropertyChanged().Add(Noesis::MakeDelegate(watch.get(), &ItemBooleanWatch::Changed));
    itemWatches.emplace(id, std::move(watch));
    return id;
}

bool UnsubscribeItemViewModelBoolean(lua_State* L, uint64_t id)
{
    if (!ClientState::FromLua(L)->GetDeferredUIEvents().IsDispatchingOnRenderThread())
        luaL_error(L, "UnsubscribeItemViewModelBoolean requires Ext.UI.Defer");
    return itemWatches.erase(id) != 0;
}

bool IsItemViewModelBooleanSubscriptionCurrent(lua_State* L, uint64_t id)
{
    auto it = itemWatches.find(id);
    return it != itemWatches.end() && it->second->Target.GetPtr() == GetCurrentItemModel(L, it->second->Item);
}

void DispatchItemModelChanges(lua_State* L)
{
    if (!hasItemNotifications.load()) return;
    std::unordered_set<uint64_t> dirty;
    {
        std::lock_guard lock(itemNotificationsMutex);
        dirty.swap(pendingItemNotifications);
        hasItemNotifications.store(false);
    }
    for (auto id : dirty) {
        auto it = itemWatches.find(id);
        if (it != itemWatches.end()) {
            LuaDelegate<void()> handler(L, it->second->Callback);
            handler.Call(L, {});
        }
    }
}

void ReleaseItemModelWatches()
{
    itemWatches.clear();
    std::lock_guard lock(itemNotificationsMutex);
    pendingItemNotifications.clear();
    hasItemNotifications.store(false);
}

static uint64_t nextConsumptionListener{};
static std::map<uint64_t, RegistryEntry> consumptionListeners;

std::optional<uint64_t> SubscribeItemConsumptionEntry(lua_State* L, FunctionRef callback)
{
    if (!consumption::Available()) return {};
    auto id = ++nextConsumptionListener;
    consumptionListeners.emplace(id, RegistryEntry(L, callback.Index));
    consumption::ListenThrough(id);
    return id;
}

bool UnsubscribeItemConsumptionEntry(uint64_t id)
{
    auto removed = consumptionListeners.erase(id) != 0;
    if (removed && consumptionListeners.empty()) consumption::Clear();
    return removed;
}

void ReleaseItemConsumptionListeners()
{
    consumption::Clear();
    consumptionListeners.clear();
}

void DispatchItemConsumptionEntries(lua_State* L)
{
    if (!consumption::HasEntries()) return;
    consumption::Batch batch;
    consumption::Drain(batch);
    if (batch.Dropped) WARN("Client item consumption queue overflow (%llu entries)", (unsigned long long)batch.Dropped);
    auto& ecs = ClientState::FromLua(L)->GetEntitySystemHelpers();
    for (size_t i = 0; i < batch.Count; ++i) {
        auto const& entry = batch.Entries[i];
        auto actor = ecs.NetIdToEntity(NetId(entry.Actor));
        auto item = ecs.NetIdToEntity(NetId(entry.Item));
        if (!actor || !item) continue;
        uint64_t delivered{};
        while (true) {
            // Lua callbacks may remove listeners or create new ones during dispatch.
            auto it = consumptionListeners.upper_bound(delivered);
            if (it == consumptionListeners.end() || it->first > entry.LastListener) break;
            delivered = it->first;
            LuaDelegate<void(EntityHandle, EntityHandle, double)> callback(L, it->second);
            callback.Call(L, {*actor, *item, entry.Timestamp});
        }
    }
}

void RegisterUILib()
{
    DECLARE_MODULE(UI, Client)
    BEGIN_MODULE()
    MODULE_FUNCTION(GetRoot)
    MODULE_FUNCTION(TryApplyXamlResource)
    MODULE_FUNCTION(AppendPanelXaml)
    MODULE_FUNCTION(RemovePanelChild)
    MODULE_FUNCTION(GetItemViewModelBoolean)
    MODULE_FUNCTION(SubscribeItemConsumptionEntry)
    MODULE_FUNCTION(UnsubscribeItemConsumptionEntry)
    MODULE_FUNCTION(SubscribeItemViewModelBoolean)
    MODULE_FUNCTION(UnsubscribeItemViewModelBoolean)
    MODULE_FUNCTION(IsItemViewModelBooleanSubscriptionCurrent)
    MODULE_FUNCTION(GetStateMachine)
    MODULE_FUNCTION(SetState)
    MODULE_FUNCTION(RegisterType)
    MODULE_FUNCTION(Instantiate)
    MODULE_FUNCTION(Box)
    MODULE_FUNCTION(GetPickingHelper)
    MODULE_FUNCTION(GetCursorControl)
    MODULE_FUNCTION(GetDragDrop)
    MODULE_FUNCTION(Defer)
    MODULE_FUNCTION(EnableErrorReporting)
    END_MODULE()
}

END_NS()
