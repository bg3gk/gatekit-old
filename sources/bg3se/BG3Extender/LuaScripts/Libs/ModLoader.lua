--- @type Logger
local logger = Ext.CoreLib("Logger")
--- @type NetworkManager
local net = Ext.CoreLib("NetworkManager")

-- Each mod gets its own capability namespace. Keep the native token private
-- even when two consumers happen to operate on the same visual. Destruction of
-- either endpoint releases the request without walking leases on idle frames.
local function visualAccess(native)
    local proxy = setmetatable({}, {__index=native})
    local endpoints = {}
    local subscription
    local function wrap(acquireName,releaseName)
        local acquire, release = native[acquireName], native[releaseName]
        local owned = {}
        local function drop(token)
            local row = owned[token]
            if not row then return false end
            owned[token] = nil
            for _,entity in ipairs(row.entities) do
                local entries = endpoints[entity]
                if entries then
                    entries[row] = nil
                    if not next(entries) then endpoints[entity] = nil end
                end
            end
            return release(token)
        end
        proxy[releaseName] = drop
        proxy[acquireName] = function(first,second)
            local token,reason = acquire(first,second)
            if not token then return nil,reason end
            if not subscription then
                subscription=Ext.Entity.OnDestroy("Visual",function(entity)
                    local entries=endpoints[entity]
                    while entries and next(entries) do
                        local row=next(entries)
                        row.drop(row.token)
                    end
                end)
            end
            local row={token=token,drop=drop,entities={first,second}}
            owned[token]=row
            for _,entity in ipairs(row.entities) do
                endpoints[entity]=endpoints[entity] or {}
                endpoints[entity][row]=true
            end
            return token
        end
    end
    wrap("TryClaimAttachment","ReleaseAttachmentClaim")
    wrap("AcquireVisualTextureLOD","ReleaseVisualTextureLOD")
    proxy.ReleaseOwnedRequests=function()
        while next(endpoints) do
            local _,entries=next(endpoints)
            local row=next(entries)
            row.drop(row.token)
        end
        if subscription then
            Ext.Entity.Unsubscribe(subscription)
            subscription=nil
        end
    end
    return proxy
end

--- @class ModLoader
local ModLoader = {
    BootstrappingMod = nil,
    LoadedMods = {}
}

local function itemModelAccess(native)
    local owned = {}
    local consumption = {}
    local ui = setmetatable({}, {__index = native})

    if native.SubscribeItemConsumptionEntry then
        function ui.SubscribeItemConsumptionEntry(callback)
            local token = native.SubscribeItemConsumptionEntry(callback)
            if token then consumption[token] = true end
            return token
        end
        function ui.UnsubscribeItemConsumptionEntry(token)
            if not consumption[token] then return false end
            consumption[token] = nil
            return native.UnsubscribeItemConsumptionEntry(token)
        end
    end

    function ui.SubscribeItemViewModelBoolean(item, property, callback)
        assert(type(callback) == "function", "Expected an item property callback")
        local token
        token = native.SubscribeItemViewModelBoolean(item, property, function()
            if owned[token] then callback() end
        end)
        if token then owned[token] = true end
        return token
    end

    function ui.UnsubscribeItemViewModelBoolean(token)
        if not owned[token] then return false end
        local removed = native.UnsubscribeItemViewModelBoolean(token)
        owned[token] = nil
        return removed
    end

    function ui.IsItemViewModelBooleanSubscriptionCurrent(token)
        return owned[token] == true and native.IsItemViewModelBooleanSubscriptionCurrent(token)
    end

    function ui.ReleaseOwnedItemModelSubscriptions()
        for token in pairs(consumption) do native.UnsubscribeItemConsumptionEntry(token) end
        consumption = {}
        local previous = owned
        owned = {}
        native.Defer(function()
            for token in pairs(previous) do native.UnsubscribeItemViewModelBoolean(token) end
        end)
    end
    return ui
end

function ModLoader:CreateModExtensionTable(moduleUuid)
    local ext = {}
    -- Allow mutating Ext during mod load phase
    setmetatable(ext, {
        __index = Ext
    })
    
    ext.Log = logger:CreateLogModule(moduleUuid)
    ext.Utils = logger:CreateUtilsCompatModule(ext, Ext)
    ext.Net = net:CreateNetModule(Ext)
    if Ext.IsClient() and Ext.UI and Ext.UI.SubscribeItemViewModelBoolean then
        ext.UI = itemModelAccess(Ext.UI)
    end
    if Ext.IsClient() and Ext.ClientVisual and Ext.ClientVisual.TryClaimAttachment then
        ext.ClientVisual = visualAccess(Ext.ClientVisual)
    end

    -- Prevent mutating Ext after we're finished
    setmetatable(ext, {
        __index = Ext,
        
        __newindex = function (t, k, v)
            Ext.Log.PrintError("Couldn't set Ext." .. k .. ": Please avoid extending the Ext table - it is dangerous and may break compatibility!")
        end
    })
    return ext
end

function ModLoader:CreateModEnv(owner)
    owner = owner or ModuleUUID
    local ext = self:CreateModExtensionTable(owner)

    local env = {
        -- Put frequently used items directly into the table for faster access
        type = type,
        tostring = tostring,
        tonumber = tonumber,
        pairs = pairs,
        ipairs = ipairs,
        error = error,
        next = next,

        string = string,
        math = math,
        table = table,

        Ext = ext,
        Osi = Osi,
        Sandboxed = true,
        
        -- Global helper aliases for Ext.Log.Print
        _P = ext.Log.Print,
        _PW = ext.Log.PrintWarning,
        _PE = ext.Log.PrintError,
        Print = ext.Log.Print,
        print = ext.Log.Print,

        ModuleUUID = owner
    }
    -- The rest are accessed via __index
    setmetatable(env, {__index = _G})
    env._G = env
    return env
end

function ModLoader:LoadBootstrap(path, modTable)
    local previous=Mods[modTable]
    if previous and previous.Ext.UI and previous.Ext.UI.ReleaseOwnedItemModelSubscriptions then
        previous.Ext.UI.ReleaseOwnedItemModelSubscriptions()
    end
    if previous and previous.Ext.ClientVisual and previous.Ext.ClientVisual.ReleaseOwnedRequests then
        previous.Ext.ClientVisual.ReleaseOwnedRequests()
    end
    local env = self:CreateModEnv()

    Mods[modTable] = env
    self.LoadedMods[modTable] = true
    self.BootstrappingMod = modTable
    
    Ext.Utils.Include(ModuleUUID, path, env)
    self.BootstrappingMod = nil
end

return ModLoader
