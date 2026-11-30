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
--
-- A line "< path" of the body is the content of that file there, as the
-- REST clients have it: a body of a file, a part of multipart/form-data.
-- The lines "?? ..." and ">> name = ..." at the end of a request are its
-- checks and the values it gives the requests after it.  A comment
-- "# @no-cookie-jar", "# @no-redirect" or "# @name NAME" before the request
-- line is a directive.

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
    local directives = {}

    -- the variables and the comments, up to the request line
    while i <= last do
        local line = strip_end(lines[i])
        local directive, arg = line:match("^%s*[#/]+%s*@([%a][%w%-]*)%s*(.-)%s*$")
        if directive ~= nil then
            directives[directive] = arg
            if directive == "name" and arg ~= "" then
                name = arg
            end
            i = i + 1
        elseif is_blank(line) or is_comment(line) then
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
        headers = {}, directives = directives, checks = {},
    }

    -- the headers, up to an empty line
    i = i + 1
    while i <= last do
        line = strip_end(lines[i])
        -- the checks right after the headers: no body, no empty line before them
        if line:match("^%?%?%s") or line:match("^>>%s") then
            break
        end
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

    -- the checks and the values given on, at the end, empty lines among them
    local stop = last
    local tail = {}
    while stop >= i do
        local text = strip_end(lines[stop])
        if is_blank(text) then
            stop = stop - 1
        elseif text:match("^%?%?%s") or text:match("^>>%s") then
            table.insert(tail, 1, { line = stop, text = text })
            stop = stop - 1
        else
            break
        end
    end
    for _, t in ipairs(tail) do
        if t.text:sub(1, 2) == "??" then
            request.checks[#request.checks + 1] =
                { kind = "check", line = t.line, text = t.text:sub(3):match("^%s*(.-)%s*$") }
        else
            local var, what = t.text:match("^>>%s*([%a_][%w_]*)%s*=%s*(.-)%s*$")
            if var == nil then
                return fail(t.line, "a value given on is >> name = what")
            end
            request.checks[#request.checks + 1] = { kind = "give", line = t.line, name = var, text = what }
        end
    end

    -- the body, as it is, without the empty lines at its end; "< path" lines are files
    if stop >= i then
        local body = table.concat(lines, "", i, stop)
        request.body = body:gsub("\r?\n$", "")
        request.body_line = i
        local parts, text = {}, {}
        for k = i, stop do
            local path = strip_end(lines[k]):match("^<%s+(.-)%s*$")
            if path ~= nil and path ~= "" then
                if #text > 0 then
                    parts[#parts + 1] = { text = table.concat(text) }
                    text = {}
                end
                parts[#parts + 1] = { file = path, line = k }
                -- the end of the line follows the content of the file
                local ending = lines[k]:match("\r?\n$")
                if ending ~= nil and k < stop then
                    text[#text + 1] = ending
                end
            else
                text[#text + 1] = k < stop and lines[k] or (lines[k]:gsub("\r?\n$", ""))
            end
        end
        if #text > 0 then
            parts[#parts + 1] = { text = table.concat(text) }
        end
        for _, part in ipairs(parts) do
            if part.file ~= nil then
                request.parts = parts
                break
            end
        end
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
    -- the empty line after the last end of a line belongs to the last request
    local last = file.requests[#file.requests]
    if last ~= nil and line > last.last then
        return last
    end
    return nil, "no request at this line"
end

local B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"

-- The bytes of s in base64.
function M.base64(s)
    local out = {}
    for i = 1, #s, 3 do
        local a, b, c = s:byte(i, i + 2)
        local n = a * 65536 + (b or 0) * 256 + (c or 0)
        local chars = {}
        for k = 3, 0, -1 do
            local v = (n >> (6 * k)) & 63
            chars[#chars + 1] = B64:sub(v + 1, v + 1)
        end
        if c == nil then
            chars[4] = "="
        end
        if b == nil then
            chars[3] = "="
        end
        out[#out + 1] = table.concat(chars)
    end
    return table.concat(out)
end

-- text with {{name}} put in, once: what a value holds is not looked into
-- again.  lookup(name) gives the value, or nil and why not.  nil and
-- { message, missing } when a name has no value; missing is the name the
-- user may give a value for.
function M.expand(text, lookup)
    local err
    local out = text:gsub("{{%s*([%w_:%.%-]+)%s*}}", function(name)
        if err ~= nil then
            return nil
        end
        local value, why = lookup(name)
        if value == nil then
            err = why or { message = "no value for {{" .. name .. "}}", missing = name }
            return nil
        end
        return value
    end)
    if err ~= nil then
        return nil, err
    end
    return out
end

-- "Basic user:password", or "Basic user password", as base64; a value of
-- base64 already, a single word, stays.
local function basic_auth(value)
    local rest = value:match("^[Bb][Aa][Ss][Ii][Cc]%s+(.+)$")
    if rest == nil then
        return value
    end
    local user, password = rest:match("^(%S+)%s+(.+)$")
    if user ~= nil and not user:find(":", 1, true) then
        rest = user .. ":" .. password
    elseif not rest:find(":", 1, true) then
        return value
    end
    return "Basic " .. M.base64(rest)
end

-- The request ready for the service, and what may be shown of it.
--
-- The values of {{name}}: those given on by the requests before, opts.given,
-- then the variables of the file, then those of the environment chosen,
-- opts.vars ({ name = { value, secret } }), then opts.session, the values
-- the user gave; {{env:NAME}} of the process by
-- opts.env (a function), {{secret:NAME}} by opts.secret (a function giving
-- the value, or nil and why not).  opts.read_file (path, line) gives the
-- bytes of a "< path" line, or nil and why not.
--
-- Returns the arguments of start, and { url } as the user may see it: the
-- secrets in it as their {{names}}.  nil and { line, message, missing } when
-- something is missing; missing is a name the user may give a value for.
function M.resolve(file, request, opts)
    opts = opts or {}
    local session = opts.session or {}
    local vars = opts.vars or {}
    local function lookup(name)
        local space, key = name:match("^(%a+):(.+)$")
        if space == "env" then
            local value = opts.env ~= nil and opts.env(key) or nil
            if value == nil then
                return nil, { message = "the environment has no " .. key }
            end
            return value, false
        elseif space == "secret" then
            if opts.secret == nil then
                return nil, { message = "{{" .. name .. "}}: no file of secrets" }
            end
            local value, why = opts.secret(key)
            if value == nil then
                return nil, { message = why or ("no secret " .. key) }
            end
            return value, true
        elseif space ~= nil then
            return nil, { message = "{{" .. name .. "}}: no such kind of value" }
        end
        -- a value given on by a request before, ">> name = ...", wins
        if opts.given ~= nil and opts.given[name] ~= nil then
            return opts.given[name], false
        end
        if file.vars[name] ~= nil then
            return file.vars[name].value, false
        end
        if vars[name] ~= nil then
            return vars[name].value, vars[name].secret
        end
        -- asked of the user, never saved: shown as its {{name}}, as a secret is
        if session[name] ~= nil then
            return session[name], true
        end
        return nil
    end
    local function shown(name)
        local value, secret = lookup(name)
        if value ~= nil and secret then
            return "{{" .. name .. "}}"
        end
        return value, secret
    end
    local function failed(line, err)
        return nil, { line = line, message = err.message, missing = err.missing }
    end

    local url, err = M.expand(request.url, lookup)
    if url == nil then
        return failed(request.line, err)
    end
    local display = { url = (M.expand(request.url, shown)) }
    local out = { method = request.method, url = url, headers = {} }
    if request.version ~= nil then
        out.http_version = request.version
    end
    out.cookies = request.directives == nil or request.directives["no-cookie-jar"] == nil
    if request.directives ~= nil and request.directives["no-redirect"] ~= nil then
        out.redirect = { follow = false }
    end
    for _, h in ipairs(request.headers) do
        local value
        value, err = M.expand(h.value, lookup)
        if value == nil then
            return failed(h.line, err)
        end
        local digest_user, digest_password
        if h.name:lower() == "authorization" then
            -- "Digest user password", two words; a header of Digest itself stays as it is
            digest_user, digest_password = value:match("^[Dd][Ii][Gg][Ee][Ss][Tt]%s+([^%s=,]+)%s+([^%s=,]+)%s*$")
            value = basic_auth(value)
        end
        if digest_user ~= nil then
            -- libcurl answers the challenge of the server
            out.auth = { type = "digest", user = digest_user, password = digest_password }
        else
            out.headers[#out.headers + 1] = { name = h.name, value = value }
        end
    end
    if request.parts ~= nil then
        local body = {}
        for _, part in ipairs(request.parts) do
            local piece
            if part.file ~= nil then
                local path
                path, err = M.expand(part.file, lookup)
                if path == nil then
                    return failed(part.line, err)
                end
                if opts.read_file == nil then
                    return failed(part.line, { message = "no files are read here" })
                end
                local why
                piece, why = opts.read_file(path, part.line)
                if piece == nil then
                    return failed(part.line, { message = why or ("cannot read " .. path) })
                end
            else
                piece, err = M.expand(part.text, lookup)
                if piece == nil then
                    return failed(request.body_line, err)
                end
            end
            body[#body + 1] = piece
        end
        out.body = table.concat(body)
    elseif request.body ~= nil then
        out.body, err = M.expand(request.body, lookup)
        if out.body == nil then
            return failed(request.body_line, err)
        end
    end
    return out, display
end

return M
