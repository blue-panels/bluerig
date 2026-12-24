-- The schema of a server of GraphQL, as its introspection gives it: read
-- from the value of the JSON of the response (or of a file), shown as the
-- rows of the tree Schema, a type as SDL, a field put into a query.
--
-- The names of the root types come from the schema itself, queryType,
-- mutationType and subscriptionType: they need not be Query, Mutation and
-- Subscription.  The types of the introspection, __Type and the like, are
-- left out.

local M = {}

-- The query of introspection.  full: with specifiedByURL and isRepeatable,
-- which servers before the specification of October 2021 refuse
function M.query(full)
    local specified = full and " specifiedByURL" or ""
    local repeatable = full and " isRepeatable" or ""
    return table.concat({
        "query IntrospectionQuery { __schema {",
        " queryType { name } mutationType { name } subscriptionType { name }",
        " types { ...FullType }",
        " directives { name description" .. repeatable .. " locations args { ...InputValue } }",
        " } }",
        " fragment FullType on __Type { kind name description" .. specified,
        " fields(includeDeprecated: true) { name description args { ...InputValue }",
        " type { ...TypeRef } isDeprecated deprecationReason }",
        " inputFields { ...InputValue } interfaces { ...TypeRef }",
        " enumValues(includeDeprecated: true) { name description isDeprecated deprecationReason }",
        " possibleTypes { ...TypeRef } }",
        " fragment InputValue on __InputValue { name description type { ...TypeRef } defaultValue }",
        " fragment TypeRef on __Type { kind name ofType { kind name ofType { kind name",
        " ofType { kind name ofType { kind name ofType { kind name ofType { kind name",
        " ofType { kind name ofType { kind name } } } } } } } } }",
    })
end

------------------------------------------------------------------------
-- Reading

local function str(v)
    return type(v) == "string" and v or nil
end

local function list(v)
    return type(v) == "table" and v or {}
end

