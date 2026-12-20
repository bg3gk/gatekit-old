-- The overlay: GateKit's part of the windows inside the game.
--
--   the open / close key    one key for the mod menu; rebindable
--   the HUD button          a small button under the minimap; can be turned off
--   the settings windows    GateKit controls and Weave appearance/input
--
-- What every Weave window of every mod shares - theme, text size, input blocking, Esc, the
-- rescue - belongs to the Weave mod (Weave.Settings, Weave.RegisterWindow, Weave.Rescue). The
-- GK.Overlay* functions below still answer for all of it, so callers see one set of settings;
-- the Weave ones are passed through to Weave.
--
-- GateKit's own settings are kept in "Script Extender/Gwynerva_GateKit/overlay.json".
-- Without a Script Extender Weave can run on (Mount returns nil) there is no settings window
-- and no HUD button; the settings, the key and input blocking work all the same.

local DIR = "Gwynerva_GateKit/"
local FILE = DIR .. "overlay.json"
local UI = Weave
local now = Ext.Utils.MonotonicTime

-- This file's own settings; theme, font, blockKeys, blockMouse are Weave's.
local DEFAULTS = {
    key = "F11",
    hudButton = true,
    hudX = 0,             -- the HUD button's offset from its place under the minimap, in pixels
    hudY = 0,
}
local WEAVE_KEYS = { theme = true, font = true, blockKeys = true, blockMouse = true }
local O = {}
for key, value in pairs(DEFAULTS) do O[key] = value end

local function readJson(file)
    local ok, text = pcall(Ext.IO.LoadFile, file)
    if not ok or not text or text == "" then return nil end
    local parsed, value = pcall(Ext.Json.Parse, text)
    return parsed and type(value) == "table" and value or nil
end

do
    -- Before the overlay had its own file these lived in the console's settings.
    local saved = readJson(FILE) or readJson(DIR .. "console.json") or {}
    for key, default in pairs(DEFAULTS) do
        if type(saved[key]) == type(default) then O[key] = saved[key] end
    end
    -- Before Weave was a mod of its own, its four settings were kept here: carried over once.
    if not UI.Settings.Saved() then
        local carried = {}
        for key in pairs(WEAVE_KEYS) do
            if saved[key] ~= nil then carried[key] = saved[key] end
        end
        if next(carried) then UI.Settings.Set(carried) end
    end
end

local dirty, nextSave = false, 0
local listeners = {}
local capturingKey = false
local settings                -- the settings document, once asked for
local weaveSettings
local extensions
local hud                     -- the HUD button's document
local hudState = { found = false, visible = false, hovered = false }

-- GateKit's own Weave components (overlay.weave, hud.weave) are found next to this file.
UI.AddRoot("Mods/Gwynerva_GateKit/ScriptExtender/Lua/Client/ui/")

GK.Overlay = {}

--- A setting's value: GK.Overlay.Get("font").
function GK.Overlay.Get(key)
    if WEAVE_KEYS[key] then return UI.Settings.Get(key) end
    return O[key]
end

