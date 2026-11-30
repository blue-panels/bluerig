-- The requests of a .http file, the way the REST clients of JetBrains and
-- VS Code write them, a part of it:
--
--   @base_url = https://api.example.com
--
--   ### List users
--   GET {{base_url}}/users HTTP/1.1
--   Accept: application/json
--
--   ### Create user
--   POST {{base_url}}/users
--   Content-Type: application/json
--
--   {"name": "Alex"}
--
-- A line "###" or "### name" starts a request, even inside a body.  Before
-- the request line come the variables "@name = value" and the comments,
-- lines that start with # or //; the headers follow it up to an empty line,
-- and the rest up to the next "###" is the body, its bytes as they are, the
-- empty lines at its end left out.  The file is never changed.

local M = {}

local function fail(line, message)
    return nil, { line = line, message = message }
end

-- The lines of text, each with its end as the file has it.
local function split_lines(text)
    local lines = {}
    local pos = 1
    local len = #text

    while pos <= len do
        local nl = text:find("\n", pos, true)
        local raw = text:sub(pos, nl or len)
        lines[#lines + 1] = raw
        pos = (nl or len) + 1
    end
    return lines
end

local function strip_end(raw)
    return (raw:gsub("\r?\n$", ""))
end

local function is_blank(s)
    return s:match("^%s*$") ~= nil
end

local function is_comment(s)
    return s:match("^%s*#") ~= nil or s:match("^%s*//") ~= nil
end

local function is_separator(s)
    return s == "###" or s:match("^###%s") ~= nil
end

-- The request of the lines from first to last; nil when it has none.
local function parse_block(lines, first, last, name, vars)
    local i = first
    local request

    -- the variables and the comments, up to the request line
    while i <= last do
        local line = strip_end(lines[i])
        if is_blank(line) or is_comment(line) then
            i = i + 1
        elseif line:sub(1, 1) == "@" then
            local var, value = line:match("^@([%a_][%w_]*)%s*=%s*(.-)%s*$")
            if var == nil then
                return fail(i, "a variable is @name = value")
            end
            if vars[var] ~= nil then
                return fail(i, "the variable " .. var .. " is declared twice")
            end
            vars[var] = { value = value, line = i }
            i = i + 1
        else
            break
        end
    end
    if i > last then
        return nil
    end

    local line = strip_end(lines[i])
    local method, url, version = line:match("^(%S+)%s+(%S+)%s*(.-)%s*$")
    if method == nil then
        return fail(i, "a request starts with a line METHOD URL")
    end
    if version ~= "" and not version:match("^HTTP/[%d.]+$") then
        return fail(i, "after the URL only a version, HTTP/1.1 for one")
    end
    request = {
        name = name, first = first, last = last, line = i,
        method = method, url = url, version = version ~= "" and version:sub(6) or nil,
        headers = {},
    }

    -- the headers, up to an empty line
    i = i + 1
    while i <= last do
        line = strip_end(lines[i])
        if is_blank(line) then
            i = i + 1
            break
        end
        if not is_comment(line) then
            local hname, value = line:match("^([^:%s]+)%s*:%s*(.-)%s*$")
            if hname == nil then
                return fail(i, "a header is Name: value")
            end
            request.headers[#request.headers + 1] = { name = hname, value = value, line = i }
        end
        i = i + 1
    end

    -- the body, as it is, without the empty lines at its end
    local stop = last
    while stop >= i and is_blank(lines[stop]) do
        stop = stop - 1
    end
    if stop >= i then
        local body = table.concat(lines, "", i, stop)
        request.body = body:gsub("\r?\n$", "")
        request.body_line = i
    end
    return request
end

-- The file read: { vars = { name = { value, line } }, requests = { ... } },
-- a request being { name, first, last, line, method, url, version, headers,
-- body, body_line }, the lines from 1; nil and { line, message } when it
-- does not read.
function M.parse(text)
    if text:sub(1, 3) == "\239\187\191" then
        text = text:sub(4)
    end
    local lines = split_lines(text)
    local vars = {}
    local requests = {}
    local first, name = 1, nil

    local function close_block(last)
        if last < first then
            return true
        end
        local request, err = parse_block(lines, first, last, name, vars)
        if err ~= nil then
            return nil, err
        end
        if request ~= nil then
            requests[#requests + 1] = request
        end
        return true
    end

    for i = 1, #lines do
        local line = strip_end(lines[i])
        if is_separator(line) then
            local ok, err = close_block(i - 1)
            if not ok then
                return nil, err
            end
            first = i + 1
            name = line:match("^###%s+(.-)%s*$")
            if name == "" then
                name = nil
            end
        end
    end
    local ok, err = close_block(#lines)
    if not ok then
        return nil, err
    end
    return { vars = vars, requests = requests }
end

-- The request at the line of the cursor; nil and a message when none is.
function M.at(file, line)
    for _, request in ipairs(file.requests) do
        -- the separator line belongs to the request it starts
        if line >= request.first - 1 and line <= request.last then
            return request
        end
    end
    return nil, "no request at this line"
end

-- text with {{name}} put in from values, once: what a value holds is not
-- looked into again.  nil and the message when a name has no value.
function M.expand(text, values)
    local missing
    local out = text:gsub("{{%s*([%w_:%.%-]+)%s*}}", function(name)
        if missing ~= nil then
            return nil
        end
        if name:find(":", 1, true) ~= nil then
            missing = "{{" .. name .. "}}: secrets are not read yet"
            return nil
        end
        local value = values[name]
        if value == nil then
            missing = "no value for {{" .. name .. "}}"
            return nil
        end
        return value
    end)
    if missing ~= nil then
        return nil, missing
    end
    return out
end

-- The request ready for the service: the variables of the file put in.  nil
-- and { line, message } when one is missing.
function M.resolve(file, request)
    local values = {}
    for var, v in pairs(file.vars) do
        values[var] = v.value
    end

    local url, err = M.expand(request.url, values)
    if url == nil then
        return fail(request.line, err)
    end
    local out = { method = request.method, url = url, headers = {} }
    if request.version ~= nil then
        out.http_version = request.version
    end
    for _, h in ipairs(request.headers) do
        local value
        value, err = M.expand(h.value, values)
        if value == nil then
            return fail(h.line, err)
        end
        out.headers[#out.headers + 1] = { name = h.name, value = value }
    end
    if request.body ~= nil then
        out.body, err = M.expand(request.body, values)
        if out.body == nil then
            return fail(request.body_line, err)
        end
    end
    return out
end

return M