-- The schema of the value of an introspection: { roots = { query, mutation,
-- subscription }, types = { name = type }, names (sorted), directives };
-- nil and why when it is none.  The value may be the whole response, its
-- data, or __schema.
function M.read(value)
    if type(value) ~= "table" then
        return nil, "no JSON object"
    end
    local s = value
    if type(s.data) == "table" then
        s = s.data
    end
    if type(s.__schema) == "table" then
        s = s.__schema
    end
    if type(s.types) ~= "table" then
        if type(value.errors) == "table" and type(value.errors[1]) == "table" then
            return nil, tostring(value.errors[1].message)
        end
        return nil, "no __schema with types in it"
    end
    local function root(r)
        return type(r) == "table" and str(r.name) or nil
    end
    local schema = {
        roots = { query = root(s.queryType), mutation = root(s.mutationType),
                  subscription = root(s.subscriptionType) },
        types = {}, names = {}, directives = {},
    }
    for _, t in ipairs(list(s.types)) do
        local name = type(t) == "table" and str(t.name) or nil
        if name ~= nil and name:sub(1, 2) ~= "__" then
            schema.types[name] = t
            schema.names[#schema.names + 1] = name
        end
    end
    table.sort(schema.names)
    for _, d in ipairs(list(s.directives)) do
        if type(d) == "table" and str(d.name) ~= nil then
            schema.directives[#schema.directives + 1] = d
        end
    end
    return schema
end

-- A reference to a type as GraphQL writes it: [Order!]!
function M.type_text(ref)
    if type(ref) ~= "table" then
        return "?"
    end
    if ref.kind == "NON_NULL" then
        return M.type_text(ref.ofType) .. "!"
    elseif ref.kind == "LIST" then
        return "[" .. M.type_text(ref.ofType) .. "]"
    end
    return str(ref.name) or "?"
end

-- The name of the type a reference comes to: Order of [Order!]!
function M.named(ref)
    while type(ref) == "table" and (ref.kind == "NON_NULL" or ref.kind == "LIST") do
        ref = ref.ofType
    end
    return type(ref) == "table" and str(ref.name) or nil
end

------------------------------------------------------------------------
-- The rows of the tree

local GROUPS = {
    { kind = "OBJECT", label = "Objects", icon = "object" },
    { kind = "INTERFACE", label = "Interfaces", icon = "interface" },
    { kind = "UNION", label = "Unions", icon = "union" },
    { kind = "ENUM", label = "Enums", icon = "enum" },
    { kind = "INPUT_OBJECT", label = "Inputs", icon = "input" },
    { kind = "SCALAR", label = "Scalars", icon = "scalar" },
}

-- What a field opens to, under its row: its arguments, each with its type and
-- its default, and the type it gives, to go there; nothing for a field of a
-- plain value without arguments
local function field_rows(rows, schema, tname, f)
    local id = tname .. "." .. (str(f.name) or "?")
    for _, a in ipairs(list(f.args)) do
        local default = str(a.defaultValue)
        rows[#rows + 1] = { id = "a:" .. id .. "." .. (str(a.name) or "?"), parent = "f:" .. id,
                            label = (str(a.name) or "?") .. ":" .. (default ~= nil and (" " .. default) or ""),
                            info = M.type_text(a.type), kind = "arg", icon = "argument" }
    end
    local target = schema.types[M.named(f.type) or ""]
    if target ~= nil and target.kind ~= "SCALAR" then
        rows[#rows + 1] = { id = "l:" .. id, parent = "f:" .. id, label = "\u{2192} " .. target.name,
                            info = target.kind:lower():gsub("_", " "), kind = "link" }
    end
end

-- The members of type t under the row parent: fields, input fields, values
local function member_rows(rows, schema, t, parent)
    local tname = str(t.name)
    for _, f in ipairs(list(t.fields)) do
        rows[#rows + 1] = { id = "f:" .. tname .. "." .. (str(f.name) or "?"), parent = parent,
                            label = str(f.name) or "?", info = M.type_text(f.type), kind = "field",
                            icon = #list(f.args) > 0 and "call" or "field",
                            deprecated = f.isDeprecated == true }
        field_rows(rows, schema, tname, f)
    end
    for _, f in ipairs(list(t.inputFields)) do
        rows[#rows + 1] = { id = "i:" .. tname .. "." .. (str(f.name) or "?"), parent = parent,
                            label = str(f.name) or "?", info = M.type_text(f.type), kind = "input",
                            icon = "argument" }
    end
    for _, v in ipairs(list(t.enumValues)) do
        rows[#rows + 1] = { id = "v:" .. tname .. "." .. (str(v.name) or "?"), parent = parent,
                            label = str(v.name) or "?", info = "", kind = "value", icon = "value",
                            deprecated = v.isDeprecated == true }
    end
    for _, p in ipairs(list(t.possibleTypes)) do
        local n = M.named(p)
        if n ~= nil then
            rows[#rows + 1] = { id = "p:" .. tname .. "." .. n, parent = parent, label = n,
                                info = "", kind = "member", icon = "object" }
        end
    end
end

-- The rows of the tree: the root types with their fields, then the other
-- types by their kinds, then the directives.  A row: { id, parent, label, info,
-- kind, icon, deprecated }; icon, the mark of the skin before it, nil for none; kind "group", "root", "type", "field", "arg",
-- "link", "input", "value", "member", "directive".
function M.rows(schema)
    local rows = {}
    for _, which in ipairs({ "query", "mutation", "subscription" }) do
        local name = schema.roots[which]
        local t = name ~= nil and schema.types[name] or nil
        if t ~= nil then
            local id = "r:" .. name
            rows[#rows + 1] = { id = id, parent = "", label = name, info = which, kind = "root",
                                icon = "root" }
            member_rows(rows, schema, t, id)
        end
    end
    -- the root types are at the top, not among the objects again
    local is_root = {}
    for _, name in pairs(schema.roots) do
        is_root[name] = true
    end
    for _, g in ipairs(GROUPS) do
        local gid = "g:" .. g.label
        local any = false
        for _, name in ipairs(schema.names) do
            local t = schema.types[name]
            if t.kind == g.kind and not is_root[name] then
                if not any then
                    rows[#rows + 1] = { id = gid, parent = "", label = g.label, info = "",
                                        kind = "group" }
                    any = true
                end
                local id = "t:" .. name
                rows[#rows + 1] = { id = id, parent = gid, label = name,
                                    info = g.kind == "SCALAR" and "" or g.kind:lower():gsub("_", " "),
                                    kind = "type", icon = g.icon }
                member_rows(rows, schema, t, id)
            end
        end
    end
    if #schema.directives > 0 then
        rows[#rows + 1] = { id = "g:Directives", parent = "", label = "Directives", info = "",
                            kind = "group" }
        for _, d in ipairs(schema.directives) do
            rows[#rows + 1] = { id = "d:" .. d.name, parent = "g:Directives", label = "@" .. d.name,
                                info = table.concat(list(d.locations), " | "), kind = "directive" }
        end
    end
    return rows
end

------------------------------------------------------------------------
-- SDL

local function description(out, text, indent)
    if type(text) ~= "string" or text == "" then
        return
    end
    if not text:find("\n", 1, true) and not text:find('"', 1, true) then
        out[#out + 1] = indent .. '"' .. text .. '"'
        return
    end
    out[#out + 1] = indent .. '"""'
    for line in (text .. "\n"):gmatch("(.-)\n") do
        out[#out + 1] = indent .. line:gsub('"""', '\\"""')
    end
    out[#out + 1] = indent .. '"""'
end

local function deprecated(item)
    if item.isDeprecated ~= true then
        return ""
    end
    local reason = str(item.deprecationReason)
    if reason == nil or reason == "No longer supported" then
        return " @deprecated"
    end
    return ' @deprecated(reason: "' .. reason:gsub('["\\]', "\\%0") .. '")'
end

local function input_value(a)
    local text = (str(a.name) or "?") .. ": " .. M.type_text(a.type)
    if str(a.defaultValue) ~= nil then
        text = text .. " = " .. a.defaultValue
    end
    return text
end

local KEYWORD = { OBJECT = "type", INTERFACE = "interface", UNION = "union", ENUM = "enum",
                  INPUT_OBJECT = "input", SCALAR = "scalar" }

-- The type name as SDL, with its descriptions; nil when the schema has none
function M.sdl(schema, name)
    local t = schema.types[name]
    if t == nil then
        return nil
    end
    local out = {}
    description(out, t.description, "")
    local head = (KEYWORD[t.kind] or "type") .. " " .. name
    local interfaces = {}
    for _, i in ipairs(list(t.interfaces)) do
        interfaces[#interfaces + 1] = M.named(i)
    end
    if #interfaces > 0 then
        head = head .. " implements " .. table.concat(interfaces, " & ")
    end
    if t.kind == "SCALAR" then
        if str(t.specifiedByURL) ~= nil then
            head = head .. ' @specifiedBy(url: "' .. t.specifiedByURL .. '")'
        end
        out[#out + 1] = head
        return table.concat(out, "\n") .. "\n"
    end
    if t.kind == "UNION" then
        local members = {}
        for _, p in ipairs(list(t.possibleTypes)) do
            members[#members + 1] = M.named(p)
        end
        out[#out + 1] = head .. " = " .. table.concat(members, " | ")
        return table.concat(out, "\n") .. "\n"
    end
    out[#out + 1] = head .. " {"
    for _, f in ipairs(list(t.fields)) do
        description(out, f.description, "  ")
        local args = {}
        for _, a in ipairs(list(f.args)) do
            args[#args + 1] = input_value(a)
        end
        out[#out + 1] = "  " .. (str(f.name) or "?")
            .. (#args > 0 and ("(" .. table.concat(args, ", ") .. ")") or "")
            .. ": " .. M.type_text(f.type) .. deprecated(f)
    end
    for _, f in ipairs(list(t.inputFields)) do
        description(out, f.description, "  ")
        out[#out + 1] = "  " .. input_value(f)
    end
    for _, v in ipairs(list(t.enumValues)) do
        description(out, v.description, "  ")
        out[#out + 1] = "  " .. (str(v.name) or "?") .. deprecated(v)
    end
    out[#out + 1] = "}"
    return table.concat(out, "\n") .. "\n"
end

-- The type of a row of the tree, for its SDL: the type itself, or the one
-- its field or its argument goes to; nil for a group
function M.type_of_row(schema, id)
    local kind, rest = (id or ""):match("^(%a):(.+)$")
    if kind == "t" or kind == "r" then
        return rest
    elseif kind == "f" or kind == "l" or kind == "a" then
        local owner, field, arg = rest:match("^([^.]+)%.([^.]+)%.?(.*)$")
        local t = owner and schema.types[owner]
        for _, f in ipairs(t and list(t.fields) or {}) do
            if f.name == field and kind ~= "a" then
                return M.named(f.type)
            end
            for _, a in ipairs(f.name == field and list(f.args) or {}) do
                if a.name == arg then
                    return M.named(a.type)
                end
            end
        end
    elseif kind == "i" or kind == "v" or kind == "p" then
        return rest:match("^([^.]+)%.")
    end
    return nil
end

-- What Enter on a row of a field puts into a query: its name, with its
-- arguments named, and braces for a type of fields; nil for another row
function M.insertion(schema, id)
    local owner, field = (id or ""):match("^f:([^.]+)%.(.+)$")
    local t = owner and schema.types[owner]
    for _, f in ipairs(t and list(t.fields) or {}) do
        if f.name == field then
            local args = {}
            for _, a in ipairs(list(f.args)) do
                if type(a.type) == "table" and a.type.kind == "NON_NULL" and str(a.defaultValue) == nil then
                    args[#args + 1] = a.name .. ": "
                end
            end
            local text = field .. (#args > 0 and ("(" .. table.concat(args, ", ") .. ")") or "")
            local target = schema.types[M.named(f.type) or ""]
            if target ~= nil and (target.kind == "OBJECT" or target.kind == "INTERFACE"
                    or target.kind == "UNION") then
                text = text .. " {  }"
            end
            return text
        end
    end
    return nil
end

return M
