-- The requests of a .graphql file of the REST client:
--
--   # @endpoint {{base}}/graphql
--   # @header Authorization: Bearer {{token}}
--
--   query Orders($first: Int) { orders(first: $first) { ...OrderFields } }
--   # @pre {%
--   # req.url = req.url .. "?x=1"
--   # %}
--
--   fragment OrderFields on Order { id }
--
-- The lines "# @name ..." before the first definition are the head of the
-- file: @endpoint URL, @header Name: value, @env NAME, @timeout N,
-- @no-redirect, @no-cookie-jar, @subscriptions URL (where the subscriptions
-- go, else to @endpoint).  The blocks "# @pre {%" and "# @post {%" up to
-- "# %}" right after an operation are its scripts; every line of a block is a
-- comment, so that the file is GraphQL for the server and the language server,
-- and a line of it is the text after "#" and one blank.  The variables are in
-- a file of their own, <file>.var, below.
--
-- The text is read by tokens, as GraphQL has them (October 2021, Lexical
-- Tokens): a definition starts at the depth 0 of the brackets with query,
-- mutation, subscription, fragment or "{", and ends at the "}" that brings
-- the depth back to 0, so a value in braces among the variables is inside
-- it.  Places are bytes of the text, from 1; lines and columns are from 1,
-- the columns in bytes.

local M = {}

local EXECUTABLE = { query = true, mutation = true, subscription = true, fragment = true }
local SCHEMA = {
    schema = true, scalar = true, type = true, interface = true, union = true, enum = true,
    input = true, directive = true, extend = true,
}
local OPEN = { ["{"] = "}", ["("] = ")", ["["] = "]" }
local CLOSE = { ["}"] = true, [")"] = true, ["]"] = true }

local function fail(line, message)
    return nil, { line = line, message = message }
end

------------------------------------------------------------------------
-- Tokens

