local Cards = {}
local cache
local function try(fn, ...)
    local ok, result = pcall(fn, ...)
    if ok then return result end
end

local function json(path, context)
    local source = try(Ext.IO.LoadFile, path, context)
    if source then return try(Ext.Json.Parse, source) end
end

local function asset(folder, path)
    if type(folder) ~= "string" or not folder:match("^[%w_%-]+$")
        or type(path) ~= "string" or not path:match("^[%w_%-][%w_%.%-%/ ]*$")
        or path:find("..", 1, true) then return end
    return "Mods/" .. folder .. "/" .. path
end

local function value(info, name)
    return info and try(function() return info[name] end)
end

function Cards.List()
    cache = cache or json("Gwynerva_GateKit/ModCatalog.json") or {}
    local result = {}
    for _, record in ipairs(cache) do
        local module = record.module
        if module then
            result[module.uuid:lower()] = { id = module.uuid:lower(), folder = module.folder, name = module.name,
                author = record.author, description = record.description, version = module.version64,
                dependencies = module.dependencies, conflicts = record.conflicts, publish = record.publishHandle, package = record }
        end
    end
    local function add(module, active)
        local info = value(module, "Info")
        local id = value(info, "ModuleUUIDString")
        if not id or id == "" then return end
        id = tostring(id):lower()
        local row = result[id] or { id = id }
        row.active, row.folder = active, info.Directory
        row.name, row.author, row.description = info.Name, info.Author, info.Description
        local version = info.ModVersion
        row.version = type(version) == "table" and table.concat(version, ".") or tostring(version or "")
        row.publish = row.publish or tostring(info.PublishHandle)
        local function relations(entries)
            local labels = {}
            for _, entry in ipairs(entries or {}) do
                local name = value(entry, "Name")
                local uuid = value(entry, "ModuleUUID") or value(entry, "ModuleUUIDString")
                labels[#labels + 1] = name and name ~= "" and name or tostring(uuid or "")
            end
            return labels
        end
        row.dependencies = row.dependencies or relations(module.Dependencies)
        row.conflicts = row.conflicts or relations(module.ModConflicts)
        result[id] = row
    end
    local manager = try(Ext.Mod.GetModManager)
    for _, module in ipairs(value(manager, "AvailableMods") or {}) do add(module, false) end
    for _, id in ipairs(Ext.Mod.GetLoadOrder()) do add(Ext.Mod.GetMod(id), true) end
    return result
end

local document, loadedImages, rasterImages = nil, {}, {}
local function release()
    for path in pairs(loadedImages) do pcall(Ext.IMGUI.UnloadImageFile, path) end
    loadedImages = {}
    rasterImages = {}
end

local function image(path, fromDisk)
    if not path then return "" end
    if not Weave.Backend.capabilities().files then
        local file = fromDisk and path:match("([%x]+%.[%w]+)$")
        local localPath = fromDisk and file and ("Gwynerva_GateKit/ModArtwork/" .. file) or path
        if fromDisk and not file then return "" end
        rasterImages[path] = rasterImages[path] or Weave.Backend.readArtwork(localPath, fromDisk and "user" or "data", 96)
        return rasterImages[path] and path or ""
    end
    if fromDisk and not loadedImages[path] then
        if not try(Ext.IMGUI.LoadImageFile, path) then return "" end
        loadedImages[path] = true
    end
    return try(Ext.IMGUI.GetImageSize, path) and path or ""
end

local function version(value)
    local digits = tostring(value or "")
    if not digits:match("^%d+$") then return digits end
    local base = 2147483648
    local high, low = 0, 0
    for digit in digits:gmatch("%d") do
        low = low * 10 + tonumber(digit)
        high = high * 10 + math.floor(low / base)
        low = low % base
    end
    return ("%d.%d.%d.%d"):format(math.floor(high / 16777216) % 512,
        math.floor(high / 65536) % 256, high % 65536, low)
end

function Cards.Open(row)
    if not row then return false end
    if document then document:Destroy(); document = nil end
    release()
    local packed = row.package or {}
    local manifestPath = asset(row.folder, "GateKit.json")
    local manifest = (manifestPath and json(manifestPath, "data")) or packed.manifest or {}
    local function localImage(path)
        local resolved = asset(row.folder, path)
        return resolved and try(Ext.IO.LoadFile, resolved, "data") and image(resolved) or ""
    end
    local function artwork(cached, declared)
        local path = image(cached, true)
        return path ~= "" and path or localImage(declared)
    end
    local logo, banner = artwork(packed.logo, manifest.logo), artwork(packed.banner, manifest.banner)
    if logo == "" then logo = localImage("thumbnail.png") end
    local aboutPath = asset(row.folder, manifest.about)
    local about = packed.about or (aboutPath and try(Ext.IO.LoadFile, aboutPath, "data"))
    local blocks = about and Weave.Markdown.Parse(about) or {}
    for _, block in ipairs(blocks) do
        for _, part in ipairs(block.parts) do
            if part.kind == "image" then part.path = artwork(packed.media and packed.media[part.url], part.url) end
        end
    end
    local metadata = {}
    local function add(label, text)
        if text and text ~= "" and text ~= "0" then metadata[#metadata + 1] = { label = label, text = text } end
    end
    add("Author", row.author)
    add("Version", version(row.version))
    add("UUID", row.id)
    add("Publication ID", row.publish)
    add("Dependencies", table.concat(row.dependencies or {}, ", "))
    add("Conflicts", table.concat(row.conflicts or {}, ", "))
    document = Weave.Mount("mod-about", { env = {
        art = function(path, width, height)
            local raster = rasterImages[path]
            if raster then
                local scale = math.min(width / raster.width, height / raster.height)
                return Weave.Backend.drawArtwork(raster, raster.width * scale, raster.height * scale, 1)
            end
            local size = try(Ext.IMGUI.GetImageSize, path)
            if not size or size[1] <= 0 or size[2] <= 0 then return {} end
            local scale = math.min(width / size[1], height / size[2])
            local w, h = size[1] * scale, size[2] * scale
            return { { "image", path, 0, 0, w, h } }
        end,
        follow = function(url)
            if not try(Ext.IMGUI.OpenWebLink, url) then document:Set("status", "Could not open this link.") end
        end,
    } })
    if not document then return false end
    document:Set({ title = row.name ~= "" and row.name or row.id, logo = logo, banner = banner,
        description = row.description or "", blocks = blocks, metadata = metadata,
        active = row.active and "Loaded" or "Disabled" })
    document.window:SetSize({ 650, banner ~= "" and 620 or 460 }, "Always")
    return document:Open()
end

Ext.Events.Shutdown:Subscribe(release)
return Cards
