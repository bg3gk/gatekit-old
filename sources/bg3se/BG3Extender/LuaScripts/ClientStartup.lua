Ext.Utils.Include(nil, "builtin://Startup.lua")
Ext.Utils.Include(nil, "builtin://BuiltinLibraryClient.lua")

local localEnvironments = {}
local localSources = {}
Ext._Internal._RegisterLocalClientSource = function(owner, path, source)
    local sources = localSources[owner] or {}
    sources[path] = source
    localSources[owner] = sources
end
Ext._Internal._LoadLocalClientExtension = function(owner, source)
    if localEnvironments[owner] then return end
    local env = Ext._Internal.ModLoader:CreateModEnv(owner)
    local sources = localSources[owner] or {}
    local cache, loading = {}, {}
    rawset(env.Ext, "Require", function(path)
        if cache[path] then return table.unpack(cache[path], 1, cache[path].n) end
        if loading[path] then error("Circular local Ext.Require: " .. path) end
        local text = sources[path]
        if not text then error("No local Lua module " .. tostring(path) .. " for " .. owner) end
        local chunk, parseError = Ext.Utils.LoadString(text, env)
        if not chunk then error(path .. ": " .. parseError) end
        loading[path] = true
        local result = table.pack(pcall(chunk))
        loading[path] = nil
        if not result[1] then error(path .. ": " .. result[2]) end
        cache[path] = table.pack(table.unpack(result, 2, result.n))
        return table.unpack(result, 2, result.n)
    end)
    local bootstrap, reason = Ext.Utils.LoadString(source, env)
    if not bootstrap then error(reason) end
    localEnvironments[owner] = env
    local ok, message = xpcall(bootstrap, debug.traceback)
    if not ok then
        local ui = env.Ext.UI
        if ui and ui.ReleaseOwnedItemModelSubscriptions then ui.ReleaseOwnedItemModelSubscriptions() end
        local visual = env.Ext.ClientVisual
        if visual and visual.ReleaseOwnedRequests then visual.ReleaseOwnedRequests() end
        error(message)
    end
end