-- The tokens of text: { kind, text, s, e, line, col }, kind being "name",
-- "punct", "string", "number"; the comments and the blanks left out.  base:
-- { line, col } where the text starts, for a part of a file; nil and
-- { line, message } when a string is not closed or a character is unknown.
function M.tokens(text, base)
    local tokens = {}
    local pos, len = 1, #text
    local line = base ~= nil and base.line or 1
    local line_start = 1 - ((base ~= nil and base.col or 1) - 1)

    if text:sub(1, 3) == "\239\187\191" then
        pos = 4
    end
    local function add(kind, s, e)
        tokens[#tokens + 1] = { kind = kind, text = text:sub(s, e), s = s, e = e, line = line,
                                col = s - line_start + 1 }
    end
    -- the lines the bytes from s to e go over
    local function count_lines(s, e)
        local p = s
        while true do
            local nl = text:find("\n", p, true)
            if nl == nil or nl > e then
                break
            end
            line = line + 1
            line_start = nl + 1
            p = nl + 1
        end
    end

    while pos <= len do
        local c = text:sub(pos, pos)
        if c == "\n" then
            line = line + 1
            line_start = pos + 1
            pos = pos + 1
        elseif c == " " or c == "\t" or c == "\r" or c == "," then
            pos = pos + 1
        elseif c == "#" then
            local nl = text:find("\n", pos, true)
            pos = nl or (len + 1)
        elseif text:sub(pos, pos + 2) == '"""' then
            local p = pos + 3
            local stop
            while true do
                local q = text:find('"""', p, true)
                if q == nil then
                    return fail(line, "a block string is not closed")
                end
                if text:sub(q - 1, q - 1) == "\\" then
                    p = q + 3
                else
                    stop = q + 2
                    break
                end
            end
            local first_line, first_col = line, pos - line_start + 1
            add("string", pos, stop)
            tokens[#tokens].line, tokens[#tokens].col = first_line, first_col
            count_lines(pos, stop)
            pos = stop + 1
        elseif c == '"' then
            local p = pos + 1
            while true do
                local d = text:sub(p, p)
                if d == "" or d == "\n" then
                    return fail(line, "a string is not closed on its line")
                elseif d == "\\" then
                    p = p + 2
                elseif d == '"' then
                    break
                else
                    p = p + 1
                end
            end
            add("string", pos, p)
            pos = p + 1
        elseif text:sub(pos, pos + 2) == "..." then
            add("punct", pos, pos + 2)
            pos = pos + 3
        elseif c:match("[!%$&%(%):=@%[%]{|}]") then
            add("punct", pos, pos)
            pos = pos + 1
        elseif c:match("[%a_]") then
            local e = text:find("[^%w_]", pos) or (len + 1)
            add("name", pos, e - 1)
            pos = e
        elseif c:match("[%-%d]") then
            local s, e = text:find("^%-?%d+%.?%d*[eE]?[%+%-]?%d*", pos)
            if s == nil then
                return fail(line, "a number is a digit after the sign")
            end
            add("number", pos, e)
            pos = e + 1
        else
            return fail(line, string.format("the character %q is not of GraphQL", c))
        end
    end
    return tokens
end

------------------------------------------------------------------------
-- The head and the blocks, by lines

-- The lines of text: { text, s, e }, s and e the bytes of the line without
-- its end, CR LF or LF.
local function lines_of(text)
    local lines = {}
    local pos, len = 1, #text
    while pos <= len do
        local nl = text:find("\n", pos, true)
        local e = (nl or (len + 1)) - 1
        local s = pos
        local next_pos = e + 2
        if text:sub(e, e) == "\r" then
            e = e - 1
        end
        lines[#lines + 1] = { text = text:sub(s, e), s = s, e = e }
        pos = next_pos
    end
    return lines
end

M.lines = lines_of

-- The blocks of the lines: { name, line, last, text, s, e } in their order,
-- s and e the bytes from the start of "# @name {%" to the end of "# %}";
-- nil and { line, message } when one is not closed or a line of it is not a
-- comment.
local function blocks_of(lines)
    local blocks = {}
    local open = nil
    for i, l in ipairs(lines) do
        if open == nil then
            local name = l.text:match("^%s*#%s*@(%a+)%s*{%%%s*$")
            if name ~= nil then
                open = { name = name, line = i, s = l.s, body = {} }
            end
        elseif l.text:match("^%s*#%s*%%}%s*$") then
            open.last, open.e = i, l.e
            open.text = table.concat(open.body, "\n")
            open.body = nil
            blocks[#blocks + 1] = open
            open = nil
        elseif l.text:match("^%s*#") then
            open.body[#open.body + 1] = l.text:match("^%s*# ?(.*)$")
        else
            return fail(i, string.format("a line of the block @%s is a comment: # %s",
                open.name, l.text:match("^%s*(.-)%s*$")))
        end
    end
    if open ~= nil then
        return fail(open.line, "the block @" .. open.name .. " has no end, # %}")
    end
    return blocks
end

-- The head: the lines "# @name ..." before the first definition.
local function head_of(lines, first_line)
    local head = { headers = {}, directives = {} }
    for i = 1, math.min(first_line - 1, #lines) do
        local name, arg = lines[i].text:match("^%s*#%s*@([%a][%w%-]*)%s*(.-)%s*$")
        if name == "endpoint" then
            head.endpoint, head.endpoint_line = arg, i
        elseif name == "header" then
            local hname, value = arg:match("^([^:%s]+)%s*:%s*(.-)%s*$")
            if hname == nil then
                return fail(i, "a header is # @header Name: value")
            end
            head.headers[#head.headers + 1] = { name = hname, value = value, line = i }
        elseif name == "env" then
            head.env = arg
        elseif name ~= nil and not arg:match("{%%$") then
            head.directives[name] = arg
        end
    end
    return head
end

------------------------------------------------------------------------
-- The definitions

local function new_def(tok, kind)
    return { kind = kind, s = tok.s, line = tok.line, col = tok.col, spreads = {} }
end

-- The definitions of tokens: { kind, name, type, s, e, line, col, last,
-- spreads }; kind "query", "mutation", "subscription", "fragment", or
-- "schema" for one of the schema language, kept to be told.
local function defs_of(tokens)
    local defs = {}
    local i, n = 1, #tokens
    while i <= n do
        local t = tokens[i]
        local def
        if t.kind == "punct" and t.text == "{" then
            def = new_def(t, "query")
            def.anonymous = true
        elseif t.kind == "name" and EXECUTABLE[t.text] then
            def = new_def(t, t.text)
            local nx = tokens[i + 1]
            if nx ~= nil and nx.kind == "name" then
                def.name = nx.text
                if t.text == "fragment" then
                    local on, ty = tokens[i + 2], tokens[i + 3]
                    if on == nil or on.text ~= "on" or ty == nil or ty.kind ~= "name" then
                        return fail(t.line, "a fragment is fragment Name on Type { ... }")
                    end
                    def.type = ty.text
                end
            elseif t.text == "fragment" then
                return fail(t.line, "a fragment has a name")
            else
                def.anonymous = true
            end
        elseif t.kind == "name" and SCHEMA[t.text] then
            def = new_def(t, "schema")
        elseif t.kind == "string" then
            -- a description, of a definition of the schema language
            i = i + 1
            goto continue
        elseif t.kind == "punct" and CLOSE[t.text] then
            return fail(t.line, t.text .. " closes nothing")
        else
            return fail(t.line, string.format("a definition starts with query, mutation, "
                .. "subscription, fragment or {, not %s", t.text))
        end

        if def.kind == "schema" then
            -- up to the next definition at the depth 0, braces and all
            local depth = 0
            local k = i + 1
            while k <= n do
                local u = tokens[k]
                if u.kind == "punct" and OPEN[u.text] then
                    depth = depth + 1
                elseif u.kind == "punct" and CLOSE[u.text] then
                    depth = depth - 1
                elseif depth == 0 and (u.kind == "string" or (u.kind == "name"
                        and (EXECUTABLE[u.text] or SCHEMA[u.text]))
                        and tokens[k - 1].text ~= "=" and tokens[k - 1].text ~= "|"
                        and tokens[k - 1].text ~= "extend") then
                    break
                end
                k = k + 1
            end
            def.e, def.last = tokens[k - 1].e, tokens[k - 1].line
            defs[#defs + 1] = def
            i = k
            goto continue
        end

        do
            -- the brackets up to the } of the selection at the depth 0
            local stack = {}
            local k = i
            local closed = false
            while k <= n do
                local u = tokens[k]
                if u.kind == "punct" and OPEN[u.text] then
                    stack[#stack + 1] = u
                elseif u.kind == "punct" and CLOSE[u.text] then
                    local top = stack[#stack]
                    if top == nil or OPEN[top.text] ~= u.text then
                        return fail(u.line, string.format("%s closes %s", u.text,
                            top ~= nil and (top.text .. " of line " .. top.line) or "nothing"))
                    end
                    stack[#stack] = nil
                    if #stack == 0 and u.text == "}" then
                        def.e, def.last = u.e, u.line
                        closed = true
                        break
                    end
                elseif u.kind == "punct" and u.text == "..." then
                    local nx = tokens[k + 1]
                    if nx ~= nil and nx.kind == "name" and nx.text ~= "on" then
                        def.spreads[#def.spreads + 1] = nx.text
                    end
                end
                k = k + 1
            end
            if not closed then
                return fail(def.line, "the definition is not closed: } is missing")
            end
            defs[#defs + 1] = def
            i = k + 1
        end
        ::continue::
    end
    return defs
end

-- The text read: { head, defs, blocks, lines }, each operation with its
-- variables, pre and post of its blocks; nil and { line, message } when it
-- does not read.  base: { line, col } of the start of text, for a part of a
-- file (a selection); a part has no head.
function M.parse(text, base)
    local tokens, terr = M.tokens(text, base)
    if tokens == nil then
        return nil, terr
    end
    local defs, derr = defs_of(tokens)
    if defs == nil then
        return nil, derr
    end
    local lines = lines_of(text)
    local blocks, berr = blocks_of(lines)
    if blocks == nil then
        if base ~= nil then
            berr.line = berr.line + base.line - 1
        end
        return nil, berr
    end
    local first_line = defs[1] ~= nil and (defs[1].line - (base ~= nil and base.line - 1 or 0))
        or (#lines + 1)
    local head
    if base == nil then
        local herr
        head, herr = head_of(lines, first_line)
        if head == nil then
            return nil, herr
        end
    else
        head = { headers = {}, directives = {} }
    end

    -- a block goes to the operation it follows: between them only empty
    -- lines and the blocks before it
    local shift = base ~= nil and base.line - 1 or 0
    for _, b in ipairs(blocks) do
        b.line, b.last = b.line + shift, b.last + shift
        local owner = nil
        for _, d in ipairs(defs) do
            if d.last < b.line then
                owner = d
            end
        end
        local ok = owner ~= nil and owner.kind ~= "fragment" and owner.kind ~= "schema"
        if ok then
            for l = owner.last + 1, b.line - 1 do
                local t = lines[l - shift]
                local inside = false
                for _, other in ipairs(blocks) do
                    if other ~= b and l >= other.line and l <= other.last then
                        inside = true
                    end
                end
                if not inside and not t.text:match("^%s*$") then
                    ok = false
                end
            end
            -- the line of the end of the operation holds nothing after it
            if ok and owner.e < #text then
                local rest = text:sub(owner.e + 1, (text:find("\n", owner.e + 1, true) or (#text + 1)) - 1)
                if rest:match("%S") then
                    ok = false
                end
            end
        end
        if not ok then
            return fail(b.line, "the block @" .. b.name .. " is right after an operation, "
                .. "empty lines between them at most")
        end
        if b.name ~= "pre" and b.name ~= "post" then
            return fail(b.line, "a block is @pre or @post, not @" .. b.name)
        end
        if owner[b.name] ~= nil then
            return fail(b.line, "the operation has a block @" .. b.name .. " already")
        end
        owner[b.name] = b.text
        owner.blocks = owner.blocks or {}
        owner.blocks[#owner.blocks + 1] = b
        owner.tail = b.e
        owner.tail_line = b.last
    end
    return { head = head, defs = defs, blocks = blocks, lines = lines, text = text }
end

------------------------------------------------------------------------
-- Where the cursor is

-- The operations and the fragments of a file read
local function operations(parsed)
    local out = {}
    for _, d in ipairs(parsed.defs) do
        if d.kind ~= "fragment" and d.kind ~= "schema" then
            out[#out + 1] = d
        end
    end
    return out
end

M.operations = operations

-- The operation to send for the byte offset of the cursor: in it or in its
-- blocks; in the head or between definitions, the only operation of the
-- file.  nil and a message when there is none to send.
function M.at(parsed, offset)
    for _, d in ipairs(parsed.defs) do
        if offset >= d.s and offset <= (d.tail or d.e) then
            if d.kind == "fragment" then
                return nil, "Not an operation: put the cursor on a query, mutation or subscription"
            elseif d.kind == "schema" then
                return nil, "Not an operation: the schema language is not sent"
            end
            return d
        end
    end
    local ops = operations(parsed)
    if #ops == 1 then
        return ops[1]
    end
    if #ops == 0 then
        return nil, "No operation in the file"
    end
    return nil, "No operation under the cursor"
end

-- The operation of a selection read by itself: nil and a message unless
-- there is one.
function M.selected(parsed)
    local ops = operations(parsed)
    if #ops == 0 then
        return nil, "No operation in the selection"
    elseif #ops > 1 then
        return nil, "Select one operation"
    end
    return ops[1]
end

------------------------------------------------------------------------
-- What goes

-- The checks of the definitions of the files that go together, before
-- anything is sent.  files: list of { path, parsed }, the first the one of
-- the operation: the names of its operations are checked, of the others
-- only the fragments.  Returns the fragments by name, { def, file }; nil and
-- a message of the first fault.
function M.fragments(files)
    local seen = {}
    for index, f in ipairs(files) do
        local named, anonymous, ops = {}, 0, 0
        for _, d in ipairs(f.parsed.defs) do
            if d.kind == "fragment" then
                local other = seen[d.name]
                if other ~= nil then
                    return nil, string.format("The fragment %s is twice: %s:%d and %s:%d", d.name,
                        other.file.path or "?", other.def.line, f.path or "?", d.line)
                end
                seen[d.name] = { def = d, file = f }
            elseif d.kind ~= "schema" and index == 1 then
                ops = ops + 1
                if d.anonymous then
                    anonymous = anonymous + 1
                elseif named[d.name] ~= nil then
                    return nil, string.format("The operation %s is twice: lines %d and %d", d.name,
                        named[d.name], d.line)
                else
                    named[d.name] = d.line
                end
            end
        end
        if anonymous > 0 and ops > 1 then
            return nil, string.format("%s: an operation without a name is alone in its file",
                f.path or "the text")
        end
    end
    return seen
end

-- The fragments op needs, by its spreads and theirs, in the order they are
-- first named; nil and a message for one missing or a cycle.
function M.closure(op, fragments)
    local order, state = {}, {}
    local function visit(name, path)
        if state[name] == "done" then
            return true
        end
        if state[name] == "open" then
            return nil, "The fragments go round: " .. table.concat(path, " -> ") .. " -> " .. name
        end
        local f = fragments[name]
        if f == nil then
            return nil, "No fragment " .. name .. (#path > 0 and (" (of " .. path[#path] .. ")") or "")
        end
        state[name] = "open"
        path[#path + 1] = name
        for _, s in ipairs(f.def.spreads) do
            local ok, err = visit(s, path)
            if not ok then
                return nil, err
            end
        end
        path[#path] = nil
        state[name] = "done"
        order[#order + 1] = f
        return true
    end
    for _, s in ipairs(op.spreads) do
        local ok, err = visit(s, { op.name or "the operation" })
        if not ok then
            return nil, err
        end
    end
    return order
end

local ESCAPED = { ['"'] = '\\"', ["\\"] = "\\\\", ["\n"] = "\\n", ["\r"] = "\\r",
                  ["\t"] = "\\t", ["\b"] = "\\b", ["\f"] = "\\f" }

local function json_string(s)
    return '"' .. s:gsub('[%c"\\]', function(c)
        return ESCAPED[c] or string.format("\\u%04x", c:byte())
    end) .. '"'
end

M.json_string = json_string

-- The query that goes: the operation, then the fragments it needs, each a
-- piece of the text of its file.  op_text: the text op was read from, path
-- its file; frags of closure().  Returns { query, pieces }, a piece being {
-- path, line, col, from, to }: lines from..to of the query are those of the
-- file from line, the first at col.
function M.query(op, op_text, path, frags)
    local parts, pieces = {}, {}
    local at = 1
    local function put(text, def, file_path)
        local piece = text:sub(def.s, def.e)
        local count = select(2, piece:gsub("\n", "")) + 1
        parts[#parts + 1] = piece
        pieces[#pieces + 1] = { path = file_path, line = def.line, col = def.col, from = at,
                                to = at + count - 1, text = piece }
        at = at + count
    end
    put(op_text, op, path)
    for _, f in ipairs(frags) do
        put(f.file.parsed.text, f.def, f.file.path)
    end
    return { query = table.concat(parts, "\n"), pieces = pieces }
end

-- The place in the files of a location of an error of the response, its
-- line and column of the query that went: { path, line, column, piece };
-- nil when it is not in the query.  The column of the response counts
-- characters; the one given back, bytes of the line, from 1.
function M.locate(sent, line, column)
    for _, p in ipairs(sent.pieces) do
        if line >= p.from and line <= p.to then
            local k = line - p.from + 1
            local text = lines_of(p.text)[k]
            local bytes = 1
            if text ~= nil then
                local chars = 0
                local pos = 1
                while pos <= #text.text and chars < column - 1 do
                    local b = text.text:byte(pos)
                    pos = pos + ((b >= 0xF0 and 4) or (b >= 0xE0 and 3) or (b >= 0xC0 and 2) or 1)
                    chars = chars + 1
                end
                bytes = pos
            end
            return { path = p.path, line = p.line + k - 1,
                     column = k == 1 and (bytes + p.col - 1) or bytes, piece = p }
        end
    end
    return nil
end

-- The request of the REST client for an operation, as httpfile reads one:
-- POST to the endpoint of the head, its headers and directives, the JSON of
-- GraphQL as the body.  That of a subscription is live: gqllive makes a
-- socket of it, and says the body there.  Returns the file and the request for
-- httpfile.resolve; nil and a message when the head has no endpoint.
function M.request(head, op, sent)
    if head.endpoint == nil or head.endpoint == "" then
        return nil, "No endpoint: # @endpoint URL in the head of the file"
    end
    local headers = {}
    local typed = false
    for _, h in ipairs(head.headers) do
        headers[#headers + 1] = h
        if h.name:lower() == "content-type" then
            typed = true
        end
    end
    if not typed then
        headers[#headers + 1] = { name = "Content-Type", value = "application/json",
                                  line = head.endpoint_line }
    end
    local body = '{"query": ' .. json_string(sent.query)
    if op.name ~= nil then
        body = body .. ', "operationName": ' .. json_string(op.name)
    end
    local vars = (op.variables or ""):match("^%s*(.-)%s*$")
    if vars ~= "" then
        body = body .. ', "variables": ' .. vars
    end
    body = body .. "}"
    local live = op.kind == "subscription"
    local sockets = head.directives.subscriptions
    local request = {
        name = op.name or "(anonymous)", first = op.line, last = op.last, line = op.line,
        method = live and "GET" or "POST", live = live,
        url = live and sockets ~= nil and sockets ~= "" and sockets or head.endpoint, headers = headers, directives = head.directives,
        checks = {}, body = body, body_line = op.line,
    }
    return { vars = {}, requests = { request } }, request
end

-- The errors of the body of a response of GraphQL, decoded by value_of (a
-- function giving the value of JSON, or nil): a list of { message, path,
-- locations = { { line, column } } }; nil when the body has none.
function M.errors(value)
    if type(value) ~= "table" or type(value.errors) ~= "table" then
        return nil
    end
    local out = {}
    for _, e in ipairs(value.errors) do
        local item = { message = type(e) == "table" and tostring(e.message or "?") or tostring(e),
                       locations = {} }
        if type(e) == "table" and type(e.path) == "table" then
            local parts = {}
            for _, p in ipairs(e.path) do
                parts[#parts + 1] = tostring(p)
            end
            item.path = table.concat(parts, ".")
        end
        if type(e) == "table" and type(e.locations) == "table" then
            for _, l in ipairs(e.locations) do
                if type(l) == "table" and tonumber(l.line) ~= nil then
                    item.locations[#item.locations + 1] =
                        { line = math.tointeger(tonumber(l.line)) or 1,
                          column = math.tointeger(tonumber(l.column or 1)) or 1 }
                end
            end
        end
        out[#out + 1] = item
    end
    return out
end

------------------------------------------------------------------------
-- The file of variables beside a file of queries, <file>.var
--
--   {
--     "Country": { "code": "CZ" },
--     "Orders": {
--       "first": 5
--     }
--   }
--
-- The variables of each operation by its name, "" for one without a name;
-- the value of each as it was written, byte for byte.

-- The place after the JSON value at pos of text, blanks before it skipped;
-- nil when there is none.  Strict: no comments, no comma before a bracket
local function json_after(text, pos, depth)
    pos = text:find("[^ \t\r\n]", pos)
    if pos == nil or depth > 200 then
        return nil
    end
    local c = text:sub(pos, pos)
    if c == '"' then
        local i = pos + 1
        while true do
            i = text:find('[%c"\\]', i)
            local e = i ~= nil and text:sub(i, i) or nil
            if e == '"' then
                return i + 1
            elseif e ~= "\\" then
                return nil
            elseif text:find('^["\\/bfnrt]', i + 1) then
                i = i + 2
            elseif text:find("^u%x%x%x%x", i + 1) then
                i = i + 6
            else
                return nil
            end
        end
    elseif c == "{" or c == "[" then
        local close = c == "{" and "}" or "]"
        local i = text:find("[^ \t\r\n]", pos + 1)
        if i ~= nil and text:sub(i, i) == close then
            return i + 1
        end
        while i ~= nil do
            if c == "{" then
                i = text:sub(i, i) == '"' and json_after(text, i, depth + 1) or nil
                i = i ~= nil and text:match("^[ \t\r\n]*:()", i) or nil
            end
            i = i ~= nil and json_after(text, i, depth + 1) or nil
            i = i ~= nil and text:find("[^ \t\r\n]", i) or nil
            local e = i ~= nil and text:sub(i, i) or nil
            if e == close then
                return i + 1
            elseif e ~= "," then
                return nil
            end
            i = text:find("[^ \t\r\n]", i + 1)
        end
        return nil
    end
    local word = text:match("^%-?[%w.+-]+", pos)
    if word == nil then
        return nil
    end
    local int, rest = word:match("^%-?(%d+)(.*)$")
    local number = int ~= nil and (int == "0" or int:sub(1, 1) ~= "0")
        and (rest:gsub("^%.%d+", ""):gsub("^[eE][+-]?%d+$", "")) == ""
    if number or word == "true" or word == "false" or word == "null" then
        return pos + #word
    end
    return nil
end

-- Whether text is one JSON object, what a file of variables keeps
function M.is_json_object(text)
    local stop = text:find("^%s*{") and json_after(text, 1, 0) or nil
    return stop ~= nil and text:find("%S", stop) == nil
end

-- The end of the JSON value that starts at pos of text: the byte after it;
-- nil when it does not end
local function value_end(text, pos)
    local depth, i, n = 0, pos, #text
    while i <= n do
        local c = text:sub(i, i)
        if c == '"' then
            i = i + 1
            while i <= n and text:sub(i, i) ~= '"' do
                if text:sub(i, i) == "\\" then
                    i = i + 1
                end
                i = i + 1
            end
            if i > n then
                return nil
            end
        elseif c == "{" or c == "[" then
            depth = depth + 1
        elseif c == "}" or c == "]" then
            if depth == 0 then
                return i
            end
            depth = depth - 1
            if depth == 0 then
                return i + 1
            end
        elseif c == "," and depth == 0 then
            return i
        end
        i = i + 1
    end
    return depth == 0 and i or nil
end

-- The entries of the text of a file of variables: { names = { name... },
-- values = { name = text } } in their order; nil and a message when it is
-- no object of them
function M.var_parse(text)
    local out = { names = {}, values = {} }
    local i = text:find("%S")
    if i == nil then
        return out
    end
    if text:sub(i, i) ~= "{" then
        return nil, "the file of variables is no JSON object"
    end
    i = i + 1
    while true do
        i = text:find("%S", i)
        if i == nil then
            return nil, "the file of variables does not end"
        end
        local c = text:sub(i, i)
        if c == "}" then
            return out
        elseif c == "," then
            i = i + 1
        elseif c == '"' then
            local close = i + 1
            while close <= #text and text:sub(close, close) ~= '"' do
                if text:sub(close, close) == "\\" then
                    close = close + 1
                end
                close = close + 1
            end
            local name = text:sub(i + 1, close - 1):gsub("\\(.)", "%1")
            local colon = text:find("%S", close + 1)
            if colon == nil or text:sub(colon, colon) ~= ":" then
                return nil, "a name of the file of variables has no colon: " .. name
            end
            local start = text:find("%S", colon + 1)
            local stop = start ~= nil and value_end(text, start) or nil
            if stop == nil then
                return nil, "the variables of " .. name .. " do not end"
            end
            local value = text:sub(start, stop - 1):gsub("%s+$", "")
            -- the step var_format puts before the lines of a value after its first, taken off
            local all = true
            for line in value:gmatch("\n([^\n]*)") do
                if line ~= "" and line:sub(1, 2) ~= "  " then
                    all = false
                end
            end
            if all then
                value = value:gsub("\n  ", "\n")
            end
            if out.values[name] == nil then
                out.names[#out.names + 1] = name
            end
            out.values[name] = value
            i = stop
        else
            return nil, "the file of variables is no object of names"
        end
    end
end

-- The text of a file of variables: the names first in the order of order
-- (the operations of the file of queries), then the others as they were
function M.var_format(entries, order)
    local seen, names = {}, {}
    for _, n in ipairs(order or {}) do
        if entries.values[n] ~= nil and not seen[n] then
            seen[n] = true
            names[#names + 1] = n
        end
    end
    for _, n in ipairs(entries.names) do
        if not seen[n] and entries.values[n] ~= nil then
            seen[n] = true
            names[#names + 1] = n
        end
    end
    if #names == 0 then
        return "{}\n"
    end
    local parts = {}
    for _, n in ipairs(names) do
        -- the lines of a value of more than one, a step in
        local value = entries.values[n]:gsub("\n", "\n  ")
        parts[#parts + 1] = "  " .. json_string(n) .. ": " .. value
    end
    return "{\n" .. table.concat(parts, ",\n") .. "\n}\n"
end

-- The entries with the variables of name set to value, or taken away
-- (nil or blanks)
function M.var_set(entries, name, value)
    if value ~= nil and value:match("%S") then
        value = value:gsub("%s+$", "")
        if entries.values[name] == nil then
            entries.names[#entries.names + 1] = name
        end
        entries.values[name] = value
    else
        entries.values[name] = nil
    end
    return entries
end

------------------------------------------------------------------------
-- Writing back

-- The text without op and its blocks, with the empty line after them
function M.remove(text, op)
    local s = op.s
    -- from the start of its line, when nothing is before it there
    local bol = s
    while bol > 1 and text:sub(bol - 1, bol - 1) ~= "\n" do
        bol = bol - 1
    end
    if not text:sub(bol, s - 1):match("%S") then
        s = bol
    end
    local e = op.tail or op.e
    local eol = text:find("\n", e + 1, true)
    if eol ~= nil and not text:sub(e + 1, eol):match("%S") then
        e = eol
        -- and one empty line after it
        local next_eol = text:find("\n", e + 1, true)
        if next_eol ~= nil and not text:sub(e + 1, next_eol):match("%S") then
            e = next_eol
        end
    end
    return text:sub(1, s - 1) .. text:sub(e + 1)
end

return M