--- fn(key, value) after a setting changed (GateKit's or Weave's).
function GK.Overlay.OnChange(fn) listeners[#listeners + 1] = fn end

--- Makes a hand-built window part of the overlay: while isOpen() the game's input is held
--- back (as the settings say) and Esc calls close(). Passed on to Weave.RegisterWindow.
function GK.Overlay.Register(window) UI.RegisterWindow(window) end

local FONT_LABELS = { { value = "", label = "As Script Extender sets it" } }
for _, name in ipairs(UI.Fonts) do FONT_LABELS[#FONT_LABELS + 1] = { value = name, label = name } end

local function syncSettings()
    local state = { themes = UI.Themes(), fonts = FONT_LABELS, capturing = capturingKey }
    for key in pairs(DEFAULTS) do state[key] = O[key] end
    for key in pairs(WEAVE_KEYS) do state[key] = UI.Settings.Get(key) end
    if settings then settings:Set(state) end
    if weaveSettings then weaveSettings:Set(state) end
end

local function notify(key, value)
    syncSettings()
    for _, fn in ipairs(listeners) do pcall(fn, key, value) end
end

UI.Settings.OnChange(notify)

local function apply(key, value)
    if O[key] == value then return end
    O[key] = value
    dirty = true
    notify(key, value)
end

--- Changes overlay settings: any of theme, font, key, blockKeys, blockMouse, hudButton, hudX,
--- hudY; `settings = true | false` opens or closes the settings window; `defaults = true` puts
--- everything back. Returns GK.OverlayState().
function GK.OverlaySet(opts)
    opts = opts or {}
    local weave = {}
    for key in pairs(WEAVE_KEYS) do weave[key] = opts[key] end
    weave.defaults = opts.defaults
    if next(weave) then UI.Settings.Set(weave) end
    if opts.defaults then
        for key, value in pairs(DEFAULTS) do apply(key, value) end
    end
    if opts.key ~= nil and tostring(opts.key) ~= "" then apply("key", tostring(opts.key)) end
    if opts.hudButton ~= nil then apply("hudButton", opts.hudButton and true or false) end
    for _, key in ipairs({ "hudX", "hudY" }) do
        if tonumber(opts[key]) then apply(key, math.floor(tonumber(opts[key]) + 0.5)) end
    end
    if opts.settings ~= nil then GK.OverlaySettings(opts.settings) end
    if opts.rescue then GK.OverlayRescue() end
    return GK.OverlayState()
end

--- The overlay as data: the settings, the themes there are, where the HUD button is.
function GK.OverlayState()
    local out = { themes = UI.Themes(), fonts = UI.Fonts, capturingKey = capturingKey,
        settingsOpen = settings ~= nil and settings:IsOpen() or false, anyOpen = UI.Blocking(), has = UI.Has(),
        hud = { visible = hudState.visible, found = hudState.found, x = hudState.x, y = hudState.y,
            hovered = hudState.hovered } }
    for key in pairs(DEFAULTS) do out[key] = O[key] end
    for key in pairs(WEAVE_KEYS) do out[key] = UI.Settings.Get(key) end
    return out
end

--- The way back when a window cannot be found or grabbed: every Weave window (the console
--- included) returns to its default place and size. Also `!gkrescue` (or `!weaverescue`) in
--- the Script Extender console.
function GK.OverlayRescue()
    return UI.Rescue()
end

-- --- The settings window ------------------------------------------------------------------

local function status(text)
    if settings and settings.state then settings:Set("status", text) end
end

local function buildSettings()
    -- The window is ui/overlay.weave; these are the functions its template calls.
    settings = UI.Mount("overlay", { env = {
        set = function(key, value) GK.OverlaySet({ [key] = value }) end,
        captureKey = function()
            capturingKey = true
            syncSettings()
        end,
        rescue = function()
            GK.OverlayRescue()
            status("Every window is back at its default place.")
        end,
        defaults = function()
            for key, value in pairs(DEFAULTS) do apply(key, value) end
            status("Defaults restored.")
        end,
    } })
    syncSettings()
end

--- Opens (true), closes (false) or toggles (nil) the overlay settings window. False when Weave
--- cannot run on this Script Extender.
function GK.OverlaySettings(open)
    if not settings then buildSettings() end
    if not settings then return false end
    if open == nil then return settings:Toggle() end
    return settings:Open(open)
end

-- The demo's "Settings" menu item (and any other mod asking Weave for settings) opens this one.
UI.Settings.SetWindow(function(open)
    if not weaveSettings and open ~= false then
        weaveSettings = UI.Mount("weave-settings", { env = {
            set = function(key, value) UI.Settings.Set({ [key] = value }) end,
            defaults = function() UI.Settings.Set({ defaults = true }) end,
            demo = function() UI.Demo(true) end,
            rescue = function() UI.Rescue() end,
            ejectTheme = function() weaveSettings:Set("status", "Written: " .. UI.Eject("theme.css")) end,
            openExtensions = function()
                extensions = extensions or UI.Mount("weave-extensions", { env = {
                    setExtension = function(id, enabled)
                        UI.Extensions.SetEnabled(id, enabled)
                        extensions:Set("rows", UI.Extensions.List())
                    end,
                } })
                if extensions then
                    extensions:Set("rows", UI.Extensions.List())
                    extensions:Open(true)
                end
            end,
        } })
        syncSettings()
    end
    if not weaveSettings then return false end
    if open == nil then return weaveSettings:Toggle() end
    return weaveSettings:Open(open)
end)

-- --- The HUD button -----------------------------------------------------------------------
-- The game lays its HUD out on a fixed canvas (3840 x 2160 units) scaled to the screen; the
-- minimap sits in a container at the top right. Its size is read from the game's own UI tree
-- (read only), so the button stays under the minimap at any resolution and UI scale, and
-- disappears with it in dialogues, cutscenes and menus. Noesis may only be touched from
-- Ext.UI.Defer; nothing is ever written to it.

local function findNamed(element, name, depth, budget)
    if budget.left <= 0 then return nil end
    budget.left = budget.left - 1
    local count = 0
    pcall(function() count = element.VisualChildrenCount end)
    local children = {}
    for i = 1, count do
        local ok, child = pcall(function() return element:VisualChild(i) end)
        if ok and child then
            local childName
            pcall(function() childName = child:GetProperty("Name") end)
            if childName == name then return child end
            children[#children + 1] = child
        end
    end
    if depth <= 1 then return nil end
    for _, child in ipairs(children) do
        local found = findNamed(child, name, depth - 1, budget)
        if found then return found end
    end
    return nil
end

local function number(element, property)
    local ok, value = pcall(function() return element:GetProperty(property) end)
    value = ok and tonumber(value) or nil
    if value and value == value and value > 0 then return value end     -- not NaN
    return nil
end

local function margin(element)
    return element:GetProperty("Margin") or { 0, 0, 0, 0 }
end

local function offset(element)
    local ok, x, y = pcall(function()
        local transform = element:GetProperty("RenderTransform")
        local children = transform and transform:GetProperty("Children")
        local translate = children and children[4]
        return translate:GetProperty("X"), translate:GetProperty("Y")
    end)
    return ok and tonumber(x) or 0, ok and tonumber(y) or 0
end

local function measureMinimap()
    local found = false
    pcall(function()
        local root = Ext.UI.GetRoot()
        local content = root and root:Find("ContentRoot")
        if not content then return end
        local widget = findNamed(content, "Minimap", 1, { left = 80 })
        if not widget then return end
        local visible = true
        pcall(function() visible = widget:GetProperty("IsVisible") ~= false end)
        pcall(function() visible = visible and tostring(widget:GetProperty("Visibility")) == "Visible" end)
        local container = findNamed(widget, "MinimapContainer", 8, { left = 300 })
        if not container then return end
        local journal = findNamed(container, "JournalBtn", 2, { left = 100 })
        local photo = findNamed(container, "PhotoModeBtn", 2, { left = 100 })
        if not (journal and photo) then return end
        local canvasW, canvasH = number(widget, "ActualWidth"), number(widget, "ActualHeight")
        local w, h = number(container, "ActualWidth"), number(container, "ActualHeight")
        local photoW, photoH = number(photo, "ActualWidth"), number(photo, "ActualHeight")
        if not (canvasW and canvasH and w and h and photoW and photoH) then return end
        local mapMargin, journalMargin, photoMargin = margin(container.VisualParent), margin(journal), margin(photo)
        local journalX = (journalMargin[1] - journalMargin[3]) / 2
        local photoX = (photoMargin[1] - photoMargin[3]) / 2
        local dx, dy = offset(container)
        pcall(function() visible = visible and container:GetProperty("IsVisible") ~= false end)
        pcall(function() visible = visible and journal:GetProperty("IsVisible") ~= false end)
        local opacity = 1
        local ancestor = container
        for _ = 1, 32 do
            if not ancestor or ancestor == root then break end
            local ok, value = pcall(function() return ancestor:GetProperty("Opacity") end)
            if ok and type(value) == "number" then opacity = opacity * value end
            if ancestor == content then break end
            local parentOk, parent = pcall(function() return ancestor.VisualParent end)
            ancestor = parentOk and parent or nil
        end
        hudState.canvas = { canvasW, canvasH }
        -- The journal is centered at the bottom. Mirror the photo button around its center.
        hudState.anchor = {
            canvasW - mapMargin[3] - w / 2 + 2 * journalX - photoX + dx,
            mapMargin[2] + h - photoMargin[4] - photoH / 2 + dy,
        }
        hudState.diameter = photoW
        hudState.opacity = math.max(0, math.min(1, opacity))
        hudState.minimapVisible = visible
        found = true
    end)
    hudState.found = found
end

local function placeHud()
    local show = O.hudButton and hudState.found and hudState.minimapVisible and hudState.opacity > 0.01
    if show and not hud then
        local backgrounds = {}
        for _, state in ipairs({ "d", "h", "p" }) do
            local path = "Public/Game/GUI/Assets/Buttons/btn_hudNav_" .. state .. ".DDS"
            if UI.Backend.capabilities().files then
                local ok, size = pcall(Ext.IMGUI.GetImageSize, path)
                if ok and size then backgrounds[state] = path end
            end
            if not backgrounds[state] then backgrounds[state] = UI.Backend.readArtwork(path, "data", 76) end
        end
        hud = UI.Mount("hud", { env = {
            toggle = function() if GK.ModMenu then GK.ModMenu.Open() end end,
            settings = function() GK.OverlaySettings(true) end,
            -- a click on the button must not also be a click into the world behind it
            hover = function(on) hudState.hovered = on hud:Set("hovered", on) end,
            background = function(state) return backgrounds[state] or backgrounds.d end,
            drawArtwork = UI.Backend.drawArtwork,
        } })
    end
    if not hud or not hud.window then return end
    if hudState.window ~= hud.window then       -- built anew: it has to be placed again
        hudState.window, hudState.placed, hudState.visible = hud.window, nil, false
        hudState.measured, hudState.desired = nil, nil
    end
    if not show then
        if hudState.visible then
            hud:Close()
            hudState.visible = false
            hudState.hovered = false
            hudState.pressed = false
            hud:Set("hovered", false)
            hud:Set("pressed", false)
        end
        return
    end
    local viewport = UI.Backend.viewport()
    -- the canvas is fitted into the picture whole: the tighter of the two directions decides
    local scale = math.min(viewport[1] / hudState.canvas[1], viewport[2] / hudState.canvas[2])
    local x = math.floor((viewport[1] - hudState.canvas[1] * scale) / 2 + hudState.anchor[1] * scale + O.hudX + 0.5)
    local y = math.floor((viewport[2] - hudState.canvas[2] * scale) / 2 + hudState.anchor[2] * scale + O.hudY + 0.5)
    local control = hud:Get("#toggle")
    if control and control.widget then
        local rect = control.widget.LastRect
        local measured = rect and rect[3] - rect[1] or 0
        if measured > 1 then
            local desired = hudState.diameter * scale
            if hudState.measured ~= measured or hudState.desired ~= desired then
                hudState.measured, hudState.desired = measured, desired
                if math.abs(desired - measured) > 1 then
                    local diameter = control.widget.Size[1] * desired / measured
                    control.widget.Size = { diameter, diameter }
                    hud:Set("diameter", diameter)
                end
            end
        end
    end
    if hud:Value("opacity") ~= hudState.opacity then hud:Set("opacity", hudState.opacity) end
    if hudState.placed ~= x .. ":" .. y then
        hudState.placed = x .. ":" .. y
        hudState.x, hudState.y = x, y
        UI.Backend.setPos(hud.window, { x, y }, { 0.5, 0.5 })
    end
    if not hudState.visible then
        -- shown without doc:Open(), which would bring it to the front and take the keyboard
        hudState.visible = true
        UI.Backend.setOpen(hud.window, true)
        hud.open = true
    end
end

-- --- Per frame ----------------------------------------------------------------------------

local function save()
    local ok, text = pcall(Ext.Json.Stringify, O, { Beautify = true })
    if ok then pcall(Ext.IO.SaveFile, FILE, text) end
end

local lastHudError
Ext.Events.Tick:Subscribe(function()
    local t = now()
    if dirty and t >= nextSave then
        nextSave = t + 1500
        dirty = false
        save()
    end
    if O.hudButton then
        Ext.UI.Defer(measureMinimap)
    end
    local ok, problem = pcall(placeHud)
    if not ok and problem ~= lastHudError then
        Ext.Utils.PrintWarning("[GateKit] HUD: " .. tostring(problem))
    end
    lastHudError = problem
end)

Ext.Events.Shutdown:Subscribe(save)

-- --- Keys and mouse -----------------------------------------------------------------------
-- Weave holds keys and clicks back while a window is open and closes the top one on Esc.
-- GateKit claims its own key (and every key while one is being captured) before that. Both are
-- for the person at the keyboard: a key pressed through the bridge (`e.Injected`) is meant for the
-- game, so it neither becomes the console's key nor opens the console, and is not claimed.

UI.OnKey(function(e, key, down)
    if e.Injected then return false end
    if capturingKey then
        if down and not e.Repeat then
            capturingKey = false
            if key ~= "ESCAPE" then apply("key", key) end
            syncSettings()
        end
        e:PreventAction()
        return true
    end
    if key == O.key then
        if down and not e.Repeat and GK.ModMenu then GK.ModMenu.Open() end
        e:PreventAction()
        return true
    end
    return false
end)

-- A press on the HUD button is kept from the game. The button's hover is the real pointer's: a
-- click given through the bridge (an aim confirmed) lands where the game's own pointer is and passes.
Ext.Events.MouseButtonInput:Subscribe(function(e)
    if e.Injected then return end
    if e.Button == 1 and ((e.Pressed and hudState.hovered and hudState.visible) or hudState.pressed) then
        hudState.pressed = e.Pressed
        if hud then hud:Set("pressed", e.Pressed) end
        e:PreventAction()
        return
    end
    if e.Pressed and hudState.hovered and hudState.visible then e:PreventAction() end
end)

Ext.RegisterConsoleCommand("gkui", function() GK.OverlaySettings() end)
Ext.RegisterConsoleCommand("gkrescue", function() GK.OverlayRescue() end)
