local W = Weave
local E = {}
W.Extensions = E
local records, documents = {}, {}
local settings = "Gwynerva_Weave/extensions.json"
local ok, disabled = pcall(function() return Ext.Json.Parse(Ext.IO.LoadFile(settings) or "{}") end)
if not ok or type(disabled) ~= "table" then disabled = {} end

local function uuid(value)
    assert(type(value) == "string" and value:match("^[%x%-]+$") and #value == 36, "Expected a module UUID")
    return value:lower()
end

local function key(owner, name) return owner .. "/" .. name end

local function copy(node)
    local result = { tag = node.tag, attrs = {}, children = {}, order = {}, text = node.text, line = node.line }
    for k, v in pairs(node.attrs) do result.attrs[k] = v end
    for i, attr in ipairs(node.order or {}) do result.order[i] = attr end
    for i, child in ipairs(node.children) do result.children[i] = copy(child) end
    return result
end

local function tree(node, parent)
    local attrs, classes = node.attrs, {}
    for class in (attrs.class or ""):gmatch("%S+") do classes[class] = true end
    local element = { tag = node.tag, id = attrs.id, attrs = attrs, classes = classes,
        parent = parent and parent.element, children = {} }
    local ref = { node = node, parent = parent, element = element }
    local children = {}
    for i, child in ipairs(node.children) do
        children[i] = tree(child, ref)
        element.children[i] = children[i].element
    end
    ref.children = children
    return ref
end

local function find(ref, selector, point, into)
    local attrs, element = ref.node.attrs, ref.element
    if point and attrs["extend-point"] == point then into[#into + 1] = ref end
    for _, part in ipairs(selector or {}) do
        if W.Matches(element, part) then into[#into + 1] = ref; break end
    end
    for _, child in ipairs(ref.children) do find(child, selector, point, into) end
end

local function resource(provider, path)
    assert(type(path) == "string" and path:match("^[%w_%-][%w_%.%-%/ ]*$")
        and not path:find("..", 1, true), "Expected a package-relative asset path")
    local module = Ext.Mod.GetMod(provider)
    assert(module and module.Info, "Extension provider is not loaded")
    return "Mods/" .. module.Info.Directory .. "/" .. path
end

local function apply(record, root, operation)
    local selector = operation.selector and assert(W.ParseSelectors(operation.selector), "Invalid selector")
    local matches = {}
    find(tree(root), selector, operation.point, matches)
    assert(#matches > 0, "Target not found: " .. tostring(operation.point or operation.selector))
    local fragment, action = nil, operation.action
    if operation.template then
        local problem
        fragment, problem = W.ParseXml("<group>" .. operation.template .. "</group>")
        assert(fragment, problem)
        local function qualify(node)
            if node.tag == "image" and node.attrs.src then node.attrs.src = resource(record.provider, node.attrs.src) end
            for _, child in ipairs(node.children) do qualify(child) end
        end
        qualify(fragment)
    end
    for _, match in ipairs(matches) do
        local node = match.node
        local function attribute(name, value)
            if node.attrs[name] == nil then node.order[#node.order + 1] = name end
            node.attrs[name] = value
        end
        if action == "attributes" then
            for attr, value in pairs(operation.attributes or {}) do attribute(attr, tostring(value)) end
        elseif action == "hide" then
            attribute("#show", "false")
        elseif action == "inside" then
            for _, child in ipairs(assert(fragment, "Missing template").children) do
                node.children[#node.children + 1] = copy(child)
            end
        else
            assert(action == "before" or action == "after" or action == "replace", "Unknown operation")
            local siblings = assert(match.parent, "Root can only be edited in place").node.children
            for i, sibling in ipairs(siblings) do
                if sibling == node then
                    if action == "replace" then table.remove(siblings, i) end
                    if action == "after" then i = i + 1 end
                    local children = assert(fragment, "Missing template").children
                    for j = #children, 1, -1 do table.insert(siblings, i, copy(children[j])) end
                    break
                end
            end
        end
    end
end

local function rebuild(target)
    for doc in pairs(documents) do
        if doc.owner and key(doc.owner, doc.name) == target then doc:Reload() end
    end
end

function E.Register(provider, name, spec)
    provider = uuid(provider)
    assert(type(name) == "string" and name:match("^[%w_%-]+$"), "Invalid extension name")
    assert(type(spec) == "table" and type(spec.document) == "string" and spec.document ~= "", "Missing document name")
    assert(spec.css == nil or type(spec.css) == "string", "Expected CSS text")
    assert(spec.mount == nil or type(spec.mount) == "function", "Expected a mount callback")
    for _, binding in ipairs(spec.events or {}) do
        assert(type(binding.event) == "string" and type(binding.handle) == "function", "Expected an event and a callback")
    end
    for _, operation in ipairs(spec.operations or {}) do
        assert(type(operation.action) == "string" and (type(operation.point) == "string"
            or type(operation.selector) == "string"), "Expected an action and a selector or extension point")
    end
    local target = key(uuid(spec.owner), spec.document)
    local id = key(provider, name)
    local previous = records[id]
    records[id] = { id = id, provider = provider, target = target, spec = spec }
    if previous and previous.target ~= target then rebuild(previous.target) end
    rebuild(target)
    return id
end

function E.SetEnabled(id, enabled)
    local record = records[id]
    if not record then return false end
    disabled[id] = enabled == false and true or nil
    Ext.IO.SaveFile(settings, Ext.Json.Stringify(disabled))
    rebuild(record.target)
    return true
end

function E.Unregister(id)
    local record = records[id]
    if not record then return false end
    records[id] = nil
    rebuild(record.target)
    return true
end

local function rank()
    local order = {}
    for i, id in ipairs(Ext.Mod.GetLoadOrder()) do order[tostring(id):lower()] = i end
    return order
end

local function sorted()
    local order, list = rank(), {}
    for _, record in pairs(records) do list[#list + 1] = record end
    table.sort(list, function(a, b)
        local x, y = order[a.provider] or math.maxinteger, order[b.provider] or math.maxinteger
        if x ~= y then return x < y end
        return a.id < b.id
    end)
    return list
end

function E.List()
    local list = {}
    for i, record in ipairs(sorted()) do
        local targets = {}
        for _, op in ipairs(record.spec.operations or {}) do
            targets[#targets + 1] = op.action .. " " .. (op.point or op.selector)
        end
        for _, binding in ipairs(record.spec.events or {}) do
            targets[#targets + 1] = binding.event .. (binding.selector and (" " .. binding.selector) or "")
        end
        local module = Ext.Mod.GetMod(record.provider)
        list[i] = { id = record.id, provider = record.provider, providerName = module and module.Info.Name or record.provider,
            target = record.target, order = i,
            targets = table.concat(targets, ", "), enabled = not disabled[record.id],
            status = disabled[record.id] and "Disabled" or record.status or "Waiting for window" }
    end
    return list
end

function E._prepare(doc, template)
    documents[doc] = true
    doc.extensionSheets, doc.extensions = {}, {}
    if not doc.owner then return template end
    for _, record in ipairs(sorted()) do
        if record.target == key(doc.owner, doc.name) and not disabled[record.id] then
            local candidate = copy(template)
            local applied, sheet = pcall(function()
                for _, operation in ipairs(record.spec.operations or {}) do
                    if not operation.component then apply(record, candidate, operation) end
                end
                if record.spec.css then
                    local css = record.spec.css:gsub("url%((.-)%)", function(path)
                        return "url(" .. resource(record.provider, path:gsub("^['\"]", ""):gsub("['\"]$", "")) .. ")"
                    end)
                    local result = W.ParseCss(css)
                    assert(#result.problems == 0, table.concat(result.problems, "; "))
                    return result
                end
            end)
            record.status = applied and "Applied" or tostring(sheet)
            if applied then
                template = candidate
                doc.extensions[#doc.extensions + 1] = record
                if sheet then doc.extensionSheets[#doc.extensionSheets + 1] = sheet end
            end
        end
    end
    return template
end

function E._component(doc, name, template)
    for _, record in ipairs(doc.extensions or {}) do
        local candidate
        local ok, problem = pcall(function()
            for _, operation in ipairs(record.spec.operations or {}) do
                if operation.component == name then
                    candidate = candidate or copy(template)
                    apply(record, candidate, operation)
                end
            end
        end)
        if not ok then record.status = tostring(problem)
        elseif candidate then template = candidate end
    end
    return template
end

function E._bind(doc)
    doc.extensionCleanup, doc.extensionEvents = {}, {}
    doc.extensionBindings = {}
    for _, record in ipairs(doc.extensions) do
        local context = { Document = doc, Find = function(selector) return doc:Query(selector) end,
            Call = function(name, ...)
                assert(doc.publicMethods[name], "Method is not exported")
                return doc:Call(name, ...)
            end,
            Resource = function(path) return resource(record.provider, path) end,
            OnCleanup = function(fn) doc.extensionCleanup[#doc.extensionCleanup + 1] = fn end }
        local function dispatch(fn)
            return function(...)
                local success, problem = pcall(fn, context, ...)
                if not success then record.status = tostring(problem) end
            end
        end
        context.Subscribe = function(event, fn)
            local subscription = event:Subscribe(dispatch(fn))
            context.OnCleanup(function() event:Unsubscribe(subscription) end)
            return subscription
        end
        for _, binding in ipairs(record.spec.events or {}) do
            local listener = dispatch(binding.handle)
            if binding.selector then
                local selectors = W.ParseSelectors(binding.selector) or {}
                doc.extensionBindings[#doc.extensionBindings + 1] = {
                    selectors = selectors, event = binding.event, listener = listener,
                }
                local elements = doc:Query(binding.selector)
                if #elements == 0 then record.status = "Event selector not found: " .. binding.selector end
                for _, element in ipairs(elements) do element:On(binding.event, listener, true) end
            else
                local listeners = doc.extensionEvents[binding.event] or {}
                listeners[#listeners + 1] = listener
                doc.extensionEvents[binding.event] = listeners
            end
        end
        if record.spec.mount then dispatch(record.spec.mount)() end
    end
end

function E._element(doc, element)
    for _, binding in ipairs(doc.extensionBindings or {}) do
        for _, selector in ipairs(binding.selectors) do
            if W.Matches(element, selector) then
                element:On(binding.event, binding.listener, true)
                break
            end
        end
    end
end

function E._cleanup(doc)
    for i = #(doc.extensionCleanup or {}), 1, -1 do pcall(doc.extensionCleanup[i]) end
    doc.extensionCleanup, doc.extensionEvents, doc.extensionBindings = nil, nil, nil
end

function E._forget(doc) documents[doc] = nil end

Ext.Events.Shutdown:Subscribe(function()
    for doc in pairs(documents) do E._cleanup(doc) end
end)
