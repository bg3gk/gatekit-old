local registrations = {}
local document
local Cards = Ext.Require("Client/ModCards.lua")
local menu = {}
GK.ModMenu = menu

local builtins = {
    { id = "gatekit", name = "GateKit", about = "b1d5c0de-7e57-4b1d-9e0a-6d6576646b69", open = function() return GK.OverlaySettings(true) end },
    { id = "weave", name = "Weave", about = "8ee3d1c7-0362-41bc-b7c9-b10d85c62f4b", open = function() return Weave.Settings.Open(true) end },
    { id = "se", name = "Script Extender", open = function() return GK.ConsoleWindow(true) end },
}
local gameModules = {
    Shared = true, SharedDev = true, Gustav = true, GustavDev = true, GustavX = true,
    Honour = true, HonourX = true, MainUI = true, ModBrowser = true, PhotoMode = true, CrossplayUI = true,
    DiceSet_01 = true, DiceSet_02 = true, DiceSet_03 = true, DiceSet_06 = true,
}

function menu.List(query)
    local rows, catalog = {}, Cards.List()
    query = tostring(query or ""):lower()
    local function add(row)
        local search = table.concat({ row.name, row.id, row.author or "", row.folder or "", row.description or "" }, " "):lower()
        if search:find(query, 1, true) then
            rows[#rows + 1] = row
        end
    end
    for _, row in ipairs(builtins) do
        add({ id = row.id, name = row.name, available = true, about = catalog[row.about] and row.about })
        if row.about then catalog[row.about] = nil end
    end
    local mods = {}
    for id, row in pairs(catalog) do
        if registrations[id] or not gameModules[row.folder] then
            row.name = (registrations[id] and registrations[id].name) or row.name or id
            if row.name == "" then row.name = id end
            row.available = row.active and registrations[id] ~= nil
            row.about = id
            row.state = row.active and "Loaded" or "Disabled"
            mods[#mods + 1] = row
        end
    end
    table.sort(mods, function(a, b)
        local first, second = a.name:lower(), b.name:lower()
        if first == second then return a.id < b.id end
        return first < second
    end)
    for _, row in ipairs(mods) do add(row) end
    return rows
end

local function refresh(query)
    if document then document:Set("rows", menu.List(query or document.state.query)) end
end

function menu.Register(uuid, options)
    assert(type(uuid) == "string" and #uuid > 0, "ModMenu.Register requires a module UUID")
    assert(type(options) == "table" and type(options.open) == "function", "ModMenu.Register requires an open function")
    assert(options.name == nil or type(options.name) == "string", "ModMenu.Register name must be a string")
    registrations[uuid:lower()] = { name = options.name, open = options.open }
    refresh()
end

function menu.OpenEntry(id)
    id = tostring(id):lower()
    local entry = registrations[id]
    for _, row in ipairs(builtins) do
        if row.id == id then entry = row break end
    end
    if not entry then return false, "This mod does not provide a settings window." end
    local ok, result = pcall(entry.open)
    if not ok then
        Ext.Utils.PrintWarning("[GateKit] " .. id .. ": " .. tostring(result))
        return false, tostring(result)
    end
    if result == false then return false, "The window could not be opened." end
    return true
end

function menu.GetInfo(id)
    return Cards.List()[tostring(id):lower()]
end

function menu.OpenAbout(id)
    if not Cards.Open(menu.GetInfo(id)) then return false end
    if document then document:Close() end
    return true
end

function menu.Open(on)
    if not document and on ~= false then
        document = Weave.Mount("mod-menu", { env = {
            filter = refresh,
            about = menu.OpenAbout,
            openEntry = function(id)
                local ok, reason = menu.OpenEntry(id)
                document:Set("status", reason or "")
                if ok then document:Close() end
            end,
        } })
    end
    if not document then return false end
    refresh()
    if on == nil then on = not document:IsOpen() end
    local opened = document:Open(on)
    if opened then
        local search = document:Get("#mod-search")
        if search then search:Focus() end
    end
    return opened
end

Ext.RegisterConsoleCommand("gkmenu", function() menu.Open() end)
