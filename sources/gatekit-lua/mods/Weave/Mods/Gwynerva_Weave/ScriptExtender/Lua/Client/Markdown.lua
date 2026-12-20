local W = Weave
W.Markdown = {}

local function inline(text)
    local parts = {}
    local rest = text
    while rest ~= "" do
        local from, last, image, label, url = rest:find("(!?)%[([^%]]+)%]%(([^%s%)]+)%)")
        local startBold, endBold, bold = rest:find("%*%*([^*]+)%*%*")
        local startItalic, endItalic, italic = rest:find("%*([^*]+)%*")
        local startCode, endCode, code = rest:find("`([^`]+)`")
        local kind, value = image == "!" and "image" or "link", label
        if startBold and (not from or startBold < from) then
            from, last, kind, value, url = startBold, endBold, "strong", bold, nil
        end
        if startItalic and (not from or startItalic < from) then
            from, last, kind, value, url = startItalic, endItalic, "emphasis", italic, nil
        end
        if startCode and (not from or startCode < from) then
            from, last, kind, value, url = startCode, endCode, "code", code, nil
        end
        if not from then parts[#parts + 1] = { kind = "text", text = rest }; break end
        if from > 1 then parts[#parts + 1] = { kind = "text", text = rest:sub(1, from - 1) } end
        parts[#parts + 1] = { kind = kind, text = value, url = url }
        rest = rest:sub(last + 1)
    end
    return parts
end

function W.Markdown.Parse(source)
    local blocks, paragraph, code = {}, {}, nil
    local function emit(kind, text)
        blocks[#blocks + 1] = { kind = kind, text = text, parts = kind ~= "code" and inline(text) or {} }
    end
    local function flush()
        if #paragraph > 0 then emit("paragraph", table.concat(paragraph, " ")); paragraph = {} end
    end
    for line in (source:gsub("\r\n", "\n") .. "\n"):gmatch("(.-)\n") do
        local heading = line:match("^%s*#+%s+(.+)$")
        local bullet = line:match("^%s*[-*+]%s+(.+)$")
        local number, numbered = line:match("^%s*(%d+)[%.)]%s+(.+)$")
        if line:match("^%s*```") then
            if code then emit("code", table.concat(code, "\n")); code = nil
            else flush(); code = {} end
        elseif code then code[#code + 1] = line
        elseif heading then flush(); emit("heading", heading)
        elseif bullet then flush(); emit("list", "• " .. bullet)
        elseif numbered then flush(); emit("list", number .. ". " .. numbered)
        elseif line:match("^%s*$") then flush()
        else paragraph[#paragraph + 1] = line end
    end
    flush()
    if code then emit("code", table.concat(code, "\n")) end
    return blocks
end
