-- REST client: F5 in a .http file sends the request under the cursor, its
-- text as the window has it, saved or not; the response comes in a window of
-- the viewer at the right.  F5 while it runs cancels it, Shift-F5 shows the
-- response another way: formatted, raw, the head only.  The transfer is the
-- http plugin's, in a thread of its own: the editor goes on meanwhile.
--
-- The values of {{name}}: the variables of the file, those of the
-- environment chosen in http-client.env.json and http-client.private.env.json
-- beside the file, then the values asked of the user, once, kept for the
-- session and never written anywhere.  {{env:NAME}} is a variable of the
-- process, {{secret:NAME}} one of secrets.env (or .env) beside the file,
-- read only when it is the user's alone; the secrets are never shown.
-- "Authorization: Basic user:password" goes as base64, "Digest user
-- password" is answered by libcurl.  "< path" in a body sends a file of the
-- directory of the .http file; one elsewhere is asked for.
--
-- "?? status == 200" at the end of a request checks its response, ">> token
-- = json $.token" gives a value to the requests after it.  Command > Run
-- HTTP requests sends those of the file one after the other and tells how
-- their checks went, and Save HTTP run as JUnit... writes that report for a
-- CI.  The requests sent are kept in a history: no bodies, no queries, no
-- secrets.  Import Postman collection... and Import OpenAPI description...
-- make a .http file of those, and tell what could not go into it.
--
-- http-hooks.lua beside the file, once the user has read and trusted it,
-- runs before each request and after its response (lib/hooks.lua tells
-- how); a change of it asks again.
--
-- F5 in a .graphql or .gql file sends the operation under the cursor, or
-- the one selected, as a request of GraphQL: POST to the "# @endpoint" of
-- the head of the file, with its "# @header" lines, the operation and the
-- fragments it needs, of the file and of the .graphql files beside it, its
-- variables of <file>.var (lib/gqlfile.lua tells the files).  The errors of the
-- response are listed in a window of their own: Enter on one goes to its
-- place in the file.

local httpfile = require("httpfile")
local gqlfile = require("gqlfile")
local gqlschema = require("gqlschema")
local gqllive = require("gqllive")
local jsonparse = require("jsonparse")
local checks = require("checks")
local importers = require("importers")
local hooks = require("hooks")
local ui = require("ui")
local curl = require("curl")

local http = mc.service("http")
local rest_ui = mc.service("rest-ui")
local viewer = mc.service("viewer")
local lsp = mc.service("lsp")

local json_ok, jsonparse = pcall(require, "jsonparse")
local jsonview_ok, jsonview = pcall(require, "jsonview")
local xml_ok, xmlparse = pcall(require, "xmlparse")
local xmlview_ok, xmlview = pcall(require, "xmlview")

local TITLE = "REST"
local MAX_BODY = 16 * 1024 * 1024
local CHUNK = 64 * 1024
local MAX_ASKED = 16      -- the values asked for one request, at most
local HISTORY_MAX = 500   -- the lines of the history kept
local HISTORY_VARIABLES = 2000  -- bytes of the variables of one

-- The ways to show a response, in the order Shift-F5 goes through them.
local VIEWS = { "formatted", "raw", "head" }

local session = nil   -- the token of our session of the service
local current = nil   -- { id, label, dir, request, path }: the request that runs
local shown = nil     -- { id, label, dir, result, body, verdicts }: the response in the window
local view = 1        -- the index in VIEWS
local lives = {}      -- the subscriptions with a socket, by the ids of their requests
local feed = gqllive.feed()  -- the events in that window
local live_errors = nil  -- the subscription whose errors are in their window
local window = nil    -- the id of the window of the viewer with the response
local errors_window = nil  -- the id of the window of the errors of a response of GraphQL
local editors = {}    -- the windows of the files of GraphQL, by path; one closed has no info ()
local listed = {}     -- the errors of that window, by its lines from 1: { path, line, column }
local sdl_window = nil  -- the window of the viewer with the SDL of a type
local report = nil    -- the id of the window of the report of a run
local values = {}     -- the values the user gave for {{name}}
local given = {}      -- the values given on by ">> name = ..." of the requests before
local environment = nil  -- the name of the environment chosen
local environment_dir = nil  -- where it was chosen
local allowed = {}    -- the files out of their directory the user let go, by real path
local warned = {}     -- the files of secrets told to be in git
local run = nil       -- { queue, file, dir, path, results }: the requests of a file, in turn
local last_run = nil  -- the run that ended last, for its report in JUnit
local history_file = nil
-- The rows of the tab History that are operations of GraphQL, by their number
local history_shown = {}
local trust_file = nil  -- the hooks trusted: their hash and directory
local loaded_hooks = {} -- the hooks loaded, by the hash of their file
local extract_asked, rename_asked = nil, nil  -- what gqlls has been asked for, below

------------------------------------------------------------------------

local function is_http_file(path)
    return path ~= nil and (path:match("%.http$") or path:match("%.rest$")) ~= nil
end

local function is_graphql_file(path)
    return path ~= nil and (path:match("%.graphql$") or path:match("%.gql$")) ~= nil
end

local function open_session()
    if session ~= nil then
        return session
    end
    local r, err = http:call("open_session", {})
    if r == nil then
        return nil, err
    end
    session = r.session
    return session
end

local function release(id)
    if session ~= nil and id ~= nil then
        http:call("release", { session = session, id = id })
    end
end

-- The text as a terminal may show it: the bytes of control as \xNN, the ends
-- of the lines LF.  nil when it is not UTF-8, or holds a zero: bytes.
local function clean(text)
    if text:find("\0", 1, true) ~= nil or utf8.len(text) == nil then
        return nil
    end
    text = text:gsub("\r\n", "\n")
    text = text:gsub("[\1-\8\11-\31\127]", function(c)
        return string.format("\\x%02X", c:byte())
    end)
    -- C1, which some terminals act on as ESC [
    text = text:gsub("\194([\128-\159])", function(c)
        return string.format("\\x%02X", c:byte())
    end)
    return text
end

local function header_of(result, name)
    for _, h in ipairs(result.headers or {}) do
        if h.name:lower() == name then
            return h.value
        end
    end
    return nil
end

local function read_body(id, size)
    local parts = {}
    local offset = 0
    while offset < size and offset < MAX_BODY do
        local r, err = http:call("read_body", {
            session = session, id = id, offset = offset, length = CHUNK,
        })
        if r == nil then
            return nil, err
        end
        if #r.data == 0 then
            break
        end
        parts[#parts + 1] = r.data
        offset = offset + #r.data
        if r.eof then
            break
        end
    end
    return table.concat(parts)
end


------------------------------------------------------------------------
-- The files beside a .http file

local function shell_quote(s)
    return "'" .. s:gsub("'", "'\\''") .. "'"
end

-- A file of secrets in git is told of once: .gitignore does not take it out
local function warn_if_tracked(dir, name)
    local path = dir .. "/" .. name
    if warned[path] or mc.process == nil then
        return
    end
    warned[path] = true
    local r = mc.process.run {
        command = "git -C " .. shell_quote(dir) .. " ls-files --error-unmatch -- "
            .. shell_quote(name) .. " >/dev/null 2>&1",
        max_output = 1024,
    }
    if r ~= nil and r.exit_code == 0 then
        mc.ui.message(TITLE, path .. " is in git: its secrets go with every push.\n"
            .. "git rm --cached it, and keep it in .gitignore.")
    end
end

-- A file of the user's alone: its text, nil when it is not there, or nil and why
local function read_private(dir, name)
    local r, err = http:call("read_private", { path = dir .. "/" .. name })
    if r == nil then
        if tostring(err):match("^missing") then
            return nil
        end
        return nil, tostring(err)
    end
    warn_if_tracked(dir, name)
    return r.data
end

local function read_text(path)
    local f = io.open(path, "rb")
    if f == nil then
        return nil
    end
    local text = f:read("a")
    f:close()
    return text
end

-- The salt of the values masked in secrets.env, "enc:...": the same as
-- the plugins of mcommander mask the passwords they keep
local SECRET_SALT = "rest"

-- The secrets of secrets.env, or .env: { KEY = value }, a value "enc:..."
-- unmasked, or nil and why; the name of the file and its text after them
local function secrets_of(dir)
    for _, name in ipairs({ "secrets.env", ".env" }) do
        local text, err = read_private(dir, name)
        if err ~= nil then
            return nil, err
        end
        if text ~= nil then
            local values_of, perr = checks.parse_env(text)
            if values_of == nil then
                return nil, string.format("%s/%s, line %d: %s", dir, name, perr.line, perr.message)
            end
            for key, value in pairs(values_of) do
                values_of[key] = mc.util.password_decode(value, SECRET_SALT)
            end
            return values_of, nil, name, text
        end
    end
    return {}, nil, "secrets.env", ""
end

-- A value typed in the window, a token, a password, kept in secrets.env
-- beside the file, masked, and not in the .http file: the name of it there,
-- to be written as {{secret:NAME}}; nil when the user keeps the value in
-- the file, false when the save is cancelled.  A value there already under
-- some name is that name, asked of nobody.
local function keep_secret(dir, value, name)
    local secrets, err, file, text = secrets_of(dir)
    if secrets == nil then
        mc.ui.message(TITLE, err)
        return false
    end
    for key, v in pairs(secrets) do
        if v == value then
            return key
        end
    end
    local why = nil
    while true do
        local controls = {
            { type = "label", text = "The value goes into " .. file .. " beside the file, masked," },
            { type = "label", text = "and the request has {{secret:NAME}} in its place.  NAME:" },
            { id = "name", type = "input", value = name, expand_x = true },
        }
        if why ~= nil then
            table.insert(controls, 1, { type = "label", text = why })
        end
        controls[#controls + 1] = { type = "hbox", expand_x = true, controls = {
            { type = "spacer", expand_x = true },
            { id = "ok", type = "button", label = "&Secret", default = true },
            { id = "plain", type = "button", label = "In the &file" },
            { id = "cancel", type = "button", label = "&Cancel", cancel = true },
        } }
        local r = mc.ui.dialog { title = TITLE, width = 66, controls = controls }
        if r == nil or r.button == "cancel" then
            return false
        end
        if r.button == "plain" then
            return nil
        end
        name = r.values.name or ""
        if not name:match("^[%a_][%w_]*$") then
            why = "A NAME is letters, digits and _, not a digit first."
        elseif secrets[name] ~= nil then
            why = name .. " is in " .. file .. " already, with another value."
        else
            break
        end
    end
    if text ~= "" and not text:match("\n$") then
        text = text .. "\n"
    end
    text = text .. name .. "=" .. mc.util.password_encode(value, SECRET_SALT) .. "\n"
    local _, werr = http:call("write_private", { path = dir .. "/" .. file, data = text })
    if werr ~= nil then
        mc.ui.message(TITLE, tostring(werr))
        return false
    end
    warn_if_tracked(dir, file)
    return name
end

-- The environments beside the file: { name = { var = { value, secret } } }, or nil and why
local function environments_of(dir)
    local all = {}
    local function merge(text, file, secret)
        local envs, err = checks.parse_environments(text)
        if envs == nil then
            return nil, file .. ": " .. err
        end
        for name, vars in pairs(envs) do
            all[name] = all[name] or {}
            for var, value in pairs(vars) do
                all[name][var] = { value = value, secret = secret }
            end
        end
        return true
    end
    local text = read_text(dir .. "/http-client.env.json")
    if text ~= nil then
        local ok, err = merge(text, "http-client.env.json", false)
        if not ok then
            return nil, err
        end
    end
    local private, err = read_private(dir, "http-client.private.env.json")
    if err ~= nil then
        return nil, err
    end
    if private ~= nil then
        local ok, merr = merge(private, "http-client.private.env.json", true)
        if not ok then
            return nil, merr
        end
    end
    return all
end

-- The bytes of a "< path" line: a file of the directory, or one the user lets go
local function file_reader(dir)
    return function(path, line)
        local full = path:sub(1, 1) == "/" and path or (dir .. "/" .. path)
        local info, err = http:call("file_info", { path = full, root = dir })
        if info == nil then
            return nil, tostring(err)
        end
        if info.size > MAX_BODY then
            return nil, string.format("%s is larger than %d bytes", path, MAX_BODY)
        end
        if not info.inside and not allowed[info.real] then
            local r = mc.ui.dialog {
                title = TITLE,
                controls = {
                    { type = "label", text = string.format("Line %d sends %s,", line, info.real) },
                    { type = "label", text = "a file out of the directory of the requests. Send it?" },
                    { type = "hbox", expand_x = true, controls = {
                        { type = "spacer", expand_x = true },
                        { id = "send", type = "button", label = "&Send" },
                        { id = "no", type = "button", label = "&Cancel", default = true, cancel = true },
                    } },
                },
            }
            if r == nil or r.button ~= "send" then
                return nil, "not sent: " .. info.real
            end
            allowed[info.real] = true
        end
        local bytes = read_text(info.real)
        if bytes == nil then
            return nil, "cannot read " .. info.real
        end
        return bytes
    end
end

------------------------------------------------------------------------
-- The history: a line a request, tab between the fields

-- The variables of an operation on one line of the history: a JSON has no line
-- break but between its values.  Too long ones are not kept
local function history_variables(text)
    local line = text:gsub("%s*[\r\n]+%s*", " "):gsub("\t", " "):match("^%s*(.-)%s*$")
    return #line <= HISTORY_VARIABLES and line or ""
end

local function history_add(entry)
    if history_file == nil then
        return
    end
    local f = io.open(history_file, "a")
    if f == nil then
        return
    end
    f:write(table.concat(entry, "\t"), "\n")
    f:close()
    -- now and then the oldest go
    local text = read_text(history_file) or ""
    local lines = {}
    for line in text:gmatch("[^\n]+") do
        lines[#lines + 1] = line
    end
    if #lines > HISTORY_MAX + HISTORY_MAX // 5 then
        f = io.open(history_file, "w")
        if f ~= nil then
            f:write(table.concat(lines, "\n", #lines - HISTORY_MAX + 1), "\n")
            f:close()
        end
    end
end

-- A URL without its query, as the history keeps it
local function without_query(url)
    local bare, rest = url:match("^([^?#]*)(.*)$")
    if rest ~= "" then
        return bare .. "?..."
    end
    return bare
end

------------------------------------------------------------------------
-- The checks of a response

-- The verdicts of the checks of a request: { { line, text, ok, why } },
-- and the values it gives on, put among the values
local function judge(request, result, body)
    local verdicts = {}
    if request == nil or #request.checks == 0 or result.state ~= "complete" then
        return verdicts
    end
    local response = { status = result.status, headers = result.headers,
                       body = body, ms = result.total_ms or 0 }
    for _, c in ipairs(request.checks) do
        if c.kind == "check" then
            local ok, why = checks.check(response, c.text)
            verdicts[#verdicts + 1] = { line = c.line, text = "?? " .. c.text, ok = ok, why = why }
        else
            local value, why = checks.give(response, c.text)
            if value ~= nil then
                given[c.name] = value
            end
            verdicts[#verdicts + 1] = { line = c.line, text = ">> " .. c.name .. " = " .. c.text,
                                        ok = value ~= nil, why = why }
        end
    end
    return verdicts
end

local function verdict_lines(verdicts, lines)
    if #verdicts == 0 then
        return
    end
    local failed = 0
    for _, v in ipairs(verdicts) do
        if not v.ok then
            failed = failed + 1
        end
    end
    lines[#lines + 1] = string.format("Checks: %d passed, %d failed", #verdicts - failed, failed)
    for _, v in ipairs(verdicts) do
        lines[#lines + 1] = string.format("  %s  line %d: %s%s", v.ok and "ok  " or "FAIL", v.line,
            v.text, v.ok and "" or ("  (" .. tostring(v.why) .. ")"))
    end
    lines[#lines + 1] = ""
end

------------------------------------------------------------------------
-- The window of the response

local function window_width()
    if window ~= nil then
        local info = viewer:call("info", { id = window })
        if info ~= nil and info.cols ~= nil then
            return info.cols
        end
    end
    return 80
end

local function text_lines(text)
    local lines = {}
    for line in (text .. "\n"):gmatch("(.-)\n") do
        lines[#lines + 1] = line
    end
    if lines[#lines] == "" then
        lines[#lines] = nil
    end
    return lines
end

-- The body as lines to show: JSON and XML drawn as the Preview draws them
-- when formatted, else the text as it is; bytes only counted.
local function body_lines(result, body, formatted)
    local text = clean(body)
    if text == nil then
        return { string.format("(%d bytes, not text: not shown; save them)", #body) }
    end
    if formatted then
        local ctype = (header_of(result, "content-type") or ""):lower()
        local looks_json = ctype:find("json", 1, true) ~= nil or text:match("^%s*[%[{]") ~= nil
        local looks_xml = ctype:find("xml", 1, true) ~= nil or text:match("^%s*<[?%a]") ~= nil
        if looks_json and json_ok and jsonview_ok then
            local roots = jsonparse.parse(text)
            if roots ~= nil then
                return jsonview.view(roots, { width = window_width() }).lines
            end
        elseif looks_xml and xml_ok and xmlview_ok then
            local nodes = xmlparse.parse(text)
            if nodes ~= nil then
                return xmlview.view(nodes, { width = window_width() }).lines
            end
        end
    end
    return text_lines(text)
end

local function show(title, lines)
    local text = table.concat(lines, "\n") .. "\n"
    if window ~= nil then
        local ok = viewer:call("set_text", { id = window, text = text })
        if ok ~= nil then
            viewer:call("set_title", { id = window, title = title })
            viewer:call("scroll_to", { id = window, line = 0 })
            return
        end
        window = nil
    end
    local r, err = viewer:call("open", {
        title = title, text = text, place = "right", size = 50, focus = false,
    })
    if r == nil then
        mc.ui.message(TITLE, "No window for the response: " .. tostring(err))
        return
    end
    window = r.id
end

local function version_text(version)
    if version == nil or version == 0 then
        return "?"
    elseif version == 20 then
        return "2"
    elseif version == 30 then
        return "3"
    end
    return string.format("%d.%d", version // 10, version % 10)
end

-- The response in the window, the way VIEWS[view] says.
local function render()
    if shown == nil then
        return
    end
    local result, body = shown.result, shown.body
    local how = VIEWS[view]
    local lines = {}
    local title
    local ms = math.floor((result.total_ms or 0) + 0.5)

    if result.state == "complete" then
        lines[1] = string.format("HTTP/%s %d    %d ms    %d bytes",
            version_text(result.http_version), result.status, ms, result.body_size)
        title = string.format("Response: %d / %d ms", result.status, ms)
    elseif result.state == "cancelled" then
        lines[1] = "Cancelled"
        title = "Response: cancelled"
    else
        lines[1] = string.format("Error (%s): %s", result.error_kind or "?",
            result.error or "")
        title = "Response: " .. (result.error_kind or "error")
    end
    if how ~= "formatted" then
        title = title .. " [" .. how .. "]"
    end
    lines[#lines + 1] = shown.label
    -- the redirects followed, and where the last one went
    -- the URLs of the plugin are the real ones: one with a secret is not shown
    for _, hop in ipairs(result.trace or {}) do
        lines[#lines + 1] = string.format("  %d  %s %s", hop.status, hop.method,
            shown.masked and "(a URL with a secret)" or hop.url)
    end
    if (result.redirects or 0) > 0 and result.url ~= nil and not shown.masked then
        lines[#lines + 1] = "  ->  " .. result.url
    end
    lines[#lines + 1] = ""
    -- the checks apart from the response they judge
    verdict_lines(shown.verdicts or {}, lines)

    -- a response came, whole or not: a redirect not followed is read too
    if result.state ~= "cancelled" and (result.status or 0) > 0 then
        if result.state ~= "complete" then
            lines[#lines + 1] = string.format("HTTP/%s %d",
                version_text(result.http_version), result.status)
        end
        for _, h in ipairs(result.headers or {}) do
            lines[#lines + 1] = h.name .. ": " .. h.value
        end
        if how ~= "head" then
            lines[#lines + 1] = ""
            if body == nil then
                lines[#lines + 1] = "(the body cannot be read: " .. tostring(shown.error) .. ")"
            else
                for _, line in ipairs(body_lines(result, body, how == "formatted")) do
                    lines[#lines + 1] = line
                end
                if result.body_size > MAX_BODY then
                    lines[#lines + 1] = "(cut at " .. MAX_BODY .. " bytes: save it to read all)"
                end
            end
        end
        if #(result.trailers or {}) > 0 then
            lines[#lines + 1] = ""
            for _, h in ipairs(result.trailers) do
                lines[#lines + 1] = h.name .. ": " .. h.value
            end
        end
    end
    show(title, lines)
end

------------------------------------------------------------------------

------------------------------------------------------------------------
-- Sending

-- A value for {{name}}, asked of the user; nil when the user does not give one.
local function ask_value(name, line)
    local r = mc.ui.dialog {
        title = TITLE,
        width = 60,
        controls = {
            { type = "label", text = string.format("A value for {{%s}} (line %d),", name, line) },
            { type = "label", text = "kept until the editor ends, never saved:" },
            { id = "value", type = "input", value = "", expand_x = true },
            { type = "hbox", expand_x = true, controls = {
                { type = "spacer", expand_x = true },
                { id = "ok", type = "button", label = "&OK", default = true },
                { id = "cancel", type = "button", label = "&Cancel", cancel = true },
            } },
        },
    }
    if r == nil or r.button ~= "ok" then
        return nil
    end
    return r.values.value
end

-- The arguments of start for a request of a file, asking for what is
-- missing; nil and the message to show when it cannot go.  opts for a command
-- of curl: raw_auth, and mask for the secrets as their {{names}}
local function prepare(file, request, dir, path, opts)
    opts = opts or {}
    local secrets, serr = nil, nil
    local function secret(key)
        if opts.mask then
            return "{{secret:" .. key .. "}}"
        end
        if secrets == nil and serr == nil then
            secrets, serr = secrets_of(dir)
        end
        if secrets == nil then
            return nil, serr
        end
        if secrets[key] == nil then
            return nil, "no " .. key .. " in secrets.env beside the file"
        end
        return secrets[key]
    end
    local vars = {}
    -- the environment chosen, else the one the file names, "# @env" of a .graphql file
    local chosen = environment or request.environment
    if chosen ~= nil then
        local envs, eerr = environments_of(dir)
        if envs == nil then
            return nil, eerr
        end
        vars = envs[chosen]
        if vars == nil and environment ~= nil and environment_dir ~= nil
            and environment_dir ~= dir and path ~= nil then
            local location = http:call("file_info", { path = path, root = environment_dir })
            if location ~= nil and location.inside then
                envs, eerr = environments_of(environment_dir)
                if envs == nil then
                    return nil, eerr
                end
                vars = envs[chosen]
            end
        end
        if vars == nil then
            return nil, "no environment " .. chosen .. " beside the file"
        end
    end
    local typed = values
    local env = os.getenv
    if opts.mask then
        local shown_vars = {}
        for name, v in pairs(vars) do
            shown_vars[name] = v.secret and { value = "{{" .. name .. "}}" } or v
        end
        vars = shown_vars
        typed = setmetatable({}, { __index = function(_, name) return "{{" .. name .. "}}" end })
        env = function(name) return "{{env:" .. name .. "}}" end
    end

    local spec, display, rerr
    for _ = 1, MAX_ASKED do
        spec, display = httpfile.resolve(file, request, {
            session = typed, given = given, vars = vars, env = env, secret = secret,
            read_file = file_reader(dir), raw_auth = opts.raw_auth,
        })
        if spec ~= nil then
            return spec, display
        end
        rerr = display
        if rerr.missing == nil then
            break
        end
        local value = ask_value(rerr.missing, rerr.line)
        if value == nil then
            return nil, nil
        end
        values[rerr.missing] = value
    end
    return nil, string.format("Line %d: %s", rerr.line, rerr.message)
end

------------------------------------------------------------------------
-- The hooks beside the file

-- The file of hooks of a directory: { path, real_dir, text, hash }, nil when there is none.
-- The text is read once: what is hashed is what is shown and what runs.
local function hooks_file(dir)
    local info = http:call("file_info", { path = dir .. "/" .. hooks.FILE, root = dir })
    if info == nil then
        return nil
    end
    local text = read_text(info.real)
    if text == nil then
        return nil, "cannot read " .. info.real
    end
    local sum, err = http:call("file_hash", { data = text })
    if sum == nil then
        return nil, tostring(err)
    end
    return { path = info.real, real_dir = info.real:match("^(.*)/[^/]*$"), text = text,
             hash = sum.sha256 }
end

local function trusted()
    return hooks.parse_trust(trust_file ~= nil and read_text(trust_file) or "")
end

-- The hooks of a directory: nil when it has none; nil and why when they may not run
local function hooks_of(dir)
    local f, err = hooks_file(dir)
    if f == nil then
        return nil, err
    end
    if trusted()[f.real_dir] ~= f.hash then
        return nil, f.path .. " is not trusted, or has changed since:\n"
            .. "read it, then HTTP > Trust hooks...; nothing of it runs before"
    end
    if loaded_hooks[f.hash] == nil then
        local h, lerr = hooks.load(f.text, f.path)
        if h == nil then
            return nil, lerr
        end
        loaded_hooks[f.hash] = h
    end
    return loaded_hooks[f.hash]
end

-- The hooks of the directory and those of the request, one after the other
local function both_hooks(a, b)
    if a == nil or b == nil then
        return a or b
    end
    return {
        pre = function(req, ctx)
            if a.pre ~= nil then a.pre(req, ctx) end
            if b.pre ~= nil then b.pre(req, ctx) end
        end,
        post = function(res, ctx)
            if a.post ~= nil then a.post(res, ctx) end
            if b.post ~= nil then b.post(res, ctx) end
        end,
    }
end

-- Start a request; the table that waits for its end, or nil and the message.
-- extra: the hooks of the scripts of the request, trusted already
-- A request of GraphQL, "# @graphql": its body, the query and after an
-- empty line the variables, goes as the JSON of GraphQL, however it is sent
local function graphql_request(request)
    if request.directives == nil or request.directives.graphql == nil or request.body == nil then
        return request
    end
    local copy = {}
    for k, v in pairs(request) do
        copy[k] = v
    end
    local q, v = request.body:match("^(.-)\r?\n%s*\r?\n(.*)$")
    copy.body = ui.graphql_body(q or request.body, v)
    copy.parts = nil
    return copy
end

local function start(file, request, dir, path, extra)
    request = graphql_request(request)
    local spec, display = prepare(file, request, dir, path)
    if spec == nil then
        return nil, display
    end
    local h, herr = hooks_of(dir)
    if herr ~= nil then
        return nil, herr
    end
    h = both_hooks(h, extra)
    local ctx = { name = request.name, line = request.line }
    local url = spec.url
    local ok, perr = hooks.pre(h, spec, ctx)
    if not ok then
        return nil, string.format("Line %d: %s", request.line, perr)
    end
    if spec.url ~= url then
        display = { url = without_query(spec.url) .. "  (by the pre hook)" }
    end
    local live
    if request.live then
        local says
        spec, says = gqllive.handshake(spec)
        if spec == nil then
            return nil, says
        end
        display = { url = gqllive.url(display.url) }
        live = gqllive.new(says, display.url, request.name or "(anonymous)")
    end
    local token, serr = open_session()
    if token == nil then
        return nil, "The http plugin: " .. tostring(serr)
    end
    spec.session = token
    local r, err = http:call("start", spec)
    if r == nil then
        return nil, tostring(err)
    end
    return {
        id = r.id, label = request.method .. " " .. display.url, dir = dir,
        request = request, path = path, display = display, hooks = h, ctx = ctx, live = live,
    }
end

local function dir_of(path)
    return path ~= nil and path:match("^(.*)/[^/]*$") or (os.getenv("PWD") or ".")
end

-- The file of a .http window, read; nil when it does not read, told
local function read_file_of(editor)
    local text, err = editor:text()
    if text == nil then
        mc.ui.message(TITLE, tostring(err))
        return nil
    end
    local file, perr = httpfile.parse(text)
    if file == nil then
        mc.ui.message(TITLE, string.format("Line %d: %s", perr.line, perr.message))
        return nil
    end
    return file
end

-- The scripts of the requests, made below
local request_hooks, script_code, trust_scripts, load_scripts
-- The response of an introspection, made below
local schema_response
-- The response to a question for the values of a field, made below
local values_response

local function send(editor)
    local file = read_file_of(editor)
    if file == nil then
        return
    end
    local line = editor:cursor()
    local request, aerr = httpfile.at(file, line)
    if request == nil then
        mc.ui.status(TITLE .. ": " .. aerr)
        return
    end
    local path = editor:path()
    -- a file of the REST client: the request in its window, its scripts run, the response in
    -- its windows, not in one of its own
    local of_ui = ui.select_at(path, line)
    if of_ui == nil then
        return
    end
    local extra
    if of_ui then
        local herr
        extra, herr = request_hooks(path, request,
            httpfile.scripts(httpfile.lines(editor:text() or ""), request))
        if herr ~= nil then
            mc.ui.message(TITLE, herr)
            return
        end
    end
    local started, err = start(file, request, dir_of(path), path, extra)
    if started == nil then
        if err ~= nil then
            mc.ui.message(TITLE, err)
        end
        return
    end
    started.ui = of_ui
    current = started
    if of_ui then
        ui.busy(true)
    end
    mc.ui.status(TITLE .. ": " .. current.label .. "    F5 cancels")
end

------------------------------------------------------------------------
-- GraphQL

-- The file of variables of a file of queries, <file>.var: the variables of
-- its operations by their names (lib/gqlfile.lua tells it); the secrets in
-- them as {{secret:NAME}}, of the .env of the directory
local function var_path(path)
    return path .. ".var"
end

-- Its entries: empty when there is none; nil and why when it does not read
local function read_vars(path)
    local text = read_text(var_path(path))
    if text == nil then
        return { names = {}, values = {} }
    end
    return gqlfile.var_parse(text)
end

-- The names of the operations of a file read, "" for one without a name, in their order
local function operation_names(parsed)
    local names = {}
    for _, d in ipairs(parsed ~= nil and parsed.defs or {}) do
        if d.kind ~= "fragment" and d.kind ~= "schema" then
            names[#names + 1] = d.name or ""
        end
    end
    return names
end

-- The variables of operation name set in the file of variables of path, or
-- taken away; nil and why when it cannot be written
local function write_vars(path, parsed, name, text)
    local entries, err = read_vars(path)
    if entries == nil then
        return nil, var_path(path) .. ": " .. err
    end
    gqlfile.var_set(entries, name, text)
    local f, werr = io.open(var_path(path), "w")
    if f == nil then
        return nil, tostring(werr)
    end
    f:write(gqlfile.var_format(entries, operation_names(parsed)))
    f:close()
    return true
end

-- The variables of an operation in the file of variables; nil when it has none there
local function variables_of(path, d)
    local entries = path ~= nil and read_vars(path) or nil
    return entries ~= nil and entries.values[d.name or ""] or nil
end

-- The .graphql and .gql files of dir and of its directories one level down,
-- but skip
local function graphql_files(dir, skip)
    local r = mc.process.run {
        command = "find -H '" .. dir:gsub("'", "'\\''") .. "' -maxdepth 2 -type f"
            .. " \\( -name '*.graphql' -o -name '*.gql' \\) 2>/dev/null | LC_ALL=C sort",
        max_output = 256 * 1024,
    }
    local files = {}
    for path in ((r ~= nil and r.stdout) or ""):gmatch("[^\n]+") do
        if path ~= skip then
            local text = read_text(path)
            -- a file that does not read gives no fragments: the language server tells of it
            local parsed = text ~= nil and gqlfile.parse(text) or nil
            if parsed ~= nil then
                files[#files + 1] = { path = path, parsed = parsed }
            end
        end
    end
    return files
end

-- The line and the column, from 1, of the byte offset of text, from 1
local function place_of(text, offset)
    local line, bol = 1, 1
    for pos in text:sub(1, offset - 1):gmatch("()\n") do
        line = line + 1
        bol = pos + 1
    end
    return line, offset - bol + 1
end

-- The operation of the editor of a .graphql file: the one selected, else the
-- one under the cursor.  Returns it, the text it was read from, the file
-- read, its text; nil and a message
local function chosen_operation(editor)
    local text, terr = editor:text()
    if text == nil then
        return nil, tostring(terr)
    end
    local parsed, perr = gqlfile.parse(text)
    if parsed == nil then
        return nil, string.format("Line %d: %s", perr.line, perr.message)
    end
    local op, op_text, why
    local sel = editor:selection()
    if sel ~= nil and sel.kind == "linear" and sel.text ~= nil and sel.text:match("%S")
        and sel.ranges ~= nil and sel.ranges[1] ~= nil then
        local from = sel.ranges[1].from + 1
        local line, col = place_of(text, from)
        local part, serr = gqlfile.parse(sel.text, { line = line, col = col })
        if part == nil then
            return nil, string.format("Line %d: %s", serr.line, serr.message)
        end
        op, why = gqlfile.selected(part)
        op_text = part.text
    else
        local offset = sel ~= nil and sel.cursor ~= nil and (sel.cursor.offset + 1) or 1
        op, why = gqlfile.at(parsed, offset)
        op_text = text
    end
    if op == nil then
        return nil, why
    end
    return op, op_text, parsed, text
end

-- The operation of the editor to send.  Returns the file and the request for start(),
-- the hooks of its scripts, and what to keep for its errors; nil and a
-- message when it cannot go.
local function graphql_of(editor)
    local op, op_text, parsed, text = chosen_operation(editor)
    if op == nil then
        return nil, op_text
    end
    local path = editor:path()
    -- the scripts are those of the operation in the file
    for _, d in ipairs(parsed.defs) do
        if op_text ~= text and d.kind == op.kind and d.name == op.name and d.line == op.line then
            op.pre, op.post = d.pre, d.post
        end
    end
    local entries, verr = read_vars(path)
    if entries == nil then
        return nil, var_path(path) .. ": " .. verr
    end
    op.variables = entries.values[op.name or ""]

    local files = { { path = path, parsed = parsed } }
    for _, f in ipairs(graphql_files(dir_of(path), path)) do
        files[#files + 1] = f
    end
    local frags, ferr = gqlfile.fragments(files)
    if frags == nil then
        return nil, ferr
    end
    local needed, cerr = gqlfile.closure(op, frags)
    if needed == nil then
        return nil, cerr
    end
    local sent = gqlfile.query(op, op_text, path, needed)
    local file, request = gqlfile.request(parsed.head, op, sent)
    if file == nil then
        return nil, request
    end
    request.environment = parsed.head.env
    local extra, herr = request_hooks(path, request, { pre = op.pre, post = op.post })
    if herr ~= nil then
        return nil, herr
    end
    return file, request, extra, { sent = sent, name = op.name or "(anonymous)", kind = op.kind,
                                   operation = op.name or "", variables = op.variables or "" }
end

-- The file of GraphQL of the cursor, read when its text changes: the
-- lines of its definition marked in the gutter, its row in the tree
-- (unkept: the window of the variables holds a text that is no JSON object, so not in the file;
-- shown: its text; pending: variables were added to it, not in the file till they are sent or edited)
local followed = { path = nil, text = nil, parsed = nil, def = nil, key = nil, editor = nil,
                   unkept = false, shown = "", pending = false }
local NO_JSON = "GraphQL: the variables are no JSON object yet, not kept"

-- An operation of a file read, told apart from the others as the text changes: its kind,
-- its name, and its place among those of that kind and name
local function def_key(parsed, d)
    local n = 0
    for _, other in ipairs(parsed.defs) do
        if other.kind == d.kind and other.name == d.name then
            n = n + 1
        end
        if other == d then
            break
        end
    end
    return d.kind .. ":" .. (d.name or "") .. ":" .. n
end

local function def_by_key(parsed, key)
    for _, d in ipairs(parsed ~= nil and parsed.defs or {}) do
        if def_key(parsed, d) == key then
            return d
        end
    end
    return nil
end

-- The variables shown in the window but not in the file yet, kept: they are what is sent
local function keep_pending(editor)
    local path = editor:path()
    if not followed.pending or followed.path ~= path then
        return
    end
    local parsed = gqlfile.parse(editor:text() or "")
    local op = parsed ~= nil and def_by_key(parsed, followed.key) or nil
    if op ~= nil and write_vars(path, parsed, op.name or "", followed.shown) then
        followed.pending = false
    end
end

-- The errors in their window, at the bottom with the tabs of the response;
-- the window goes when there are none
local function show_errors(errs)
    listed, live_errors = {}, nil
    if errs == nil or #errs == 0 then
        if errors_window ~= nil then
            viewer:call("close", { id = errors_window })
            errors_window = nil
        end
        return
    end
    local lines = {}
    for i, e in ipairs(errs) do
        local where = "-"
        if e.place ~= nil then
            where = string.format("%s:%d:%d", (e.place.path or "?"):match("[^/]*$"), e.place.line,
                e.place.column)
        end
        lines[i] = where .. "  " .. e.message:gsub("[\r\n]+", " ")
            .. (e.path ~= nil and ("  (" .. e.path .. ")") or "")
        listed[i] = e.place
    end
    local title = string.format("Errors (%d)", #errs)
    local text = table.concat(lines, "\n") .. "\n"
    if errors_window ~= nil then
        local ok = viewer:call("set_text", { id = errors_window, text = text, cursorline = true })
        if ok ~= nil then
            viewer:call("set_title", { id = errors_window, title = title })
            viewer:call("move_to", { id = errors_window, line = 0 })
            return
        end
        errors_window = nil
    end
    local r = viewer:call("open", { title = title, text = text, place = "bottom", size = 30,
                                    focus = false, cursorline = true })
    errors_window = r ~= nil and r.id or nil
end

-- Close the socket of a subscription, when it has one
local function disconnect(s)
    if s ~= nil and lives[s.id] ~= nil and not s.leaving then
        s.leaving = true
        http:call("cancel", { session = session, id = s.id })
    end
end

local function disconnect_all()
    for _, s in pairs(lives) do
        disconnect(s)
    end
end

-- A subscription started, beside those that are open: the window Events in front
local function start_live(s)
    lives[s.id] = s
    gqllive.begin(s.live, feed, s.graphql.variables)
    if not ui.is_open() then
        rest_ui:call("open", { dir = s.dir, request = false })
    end
    if live_errors then
        show_errors(nil)
    end
    ui.open_live(feed)
    mc.ui.status(TITLE .. ": " .. s.graphql.name .. "    F5 disconnects")
end

-- The subscription that is open of the operation of the editor; nil when it is none
local function live_here(editor)
    local op = next(lives) ~= nil and chosen_operation(editor) or nil
    if op == nil or op.kind ~= "subscription" then
        return nil
    end
    for _, s in pairs(lives) do
        if not s.leaving and s.path == editor:path() and s.graphql.operation == (op.name or "") then
            return s
        end
    end
    return nil
end

local function send_graphql(editor)
    if followed.unkept and followed.path == editor:path() then
        -- those of the file are older than what the window shows
        mc.ui.message(TITLE, "The variables are no JSON object, nothing is sent")
        return
    end
    local path = editor:path()
    keep_pending(editor)
    local file, request, extra, graphql = graphql_of(editor)
    if file == nil then
        mc.ui.message(TITLE, request)
        return
    end
    local started, err = start(file, request, dir_of(path), path, extra)
    if started == nil then
        if err ~= nil then
            mc.ui.message(TITLE, err)
        end
        return
    end
    started.graphql = graphql
    if started.live ~= nil then
        start_live(started)
        return
    end
    -- the windows of the REST client show the response when they are open
    started.ui = ui.is_open()
    current = started
    if started.ui then
        ui.busy(true)
    end
    mc.ui.status(TITLE .. ": " .. graphql.name .. "    F5 cancels")
end

-- Close the subscription of the operation of the editor, when it is open
local function close_live(editor)
    local open = live_here(editor)
    disconnect(open)
    return open ~= nil
end

-- The errors of value, { errors = ... }, each with its place in the files; nil when it has none
local function placed_errors(done, value)
    local errs = gqlfile.errors(value)
    for _, e in ipairs(errs or {}) do
        local l = e.locations[1]
        if l ~= nil then
            e.place = gqlfile.locate(done.graphql.sent, l.line, l.column)
        end
    end
    return errs
end

-- The errors of a response of GraphQL: decoded from its body, each with its
-- place in the files; nil when the body has none or is no JSON
local function graphql_errors(done, body)
    if body == nil or done.graphql == nil then
        return nil
    end
    local roots = jsonparse.parse(body)
    if roots == nil or roots[1] == nil then
        return nil
    end
    return placed_errors(done, checks.value_of(roots[1]))
end

-- The window of the variables shows those of the operation of the cursor, when it is another
local function show_variables(parsed, d)
    local key = (d ~= nil and d.kind ~= "fragment" and d.kind ~= "schema") and def_key(parsed, d) or nil
    if key == followed.key then
        return
    end
    followed.key = key
    followed.unkept, followed.pending, followed.shown = false, false, ""
    if key == nil then
        rest_ui:call("variables", { operation = "", text = "" })
    else
        followed.shown = variables_of(followed.path, d) or ""
        rest_ui:call("variables", { operation = d.kind .. " " .. (d.name or "(anonymous)"),
                                    text = followed.shown })
    end
end

local function follow_cursor(editor, path)
    local text = editor:text()
    if text == nil then
        return
    end
    if followed.path ~= path or followed.text ~= text then
        local parsed = gqlfile.parse(text)
        -- a text being typed that does not read keeps the definitions read last
        if parsed == nil and followed.path == path then
            parsed = followed.parsed
        end
        followed.path, followed.text, followed.parsed = path, text, parsed
        ui.follow_text(path, text, gqlfile.parse(text))
    end
    local parsed = followed.parsed
    local sel = editor:selection()
    local offset = sel ~= nil and sel.cursor ~= nil and (sel.cursor.offset + 1) or nil
    local d = nil
    if parsed ~= nil and offset ~= nil then
        for _, def in ipairs(parsed.defs) do
            if def.kind ~= "schema" and offset >= def.s and offset <= (def.tail or def.e) then
                d = def
            end
        end
    end
    followed.editor = editor
    if parsed ~= nil then
        show_variables(parsed, d)
    end
    if d == followed.def then
        return
    end
    followed.def = d
    if d == nil then
        rest_ui:call("mark_lines", { path = path, first = 0, last = 0 })
        return
    end
    rest_ui:call("mark_lines", { path = path, first = d.line, last = d.tail_line or d.last })
    ui.select_definition(path, parsed, d)
end

local NEW_FILE = "# @endpoint http://localhost:4000/graphql\n\nquery Example {\n  __typename\n}\n"

-- A file of GraphQL opened: the collections of its directory at the right
-- and the response at the bottom, the editor where the request window
-- would be
mc.on("editor.open", function(ev)
    if not is_graphql_file(ev.path) then
        return
    end
    editors[ev.path] = ev.editor
    if not ui.is_open() then
        local r = rest_ui:call("open", { dir = dir_of(ev.path), request = false })
        -- bluerig -L in a directory with no file of queries: the first lines of a new one
        if r ~= nil and r.graphql and ev.editor ~= nil and ev.editor:text() == "" then
            ev.editor:replace(0, 0, NEW_FILE)
        end
    end
    -- and the window of the variables, empty when the cursor is in no operation
    followed.key, followed.def = nil, nil
    rest_ui:call("variables", { operation = "", text = "", show = true })
    rest_ui:call("mark_lines", { path = ev.path, first = 0, last = 0 })
    if ev.editor ~= nil then
        follow_cursor(ev.editor, ev.path)
    end
end)

-- The URI of a file, as the language server names it
local function uri_of(path)
    return "file://" .. path:gsub("[^%w/%-%._~]", function(c) return string.format("%%%02X", c:byte()) end)
end

-- The completion asked of the window of the variables: its id of the server, nil for none
local variables_asked = nil

-- The values of a field asked of the server of the file, by the query gqlls made for them
local function ask_values(editor, path, parsed, query)
    if current ~= nil then
        mc.ui.status("GraphQL: a request is going")
        return
    end
    local file, request = gqlfile.request(parsed.head, { name = "Values", line = 1, last = 1 },
        { query = query })
    local started, err
    if file ~= nil then
        request.environment = parsed.head.env
        started, err = start(file, request, dir_of(path), path)
    else
        err = request
    end
    if started == nil then
        if err ~= nil then
            mc.ui.message("GraphQL", err)
        end
        return
    end
    started.values = { query = query, path = path }
    current = started
    mc.ui.status("GraphQL: asking for the values    F5 cancels")
end

-- What the window of the variables tells
rest_ui:on("event", function(args)
    local editor, path = followed.editor, followed.path
    if editor == nil or path == nil or not tostring(args.what or ""):match("^variables_") then
        return
    end
    local text = editor:text()
    local parsed = text ~= nil and gqlfile.parse(text) or nil
    local op = def_by_key(parsed, followed.key)
    if args.what == "variables_run" then
        if close_live(editor) then
            return
        elseif current ~= nil then
            mc.ui.status("GraphQL: a request is going")
        else
            send_graphql(editor)
        end
    elseif op == nil then
        mc.ui.status("GraphQL: put the cursor of the file in an operation")
    elseif args.what == "variables_changed" then
        -- into the file of variables, once it is JSON: a text being typed would spoil the file
        local typed = args.text or ""
        followed.shown, followed.pending = typed, false
        followed.unkept = typed:match("%S") ~= nil and not gqlfile.is_json_object(typed)
        if followed.unkept then
            mc.ui.status(NO_JSON)
            return
        end
        mc.ui.status("")
        local ok, werr = write_vars(path, parsed, op.name or "", typed)
        if not ok then
            mc.ui.message("GraphQL", "The variables are not kept: " .. tostring(werr))
            return
        end
    elseif args.what == "variables_ask" then
        ask_values(editor, path, parsed, args.text)
    elseif args.what == "variables_complete" or args.what == "variables_asked" then
        local r = lsp:call("request", { path = path, method = "gqlls/variables", params = {
            textDocument = { uri = uri_of(path) },
            position = { line = op.line - 1, character = op.col - 1 },
            variables = args.text or "", offset = args.offset or 0,
            asked = args.what == "variables_asked",
        } })
        variables_asked = r ~= nil and r.id ~= 0 and r.id or nil
        if variables_asked == nil then
            mc.ui.status("GraphQL: no language server of GraphQL for the file")
        end
    end
end)

lsp:on("response", function(args)
    if variables_asked == nil or args.id ~= variables_asked then
        return
    end
    variables_asked = nil
    if args.error ~= nil then
        mc.ui.status("GraphQL: " .. args.error)
        return
    end
    local roots = jsonparse.parse(args.json or "null")
    local list = roots ~= nil and roots[1] ~= nil and checks.value_of(roots[1]) or nil
    local items = {}
    for _, i in ipairs(type(list) == "table" and list or {}) do
        if type(i) == "table" and type(i.label) == "string" then
            items[#items + 1] = { label = i.label,
                                  insert = type(i.insertText) == "string" and i.insertText or i.label,
                                  detail = type(i.detail) == "string" and i.detail or "",
                                  ask = type(i.data) == "table" and type(i.data.ask) == "string"
                                      and i.data.ask or nil }
        end
    end
    if #items == 0 then
        mc.ui.status("GraphQL: nothing to offer there")
        return
    end
    rest_ui:call("variables_offer", { items = items })
end)

-- The variables the operation of the cursor must have and the window has not: asked of gqlls,
-- which knows their types, and shown there with empty values
local fill_asked = nil

-- An operation of the history to be shown with its variables: { path, key, name, variables }
local restoring = nil

-- Its variables in their window, in front, once the cursor is in it; they go
-- into the file of variables when they are sent or edited, not before
local function apply_restored()
    local r = restoring
    if r == nil or followed.path ~= r.path or followed.key ~= r.key then
        return
    end
    restoring = nil
    followed.shown, followed.pending, followed.unkept = r.variables, r.variables ~= "", false
    rest_ui:call("variables", { operation = r.name, text = r.variables, show = true, front = true })
end

local function fill_variables(editor, path)
    local text, sel = editor:text(), editor:selection()
    local op = def_by_key(followed.parsed, followed.key)
    if op == nil or followed.unkept or text == nil or sel == nil or sel.cursor == nil
        or not text:sub(op.s, op.e):find("$", 1, true) then
        return
    end
    local r = lsp:call("request", { path = path, method = "gqlls/variablesFill", params = {
        text = text, offset = sel.cursor.offset, variables = followed.shown,
    } })
    fill_asked = r ~= nil and r.id ~= 0
        and { id = r.id, path = path, key = followed.key, shown = followed.shown } or nil
end

lsp:on("response", function(args)
    local asked = fill_asked
    if asked == nil or args.id ~= asked.id then
        return
    end
    fill_asked = nil
    local roots = args.error == nil and jsonparse.parse(args.json or "null") or nil
    local answer = roots ~= nil and roots[1] ~= nil and checks.value_of(roots[1]) or nil
    local new = type(answer) == "table" and answer.variables or nil
    -- the window has changed meanwhile: nothing
    if type(new) ~= "string" or asked.path ~= followed.path or asked.key ~= followed.key
        or asked.shown ~= followed.shown then
        return
    end
    local op = def_by_key(followed.parsed, followed.key)
    if op == nil then
        return
    end
    followed.shown, followed.pending = new, true
    rest_ui:call("variables", { operation = op.kind .. " " .. (op.name or "(anonymous)"), text = new })
end)

mc.on("editor.cursor", function(ev)
    if is_graphql_file(ev.path) and ev.editor ~= nil then
        follow_cursor(ev.editor, ev.path)
        apply_restored()
        fill_variables(ev.editor, ev.path)
    end
end)

-- A variable defined by a completion, the cursor in the selection: the line of the cursor is the
-- same.  The name and the definitions of an operation being typed wait till the cursor leaves them
mc.on("editor.change", function(ev)
    if not is_graphql_file(ev.path) or ev.editor == nil or ev.path ~= followed.path then
        return
    end
    local text, sel = ev.editor:text(), ev.editor:selection()
    local parsed = text ~= nil and gqlfile.parse(text) or nil
    if parsed == nil or sel == nil or sel.cursor == nil then
        return
    end
    ui.follow_text(ev.path, text, parsed)
    local op = gqlfile.at(parsed, sel.cursor.offset + 1)
    if op ~= nil then
        ui.select_definition(ev.path, parsed, op)
    end
    if op == nil or not text:sub(op.s, sel.cursor.offset):find("{", 1, true) then
        return
    end
    follow_cursor(ev.editor, ev.path)
    fill_variables(ev.editor, ev.path)
end)

mc.on("editor.save", function(ev)
    if is_graphql_file(ev.path) or is_http_file(ev.path) then
        ui.follow_text(ev.path, nil)
        ui.reload()
        followed.def = nil
    end
end)

------------------------------------------------------------------------
-- A run of the requests of a file

local function show_report()
    local lines = {}
    local passed, failed, errors = 0, 0, 0
    for _, r in ipairs(run.results) do
        local verdicts_failed = 0
        for _, v in ipairs(r.verdicts or {}) do
            if not v.ok then
                verdicts_failed = verdicts_failed + 1
            end
        end
        local state
        if r.error ~= nil then
            state = "ERROR"
            errors = errors + 1
        elseif verdicts_failed > 0 then
            state = "FAIL "
            failed = failed + 1
        else
            state = "ok   "
            passed = passed + 1
        end
        lines[#lines + 1] = string.format("%s line %d: %s%s", state, r.line, r.label,
            r.status ~= nil and string.format("  -> %d, %d ms", r.status, r.ms) or "")
        if r.error ~= nil then
            lines[#lines + 1] = "        " .. r.error
        end
        for _, v in ipairs(r.verdicts or {}) do
            if not v.ok then
                lines[#lines + 1] = string.format("        line %d: %s  (%s)", v.line, v.text,
                    tostring(v.why))
            end
        end
    end
    last_run = { path = run.path, results = run.results, stamp = os.date("!%Y-%m-%dT%H:%M:%S") }
    table.insert(lines, 1, string.format("%s: %d requests, %d passed, %d failed, %d not sent or not answered",
        run.path or "", #run.results, passed, failed, errors))
    table.insert(lines, 2, "")
    local text = table.concat(lines, "\n") .. "\n"
    local title = string.format("Run: %d passed, %d failed", passed, failed + errors)
    if report ~= nil and viewer:call("set_text", { id = report, text = text }) ~= nil then
        viewer:call("set_title", { id = report, title = title })
        viewer:call("show", { id = report, focus = false })
    else
        local r = viewer:call("open", { title = title, text = text, place = "bottom", size = 30,
                                        focus = false })
        report = r ~= nil and r.id or nil
    end
    mc.ui.status(TITLE .. ": " .. title)
end

-- The next request of the run, or its report when there is none
local function run_next()
    while #run.queue > 0 do
        local request = table.remove(run.queue, 1)
        local code = run.scripts[request]
        local started, err, extra
        if code ~= nil then
            extra, err = load_scripts(code)
        end
        if err == nil then
            started, err = start(run.file, request, run.dir, run.path, extra)
        end
        if started ~= nil then
            current = started
            mc.ui.status(string.format("%s: %s    %d to go, F5 stops", TITLE, started.label, #run.queue))
            return
        end
        run.results[#run.results + 1] = { line = request.line,
            label = request.method .. " " .. request.url, error = err or "not sent" }
        if err == nil then
            -- the user gave no value: the run stops there
            run.queue = {}
        end
    end
    show_report()
    run = nil
end

------------------------------------------------------------------------

-- What has come of the subscription s: the socket open, or texts
local function live_received(s)
    local live = s.live
    local r = http:call("receive", { session = session, id = s.id })
    if r == nil then
        return
    end
    if r.opened and not s.greeted then
        s.greeted = true
        http:call("send", { session = session, id = s.id, text = live.says.init })
    end
    -- those the plugin had no room for came too
    live.count = live.count + (r.dropped or 0)
    local last
    for _, text in ipairs(r.messages or {}) do
        local answer, brought = gqllive.received(live, clean(text) or "")
        if answer ~= nil then
            http:call("send", { session = session, id = s.id, text = answer })
        end
        if brought ~= nil and brought.event ~= nil then
            last = brought.event
        elseif brought ~= nil then
            -- the query is refused: its errors have their places in the file
            show_errors(placed_errors(s, { errors = brought.errors }))
            live_errors = s
        end
    end
    -- the values of the last are offered for the filters, as those of a response
    if last ~= nil then
        lsp:call("request", { path = s.path, method = "gqlls/responseValues",
                              params = { query = s.graphql.sent.query, body = last } })
    end
    -- the server has ended it, and may keep the socket: ours to close
    if gqllive.over(live) then
        disconnect(s)
    end
    ui.show_live(feed)
end

http:on("message", function(args)
    if lives[args.id] ~= nil then
        live_received(lives[args.id])
    end
end)

-- A second of an open socket has gone: the time on the frame, there for one alone
http:on("tick", function(args)
    if lives[args.id] ~= nil and #feed.open == 1 then
        ui.show_live_status(feed)
    end
end)

-- The socket of a subscription has closed
local function live_finished(s)
    -- the last texts, when their signal comes with the end
    live_received(s)
    lives[s.id] = nil
    local live = s.live
    local result = http:call("result", { session = session, id = s.id })
        or { state = "error", error = "no result" }
    release(s.id)
    if result.state == "cancelled" then
        gqllive.finish(live, "CLOSED", "disconnected")
    elseif result.state == "complete" then
        gqllive.finish(live, "COMPLETED", "closed by the server")
    else
        gqllive.finish(live, "ERROR", result.error or result.error_kind or "?")
    end
    history_add { os.date("%Y-%m-%d %H:%M:%S"), live.state:lower(),
        tostring(math.floor((result.total_ms or 0) + 0.5)) .. "ms",
        s.request.method, without_query(s.display.url),
        (s.path or "") .. ":" .. s.request.line, live.state, s.graphql.kind,
        s.graphql.operation, history_variables(s.graphql.variables) }
    ui.renew_history()
    ui.show_live(feed)
    if live_errors == s and errors_window ~= nil then
        viewer:call("set_footer", { id = errors_window, footer = gqllive.status(live) })
    end
    if current == nil and next(lives) == nil then
        mc.ui.status("")
    end
end

http:on("finished", function(args)
    if lives[args.id] ~= nil then
        live_finished(lives[args.id])
        return
    end
    if current == nil or args.id ~= current.id then
        -- an old one of ours, replaced by a newer; or of another script
        release(args.id)
        return
    end
    local done = current
    current = nil
    if done.schema ~= nil then
        local result = http:call("result", { session = session, id = done.id })
        local body = nil
        if result ~= nil and result.state ~= "cancelled" and (result.status or 0) > 0 then
            body = read_body(done.id, result.body_size)
        end
        release(done.id)
        mc.ui.status("")
        schema_response(done, result or { state = "error", error = "no result" }, body)
        return
    end
    if done.values ~= nil then
        local result = http:call("result", { session = session, id = done.id })
        local body = nil
        if result ~= nil and result.state ~= "cancelled" and (result.status or 0) > 0 then
            body = read_body(done.id, result.body_size)
        end
        release(done.id)
        mc.ui.status("")
        values_response(done, result or { state = "error", error = "no result" }, body)
        return
    end

    local result, err = http:call("result", { session = session, id = done.id })
    if result == nil then
        mc.ui.status(TITLE .. ": " .. tostring(err))
        release(done.id)
        if done.ui then
            ui.busy(false)
        end
        return
    end
    local body, body_err
    if result.state ~= "cancelled" and (result.status or 0) > 0 then
        body, body_err = read_body(done.id, result.body_size)
    end
    -- the post hook, then the checks of the file
    local verdicts = {}
    if done.hooks ~= nil and result.state == "complete" then
        verdicts = hooks.post(done.hooks, { status = result.status, headers = result.headers,
                                            body = body, ms = result.total_ms or 0 },
                              done.ctx, function(name, value) given[name] = value end)
    end
    for _, v in ipairs(judge(done.request, result, body)) do
        verdicts[#verdicts + 1] = v
    end
    -- a response of GraphQL with errors is no success, whatever its status
    local errs = nil
    if done.graphql ~= nil and result.state == "complete" then
        errs = graphql_errors(done, body)
        -- the values in it are offered for the filters: gqlls keeps them, in memory alone
        if body ~= nil and result.status < 400 then
            lsp:call("request", { path = done.path, method = "gqlls/responseValues",
                                  params = { query = done.graphql.sent.query, body = body } })
        end
        verdicts[#verdicts + 1] = { line = done.request.line, text = "GraphQL errors",
                                    ok = errs == nil or #errs == 0,
                                    why = errs ~= nil and (#errs .. " in the response") or nil }
    end
    local entry = { os.date("%Y-%m-%d %H:%M:%S"),
        result.state == "complete" and tostring(result.status) or result.state,
        tostring(math.floor((result.total_ms or 0) + 0.5)) .. "ms",
        done.request.method, without_query(done.display.url),
        (done.path or "") .. ":" .. done.request.line }
    if done.graphql ~= nil then
        -- what tells one request of GraphQL from another, and brings it back: the variables as they
        -- were written, {{secret:NAME}} for a secret
        entry[#entry + 1] = result.state == "complete"
            and ui.outcome(result.status, errs ~= nil and #errs or 0) or result.state:upper()
        entry[#entry + 1] = done.graphql.kind
        entry[#entry + 1] = done.graphql.operation
        entry[#entry + 1] = history_variables(done.graphql.variables)
    end
    history_add(entry)

    -- the response before goes: one is kept, for the window and to be saved
    if shown ~= nil then
        release(shown.id)
    end
    shown = { id = done.id, label = done.label, dir = done.dir, result = result,
              errors = errs ~= nil and #errs or 0, body = body, error = body_err, verdicts = verdicts,
              masked = done.display.url:find("{{", 1, true) ~= nil }
    -- the windows of the REST client show it, when the request is theirs
    if done.ui then
        ui.show_response(shown)
        ui.busy(false)
    else
        render()
    end
    if done.graphql ~= nil then
        show_errors(errs)
        if errors_window ~= nil then
            viewer:call("set_footer", { id = errors_window, footer = ui.status(shown) })
        end
    end

    if run ~= nil then
        run.results[#run.results + 1] = {
            line = done.request.line, label = done.label, verdicts = verdicts,
            status = result.state == "complete" and result.status or nil,
            ms = math.floor((result.total_ms or 0) + 0.5),
            error = result.state ~= "complete"
                and string.format("%s: %s", result.error_kind or result.state, result.error or "")
                or nil,
        }
        if result.state == "cancelled" then
            run.queue = {}
        end
        run_next()
    else
        mc.ui.status("")
    end
end)

viewer:on("closed", function(args)
    if args.id == sdl_window then
        sdl_window = nil
    elseif args.id == window then
        window = nil
    elseif args.id == report then
        report = nil
    elseif args.id == errors_window then
        errors_window = nil
        listed = {}
    end
end)

-- Enter on a row of the history: the cursor in the operation, its variables
-- of then in their window
local function restore_request(entry)
    if entry == nil then
        mc.ui.message(TITLE, "Only a request of GraphQL is brought back from the history")
        return
    end
    local name = entry.name ~= "" and entry.name or "(anonymous)"
    local text = followed.path == entry.path and followed.editor ~= nil and followed.editor:text()
        or read_text(entry.path)
    local parsed = text ~= nil and gqlfile.parse(text) or nil
    local op = nil
    for _, d in ipairs(parsed ~= nil and parsed.defs or {}) do
        if d.kind == entry.kind and (d.name or "") == entry.name then
            op = op or d
        end
    end
    if op == nil then
        mc.ui.message(TITLE, string.format("There is no %s %s in %s any more", entry.kind, name,
            (entry.path or "?"):match("[^/]*$")))
        return
    end
    restoring = { path = entry.path, key = def_key(parsed, op), name = entry.kind .. " " .. name,
                  variables = entry.variables }
    rest_ui:call("show_file", { path = entry.path, line = op.line, column = op.col })
    -- the file in front already: no event of its cursor may come
    local editor = mc.editor.current()
    if editor ~= nil and editor:path() == entry.path then
        follow_cursor(editor, entry.path)
        apply_restored()
    end
end

-- Enter or a double click on an error: its place in its file
viewer:on("activate", function(args)
    if ui.is_history(args.id) then
        restore_request(history_shown[(args.line or 0) + 1])
        return
    end
    if errors_window == nil or args.id ~= errors_window then
        return
    end
    local place = listed[(args.line or 0) + 1]
    if place == nil then
        mc.ui.status(TITLE .. ": the error has no place in the files")
        return
    end
    -- the definition where it is now: the file may have changed since it went
    local line = place.line
    local editor = mc.editor.current()
    local text = (editor ~= nil and editor:path() == place.path) and editor:text()
        or read_text(place.path)
    local piece = place.piece
    local at = text ~= nil and text:find(piece.text, 1, true) or nil
    if at ~= nil then
        line = select(1, place_of(text, at)) + (place.line - piece.line)
    else
        mc.ui.status(TITLE .. ": the request has changed since it was sent")
    end
    rest_ui:call("show_file", { path = place.path, line = line, column = place.column })
end)

mc.on("startup", function(ev)
    if ev.data_dir ~= nil then
        history_file = ev.data_dir .. "/rest-history"
        trust_file = ev.data_dir .. "/rest-trust"
    end
end)

mc.on("shutdown", function()
    if session ~= nil then
        http:call("close_session", { session = session })
        session = nil
    end
end)

-- The name of a file for the body: of Content-Disposition, else of the
-- last part of the URL, else response.bin.
local function file_name_of(result, label)
    local disposition = header_of(result, "content-disposition") or ""
    local name = disposition:match('filename="([^"/]+)"') or disposition:match("filename=([^;/%s]+)")
    if name == nil then
        local url_path = (label:match("^%S+%s+(%S+)") or ""):gsub("[?#].*$", "")
        name = url_path:match("/([^/]+)$")
    end
    if name == nil or name == "" or name == "." or name == ".." then
        name = "response.bin"
    end
    return name
end

local function save_response()
    if shown == nil or shown.result.state == "cancelled" or (shown.result.status or 0) == 0 then
        mc.ui.message(TITLE, "No response to save")
        return
    end
    local dir = shown.dir or os.getenv("HOME") or "/"
    local r = mc.ui.dialog {
        title = "Save the response",
        width = 70,
        controls = {
            { type = "label", text = string.format("The body, %d bytes as they came, into:",
                shown.result.body_size) },
            { id = "path", type = "input", value = dir .. "/" .. file_name_of(shown.result, shown.label),
              expand_x = true, history = "rest-save", completion = { "files" },
              complete_on_tab = true },
            { type = "hbox", expand_x = true, controls = {
                { type = "spacer", expand_x = true },
                { id = "save", type = "button", label = "&Save", default = true },
                { id = "cancel", type = "button", label = "&Cancel", cancel = true },
            } },
        },
    }
    if r == nil or r.button ~= "save" or r.values.path == "" then
        return
    end
    local path = r.values.path
    if path:sub(1, 1) ~= "/" then
        path = dir .. "/" .. path
    end
    local saved, err = http:call("save_body", { session = session, id = shown.id, target = path })
    if saved == nil and tostring(err):match("^exists") then
        local again = mc.ui.dialog {
            title = "Save the response",
            controls = {
                { type = "label", text = path .. " is there. Overwrite it?" },
                { type = "hbox", expand_x = true, controls = {
                    { type = "spacer", expand_x = true },
                    { id = "yes", type = "button", label = "&Overwrite" },
                    { id = "no", type = "button", label = "&Cancel", default = true, cancel = true },
                } },
            },
        }
        if again == nil or again.button ~= "yes" then
            return
        end
        saved, err = http:call("save_body", {
            session = session, id = shown.id, target = path, overwrite = true,
        })
    end
    if saved == nil then
        mc.ui.message(TITLE, tostring(err))
        return
    end
    mc.ui.status(string.format("%s: %d bytes into %s", TITLE, saved.bytes, path))
end

-- A path asked of the user, from @value; nil when the user does not give one
local function ask_path(title, text, value)
    local r = mc.ui.dialog {
        title = title,
        width = 70,
        controls = {
            { type = "label", text = text },
            { id = "path", type = "input", value = value, expand_x = true, history = "rest-files",
              completion = { "files" }, complete_on_tab = true },
            { type = "hbox", expand_x = true, controls = {
                { type = "spacer", expand_x = true },
                { id = "ok", type = "button", label = "&OK", default = true },
                { id = "cancel", type = "button", label = "&Cancel", cancel = true },
            } },
        },
    }
    if r == nil or r.button ~= "ok" or r.values.path == "" then
        return nil
    end
    return r.values.path
end

-- A path the user typed, from the directory of the .http file when it is relative
local function in_dir(dir, path)
    if path == nil or path:sub(1, 1) == "/" then
        return path
    end
    return dir .. "/" .. path
end

-- Whether a file may be written: not there, or the user lets it be replaced
local function may_write(path)
    local f = io.open(path, "rb")
    if f == nil then
        return true
    end
    f:close()
    local r = mc.ui.dialog {
        title = TITLE,
        controls = {
            { type = "label", text = path .. " is there. Overwrite it?" },
            { type = "hbox", expand_x = true, controls = {
                { type = "spacer", expand_x = true },
                { id = "yes", type = "button", label = "&Overwrite" },
                { id = "no", type = "button", label = "&Cancel", default = true, cancel = true },
            } },
        },
    }
    return r ~= nil and r.button == "yes"
end

local function write_file(path, text)
    local f, err = io.open(path, "wb")
    if f == nil then
        return nil, err
    end
    local ok, werr = f:write(text)
    f:close()
    if not ok then
        return nil, werr
    end
    return true
end

-- A collection of another client made into a .http file beside it
local function import(kind, editor)
    local dir = dir_of(editor ~= nil and editor:path() or nil)
    local source = in_dir(dir, ask_path("Import " .. kind, "The file of the " .. kind .. ", in JSON:",
        dir .. "/"))
    if source == nil then
        return
    end
    local text = read_text(source)
    if text == nil then
        mc.ui.message(TITLE, "Cannot read " .. source)
        return
    end
    local result, err
    if kind == "Postman collection" then
        result, err = importers.postman(text)
    else
        result, err = importers.openapi(text)
    end
    if result == nil then
        mc.ui.message(TITLE, source .. ": " .. err)
        return
    end
    local target = source:gsub("%.[Jj][Ss][Oo][Nn]$", "") .. ".http"
    target = in_dir(dir, ask_path("Import " .. kind, string.format("%d requests into:", result.count), target))
    if target == nil or not may_write(target) then
        return
    end
    local ok, werr = write_file(target, result.http)
    if not ok then
        mc.ui.message(TITLE, tostring(werr))
        return
    end
    local lines = { string.format("%s: %d requests into %s", source, result.count, target) }
    if result.scripts ~= nil then
        local scripts = target:gsub("%.http$", "") .. ".scripts.txt"
        if may_write(scripts) and write_file(scripts, result.scripts) then
            lines[#lines + 1] = "The scripts, never run here, kept as text in " .. scripts
        end
    end
    lines[#lines + 1] = ""
    if #result.report == 0 then
        lines[#lines + 1] = "Nothing was lost on the way."
    else
        lines[#lines + 1] = "What was not carried over:"
        for _, line in ipairs(result.report) do
            lines[#lines + 1] = "  " .. line
        end
    end
    viewer:call("open", { title = "Import: " .. kind, text = table.concat(lines, "\n") .. "\n",
                          place = "bottom", size = 30, focus = true })
end

local function save_junit(editor)
    if last_run == nil then
        mc.ui.message(TITLE, "No run of HTTP requests yet: HTTP > Run requests")
        return
    end
    local base = (last_run.path or (dir_of(editor ~= nil and editor:path() or nil) .. "/requests.http"))
        :gsub("%.http$", ""):gsub("%.rest$", "")
    local target = in_dir(dir_of(last_run.path), ask_path("Save HTTP run as JUnit",
        "The report of the last run, as JUnit, into:", base .. ".junit.xml"))
    if target == nil or not may_write(target) then
        return
    end
    local name = (last_run.path or "requests"):match("([^/]+)$")
    local ok, err = write_file(target, importers.junit(name, last_run.results, last_run.stamp))
    if not ok then
        mc.ui.message(TITLE, tostring(err))
        return
    end
    mc.ui.status(TITLE .. ": the report is in " .. target)
end

-- The hooks of the directory of the file shown, and trusted when the user says so
local function trust_hooks(editor)
    local dir = dir_of(editor ~= nil and editor:path() or nil)
    local f, err = hooks_file(dir)
    if f == nil then
        mc.ui.message(TITLE, err or ("No " .. hooks.FILE .. " beside the file"))
        return
    end
    if trust_file == nil then
        mc.ui.message(TITLE, "No place to keep what is trusted")
        return
    end
    local text = f.text
    viewer:call("open", { title = f.path, text = text, place = "right", size = 50, focus = false })
    local all = trusted()
    local was = all[f.real_dir] == f.hash
    local r = mc.ui.dialog {
        title = "Trust HTTP hooks",
        width = 70,
        controls = {
            { type = "label", text = f.path .. "," },
            { type = "label", text = "shown at the right, is code of Lua that runs with your rights" },
            { type = "label", text = "before and after every request of " .. f.real_dir .. "." },
            { type = "label", text = was and "It is trusted now." or "Trust it, as it is now?" },
            { type = "hbox", expand_x = true, controls = {
                { type = "spacer", expand_x = true },
                { id = "trust", type = "button", label = "&Trust" },
                { id = "stop", type = "button", label = "&Stop trusting" },
                { id = "cancel", type = "button", label = "&Cancel", default = true, cancel = true },
            } },
        },
    }
    if r == nil or r.button == "cancel" then
        return
    end
    all[f.real_dir] = r.button == "trust" and f.hash or nil
    local ok, werr = write_file(trust_file, hooks.format_trust(all))
    if not ok then
        mc.ui.message(TITLE, tostring(werr))
        return
    end
    mc.ui.status(TITLE .. ": " .. f.path .. (r.button == "trust" and " is trusted" or " is not trusted"))
end

-- The editor of a .http file, or nil; a key elsewhere is the editor's own.

------------------------------------------------------------------------
-- The commands

local history_window = nil  -- of the viewer, without the windows of the client

local function show_history()
    if ui.show_history() then
        return
    end
    local text = history_file ~= nil and read_text(history_file) or nil
    if text == nil or text == "" then
        mc.ui.message(TITLE, "No request in the history yet")
        return
    end
    local lines = {}
    for line in text:gmatch("[^\n]+") do
        table.insert(lines, 1, (line:gsub("\t", "  ")))
    end
    local shown_text = table.concat(lines, "\n") .. "\n"
    if history_window ~= nil
        and viewer:call("set_text", { id = history_window, text = shown_text }) ~= nil then
        viewer:call("show", { id = history_window, focus = true })
        return
    end
    local r = viewer:call("open", { title = "HTTP history", text = shown_text, place = "bottom",
                                    size = 40, focus = true })
    history_window = r ~= nil and r.id or nil
end

local function choose_environment(editor, in_dir)
    local dir = in_dir or dir_of(editor ~= nil and editor:path() or nil)
    local envs, err = environments_of(dir)
    if envs == nil then
        mc.ui.message(TITLE, err)
        return
    end
    -- the ids of the options are e0 for none, e1... for the names
    local options = { { id = "e0", label = "None: the variables of the file only" } }
    local names = {}
    for name in pairs(envs) do
        names[#names + 1] = name
    end
    table.sort(names)
    local chosen = "e0"
    for i, name in ipairs(names) do
        options[#options + 1] = { id = "e" .. i, label = name }
        if name == environment then
            chosen = "e" .. i
        end
    end
    if #names == 0 then
        mc.ui.message(TITLE, "No http-client.env.json beside the file")
        return
    end
    local r = mc.ui.dialog {
        title = "HTTP environment",
        width = 50,
        controls = {
            { id = "env", type = "select", label = "Environment:", value = chosen,
              options = options },
            { type = "hbox", expand_x = true, controls = {
                { type = "spacer", expand_x = true },
                { id = "ok", type = "button", label = "&OK", default = true },
                { id = "cancel", type = "button", label = "&Cancel", cancel = true },
            } },
        },
    }
    if r == nil or r.button ~= "ok" then
        return
    end
    environment = names[tonumber(r.values.env:sub(2)) or 0]
    environment_dir = environment ~= nil and dir or nil
    local path = editor ~= nil and editor:path() or nil
    if is_graphql_file(path) then
        -- another server, other values
        lsp:call("notify", { path = path, method = "gqlls/forgetValues", params = {} })
    end
    mc.ui.status(TITLE .. ": environment " .. (environment or "none"))
    -- the collections show it, with its values
    ui.reload()
end

-- The editor of a .http file, or nil; a key elsewhere is the editor's own.
local function http_editor(ev)
    local editor = ev.editor or mc.editor.current()
    local path = editor ~= nil and editor:path() or nil
    if not is_http_file(path) then
        return nil
    end
    return editor
end

local function graphql_editor(ev)
    local editor = ev.editor or mc.editor.current()
    local path = editor ~= nil and editor:path() or nil
    if not is_graphql_file(path) then
        return nil
    end
    return editor
end

local function cancel_current()
    if run ~= nil then
        run.queue = {}
    end
    local r = http:call("cancel", { session = session, id = current.id })
    if r ~= nil and r.accepted then
        mc.ui.status(TITLE .. ": cancelling")
    end
end

mc.macro {
    id = "send-request",
    area = "editor",
    key = "F5",
    priority = 60,
    description = "Send the HTTP request, or the GraphQL operation, under the cursor; F5 again cancels it",
    menu = { path = "HTTP", label = "Send request", position = 900 },
    action = function(ev)
        local editor = http_editor(ev)
        local graphql = editor == nil and graphql_editor(ev) or nil
        -- in the windows of the REST client F5 is theirs
        if (editor == nil and graphql == nil) or ui.focused() then
            return mc.PASS
        end
        if graphql ~= nil and close_live(graphql) then
            return mc.CONSUME
        end
        if current ~= nil then
            cancel_current()
            return mc.CONSUME
        end
        if graphql ~= nil then
            send_graphql(graphql)
        else
            send(editor)
        end
        return mc.CONSUME
    end,
}

mc.macro {
    id = "run-requests",
    area = "editor",
    description = "Send the HTTP requests of the file one after the other, and check them",
    menu = { path = "HTTP", label = "Run requests", position = 901 },
    action = function(ev)
        local editor = http_editor(ev)
        if editor == nil then
            mc.ui.message(TITLE, "Not a .http file")
            return mc.CONSUME
        end
        if current ~= nil then
            cancel_current()
            return mc.CONSUME
        end
        local file = read_file_of(editor)
        if file == nil then
            return mc.CONSUME
        end
        local queue, scripts, codes = {}, {}, {}
        local path = editor:path()
        local lines = httpfile.lines(editor:text() or "")
        for _, request in ipairs(file.requests) do
            queue[#queue + 1] = request
            local code, cerr = script_code(path, request, httpfile.scripts(lines, request))
            if cerr ~= nil then
                mc.ui.message(TITLE, cerr)
                return mc.CONSUME
            end
            if code ~= nil then
                scripts[request] = code
                codes[#codes + 1] = code
            end
        end
        -- asked before the first request goes, not in the middle of the run
        local ok, terr = trust_scripts(codes)
        if not ok then
            mc.ui.message(TITLE, terr)
            return mc.CONSUME
        end
        run = { queue = queue, file = file, dir = dir_of(path), path = path, results = {},
                scripts = scripts }
        run_next()
        return mc.CONSUME
    end,
}

-- The response formatted, raw, its head only, in turn
local function next_view()
    if shown == nil then
        mc.ui.status(TITLE .. ": no response yet")
        return
    end
    view = view % #VIEWS + 1
    render()
    mc.ui.status(TITLE .. ": " .. VIEWS[view])
end

mc.macro {
    id = "response-view",
    area = "editor",
    key = "F15",  -- Shift-F5, as the editor names it
    priority = 60,
    description = "Show the HTTP response formatted, raw or its head only",
    menu = { path = "HTTP", label = "Response view", position = 902 },
    action = function(ev)
        if http_editor(ev) == nil and graphql_editor(ev) == nil and ev.key ~= nil then
            return mc.PASS
        end
        next_view()
        return mc.CONSUME
    end,
}

mc.macro {
    id = "save-response",
    area = "editor",
    description = "Save the body of the HTTP response into a file",
    menu = { path = "HTTP", label = "Save response...", position = 903 },
    action = function()
        save_response()
        return mc.CONSUME
    end,
}

mc.macro {
    id = "choose-environment",
    area = "editor",
    description = "Choose the environment of the HTTP requests, of http-client.env.json",
    menu = { path = "HTTP", label = "Environment...", position = 904 },
    action = function(ev)
        choose_environment(ev.editor or mc.editor.current())
        return mc.CONSUME
    end,
}

mc.macro {
    id = "show-history",
    area = "editor",
    description = "Show the HTTP requests sent: no bodies, no queries, no secrets",
    menu = { path = "HTTP", label = "History", position = 905 },
    action = function()
        show_history()
        return mc.CONSUME
    end,
}

mc.macro {
    id = "clear-history",
    area = "editor",
    description = "Clear the history of the HTTP requests",
    menu = { path = "HTTP", label = "Clear history", position = 906 },
    action = function()
        if history_file ~= nil then
            local f = io.open(history_file, "w")
            if f ~= nil then
                f:close()
            end
        end
        mc.ui.status(TITLE .. ": the history is cleared")
        return mc.CONSUME
    end,
}

mc.macro {
    id = "save-junit",
    area = "editor",
    description = "Save the report of the last run of HTTP requests as JUnit",
    menu = { path = "HTTP", label = "Save run as JUnit...", position = 908 },
    action = function(ev)
        save_junit(ev.editor or mc.editor.current())
        return mc.CONSUME
    end,
}

mc.macro {
    id = "import-postman",
    area = "editor",
    description = "Make a .http file of a collection of Postman",
    menu = { path = "HTTP", label = "Import Postman collection...", position = 909 },
    action = function(ev)
        import("Postman collection", ev.editor or mc.editor.current())
        return mc.CONSUME
    end,
}

mc.macro {
    id = "import-openapi",
    area = "editor",
    description = "Make a .http file of a description of OpenAPI 3, in JSON",
    menu = { path = "HTTP", label = "Import OpenAPI description...", position = 910 },
    action = function(ev)
        import("OpenAPI description", ev.editor or mc.editor.current())
        return mc.CONSUME
    end,
}

mc.macro {
    id = "trust-hooks",
    area = "editor",
    description = "Read the hooks of Lua beside the .http file, and trust them or not",
    menu = { path = "HTTP", label = "Trust hooks...", position = 911 },
    action = function(ev)
        trust_hooks(ev.editor or mc.editor.current())
        return mc.CONSUME
    end,
}

mc.macro {
    id = "forget-values",
    area = "editor",
    description = "Forget the values typed and given on, and the cookies, of HTTP requests",
    menu = { path = "HTTP", label = "Forget values and cookies", position = 907 },
    action = function()
        values = {}
        given = {}
        allowed = {}
        if session ~= nil then
            http:call("clear_cookies", { session = session })
        end
        mc.ui.status(TITLE .. ": the values typed and the cookies are forgotten")
        return mc.CONSUME
    end,
}

------------------------------------------------------------------------
-- The schema of GraphQL
--
-- Kept in $XDG_CACHE_HOME/bluerig/graphql/<project>/<key>.json, the JSON of
-- the introspection as it came, <project> the first bytes of the SHA-256 of
-- the directory of the file, <key> those of the SHA-256 of a random salt
-- of the user's alone, the endpoint without its query and its user, the
-- environment and the values of the headers of authorization: a server
-- that gives another schema to another token has a file for each, and no
-- token can be read back from a name.  <key>.meta tells, with no value of a
-- header, where it came from.  .graphqlrc.yml there names the schema last
-- read for the language server.

-- A message of GraphQL, its lines cut at the words to fit the screen: what
-- a server says comes as one long line
local function graphql_message(text)
    local width = 70
    local out = {}
    for paragraph in (tostring(text) .. "\n"):gmatch("(.-)\n") do
        local line = ""
        for word in paragraph:gmatch("%S+") do
            if line ~= "" and #line + 1 + #word > width then
                out[#out + 1] = line
                line = word
            else
                line = line == "" and word or (line .. " " .. word)
            end
        end
        out[#out + 1] = line
    end
    mc.ui.message("GraphQL", table.concat(out, "\n"))
end

local SCHEMA_SALT = "salt"
local schema_state = nil  -- { schema, editor, path, dir, title }: the one in the window Schema
local type_edit_asked = nil  -- the id of the request of gqlls/typeEdit going
local type_at_asked = nil    -- the id of the last request of gqlls/typeAt

local function cache_root()
    local base = os.getenv("XDG_CACHE_HOME")
    if base == nil or base == "" then
        base = (os.getenv("HOME") or "/tmp") .. "/.cache"
    end
    return base .. "/bluerig/graphql"
end

local function sha256(data)
    local r = http:call("file_hash", { data = data })
    return r ~= nil and r.sha256 or nil
end

-- A directory of the user's alone, made when it is not there
local function private_dir(path)
    local r = mc.process.run {
        command = "mkdir -p -m 700 '" .. path:gsub("'", "'\\''") .. "' && chmod 700 '"
            .. path:gsub("'", "'\\''") .. "'",
    }
    return r ~= nil and r.exit_code == 0
end

-- A file written whole or not at all, the user's alone: a file beside it,
-- then renamed over it
local function write_atomic(path, text)
    local tmp = path .. ".tmp" .. tostring(os.time())
    local ok, err = http:call("write_private", { path = tmp, data = text })
    if ok == nil then
        os.remove(tmp)
        return nil, tostring(err)
    end
    local renamed, rerr = os.rename(tmp, path)
    if not renamed then
        os.remove(tmp)
        return nil, tostring(rerr)
    end
    return true
end

-- The salt of the keys, made the first time: random bytes, as hex
local function schema_salt(root)
    local path = root .. "/" .. SCHEMA_SALT
    local salt = read_text(path)
    if salt ~= nil and #salt >= 32 then
        return salt
    end
    local f = io.open("/dev/urandom", "rb")
    if f == nil then
        return nil
    end
    local bytes = f:read(32)
    f:close()
    salt = bytes:gsub(".", function(c) return string.format("%02x", c:byte()) end)
    if not write_atomic(path, salt) then
        return nil
    end
    return salt
end

-- The directory of the schemas of the project of the file path, made, and
-- the project: the root and the cache of the language server of the file
-- when it has one, so that it reads the schema; else the directory of the
-- file, named the same way
local function schema_dir(path)
    local root = cache_root()
    local served = lsp:call("root", { path = path })
    if served ~= nil and served.cache_dir ~= nil and served.backend == "graphql" then
        if not private_dir(served.cache_dir) then
            return nil
        end
        return served.cache_dir, root, served.root
    end
    local dir = dir_of(path)
    local hash = sha256(dir)
    if hash == nil or not private_dir(root .. "/" .. hash:sub(1, 16)) then
        return nil
    end
    return root .. "/" .. hash:sub(1, 16), root, dir
end

-- The values of a request ready to go that make its schema its own: the
-- URL without query and user, the headers of authorization
local function schema_key(salt, spec, env)
    local url = (spec.url or ""):gsub("[?#].*$", ""):gsub("^(%a[%w+.-]*://)[^@/]*@", "%1")
    local auth = {}
    for _, h in ipairs(spec.headers or {}) do
        local name = h.name:lower()
        if name == "authorization" or name == "cookie" or name:match("key") or name:match("token") then
            auth[#auth + 1] = name .. "=" .. h.value
        end
    end
    if spec.auth ~= nil then
        auth[#auth + 1] = tostring(spec.auth.user) .. ":" .. tostring(spec.auth.password)
    end
    table.sort(auth)
    local hash = sha256(salt .. "\n" .. url .. "\n" .. (env or "") .. "\n" .. table.concat(auth, "\n"))
    return hash ~= nil and hash:sub(1, 24) or nil, url
end

-- The request of the introspection of the file of editor: the file and the
-- request for start(), its directory, the file read; nil and why
local function introspection_of(editor, full)
    local path = editor:path()
    local text = editor:text()
    local parsed, perr = gqlfile.parse(text or "")
    if parsed == nil then
        return nil, string.format("Line %d: %s", perr.line, perr.message)
    end
    local op = { name = "IntrospectionQuery", line = 1, last = 1 }
    local file, request = gqlfile.request(parsed.head, op, { query = gqlschema.query(full) })
    if file == nil then
        return nil, request
    end
    request.environment = parsed.head.env
    return file, request, dir_of(path), parsed
end

-- The title of the window Schema
local function schema_title(schema)
    -- the number of types: the title has the width of the column at the right
    return string.format("Schema (%d)", #schema.names)
end

-- The schema in the window Schema, for the file of editor; when it was read,
-- of its .meta at where, in the status line
local function show_schema(schema, editor, url, where)
    schema_state = { schema = schema, editor = editor, path = editor:path(),
                     dir = dir_of(editor:path()), title = schema_title(schema) }
    rest_ui:call("set_schema", { rows = gqlschema.rows(schema), title = schema_state.title })
    rest_ui:call("show_schema", {})
    local meta = where ~= nil and read_text(where.dir .. "/" .. where.key .. ".meta") or ""
    local y, mo, d, hm = meta:match("read (%d+)%-(%d+)%-(%d+) (%d+:%d+)")
    mc.ui.indicator {
        id = "graphql-schema",
        area = "editor",
        -- the indicators have 24 columns at most: the number of types is in the window Schema
        text = "schema " .. (y ~= nil and (d .. "." .. mo .. " " .. hm) or "?"),
        priority = 10,
    }
end

-- The JSON of an introspection read: kept for its key when it is fresh, from
-- the server or a file, and named to the language server; the schema, nil
-- and why
local function keep_schema(value_text, where, fresh)
    local roots = jsonparse.parse(value_text)
    if roots == nil or roots[1] == nil then
        return nil, "The schema is no JSON"
    end
    local schema, why = gqlschema.read(checks.value_of(roots[1]))
    if schema == nil then
        return nil, "No schema in the response: " .. why
    end
    if fresh then
        local ok, err = write_atomic(where.dir .. "/" .. where.key .. ".json", value_text)
        if not ok then
            return nil, "The schema is not kept: " .. err
        end
        write_atomic(where.dir .. "/" .. where.key .. ".meta", table.concat({
            "read " .. os.date("%Y-%m-%d %H:%M:%S"),
            "from " .. where.url,
            "environment " .. (where.env or "-"),
            "project " .. where.project, "",
        }, "\n"))
    end
    -- the language server of the project reads the schema read last: gqlls from schema.json,
    -- told to read it again; graphql-lsp by .graphqlrc.yml, once it starts again
    local current = where.dir .. "/schema.json"
    if read_text(current) ~= value_text then
        write_atomic(current, value_text)
        fresh = true
    end
    local config = table.concat({
        "schema: " .. where.dir .. "/" .. where.key .. ".json",
        'documents: "' .. where.project .. '/**/*.{graphql,gql}"', "",
    }, "\n")
    local config_path = where.dir .. "/.graphqlrc.yml"
    if read_text(config_path) ~= config then
        write_atomic(config_path, config)
        fresh = true
    end
    if fresh then
        local told = lsp:call("notify", { path = where.path, method = "gqlls/reloadSchema",
                                          params = { schema = current } })
        if told == nil or told.sent ~= true then
            lsp:call("restart", { path = where.path })
        end
    end
    return schema
end

-- Where the schema of the file of editor is kept, the request ready to
-- go: { dir, key, url, env, project }; nil and why
local function schema_place(editor, file, request, dir, path)
    local spec, display = prepare(file, request, dir, path)
    if spec == nil then
        return nil, display
    end
    local sdir, root, project = schema_dir(path)
    local salt = sdir ~= nil and private_dir(root) and schema_salt(root) or nil
    if salt == nil then
        return nil, "No place for the schema in " .. cache_root()
    end
    local env = environment or request.environment
    local key, url = schema_key(salt, spec, env)
    if key == nil then
        return nil, "No key for the schema"
    end
    return { dir = sdir, key = key, url = url, env = env, project = project, path = path }
end

-- Get the schema from the server of the file of editor: asked first, then
-- sent; the response is read by the end of the request
local function update_schema(editor, full)
    if current ~= nil then
        graphql_message("A request is going: F5 cancels it")
        return
    end
    local file, request, dir = introspection_of(editor, full ~= false)
    if file == nil then
        graphql_message(request)
        return
    end
    local path = editor:path()
    local where, why = schema_place(editor, file, request, dir, path)
    if where == nil then
        if why ~= nil then
            graphql_message(why)
        end
        return
    end
    if full ~= false then
        local names = {}
        for _, h in ipairs(request.headers) do
            names[#names + 1] = h.name
        end
        local r = mc.ui.dialog {
            title = "Update schema",
            width = 70,
            controls = {
                { type = "label", text = "Address:" },
                { type = "label", text = "  " .. where.url },
                { type = "label", text = "Headers: " .. table.concat(names, ", ") },
                { type = "label", text = "Environment: " .. (where.env or "none") },
                { type = "label", text = "Kept in: " .. where.dir },
                { type = "hbox", expand_x = true, controls = {
                    { type = "spacer", expand_x = true },
                    { id = "get", type = "button", label = "&Get", default = true },
                    { id = "file", type = "button", label = "From &file..." },
                    { id = "cancel", type = "button", label = "&Cancel", cancel = true },
                } },
            },
        }
        if r == nil or r.button == "cancel" then
            return
        end
        if r.button == "file" then
            local from = ask_path("Schema from a file", "The JSON of an introspection:",
                dir .. "/schema.json")
            if from == nil or from == "" then
                return
            end
            local text = read_text(from)
            if text == nil then
                graphql_message("Cannot read " .. from)
                return
            end
            local schema, kerr = keep_schema(text, where, true)
            if schema == nil then
                graphql_message(kerr)
                return
            end
            show_schema(schema, editor, where.url, where)
            return
        end
    end
    local started, err = start(file, request, dir, path)
    if started == nil then
        if err ~= nil then
            graphql_message(err)
        end
        return
    end
    started.schema = { where = where, editor = editor, full = full ~= false }
    current = started
    mc.ui.status("GraphQL: reading the schema of " .. where.url .. "    F5 cancels")
end

-- The response of an introspection: the schema kept and shown, or the
-- introspection again without the fields of 2021 when the server refuses them
schema_response = function(done, result, body)
    local s = done.schema
    if result.state ~= "complete" then
        graphql_message("The schema did not come: "
            .. (result.error or result.state or "?"))
        return
    end
    if body == nil or (result.status or 0) >= 400 and not (body or ""):find('"errors"', 1, true) then
        graphql_message(string.format("The schema did not come: HTTP %d", result.status or 0))
        return
    end
    if s.full and (body:find("specifiedByURL", 1, true) or body:find("isRepeatable", 1, true))
        and body:find('"errors"', 1, true) and not body:find('"__schema"', 1, true) then
        update_schema(s.editor, false)
        return
    end
    local schema, err = keep_schema(body, s.where, true)
    if schema == nil then
        graphql_message(err)
        return
    end
    -- the indicator of the schema tells it, the status line clear
    mc.ui.status("")
    show_schema(schema, s.editor, s.where.url, s.where)
end

-- The values asked for: told to gqlls, then offered in the window of the variables
local values_told = nil

values_response = function(done, result, body)
    if result.state == "cancelled" then
        return
    end
    if result.state ~= "complete" or result.status >= 400 or body == nil then
        graphql_message("The values did not come: " .. (result.state ~= "complete"
            and (result.error or result.state or "?") or string.format("HTTP %d", result.status or 0)))
        return
    end
    local r = lsp:call("request", { path = done.values.path, method = "gqlls/responseValues",
                                    params = { query = done.values.query, body = body } })
    values_told = r ~= nil and r.id ~= 0 and r.id or nil
end

lsp:on("response", function(args)
    if values_told == nil or args.id ~= values_told then
        return
    end
    values_told = nil
    local roots = args.error == nil and jsonparse.parse(args.json or "null") or nil
    local answer = roots ~= nil and roots[1] ~= nil and checks.value_of(roots[1]) or nil
    if type(answer) == "table" and (tonumber(answer.types) or 0) > 0 then
        rest_ui:call("variables_complete", {})
    else
        graphql_message(args.error or "The server gave no values")
    end
end)

-- The schema kept for the file of editor, shown; asked for when there is none
local function open_schema(editor)
    local file, request, dir = introspection_of(editor, true)
    if file == nil then
        graphql_message(request)
        return
    end
    local where, why = schema_place(editor, file, request, dir, editor:path())
    if where == nil then
        if why ~= nil then
            graphql_message(why)
        end
        return
    end
    local text = read_text(where.dir .. "/" .. where.key .. ".json")
    if text == nil then
        update_schema(editor)
        return
    end
    local schema, err = keep_schema(text, where, false)
    if schema == nil then
        graphql_message(err)
        return
    end
    show_schema(schema, editor, where.url, where)
end

-- The row of a type in the tree: the root types are at its top
local function schema_row_of(name)
    for _, root in pairs(schema_state.schema.roots) do
        if root == name then
            return "r:" .. name
        end
    end
    return "t:" .. name
end

-- What the window Schema asks for
rest_ui:on("event", function(args)
    if schema_state == nil then
        return
    end
    if args.what == "schema_insert" then
        local text = gqlschema.insertion(schema_state.schema, args.id)
        local editor = schema_state.editor
        local sel = text ~= nil and editor:selection() or nil
        if sel == nil or sel.cursor == nil then
            return
        end
        local at = sel.cursor.offset
        editor:replace(at, at, text)
        -- the cursor between the braces of a field of fields, else after it
        local inside = text:find("{  }", 1, true)
        local line, col = place_of(editor:text() or "", at + (inside and inside + 1 or #text + 1))
        rest_ui:call("show_file", { path = schema_state.path, line = line, column = col })
    elseif args.what == "schema_goto" then
        local name = gqlschema.type_of_row(schema_state.schema, args.id)
        if name ~= nil then
            rest_ui:call("schema_type", { id = schema_row_of(name), jump = true })
        end
    elseif args.what == "schema_sdl" then
        local name = gqlschema.type_of_row(schema_state.schema, args.id)
        local text = name ~= nil and gqlschema.sdl(schema_state.schema, name) or nil
        if text == nil then
            return
        end
        if sdl_window ~= nil and viewer:call("set_text", { id = sdl_window, text = text }) ~= nil then
            viewer:call("set_title", { id = sdl_window, title = name })
            viewer:call("show", { id = sdl_window, focus = false })
            return
        end
        local r = viewer:call("open", { title = name, text = text, place = "bottom", size = 40,
                                        focus = false })
        sdl_window = r ~= nil and r.id or nil
    elseif args.what == "schema_refresh" then
        update_schema(schema_state.editor)
    elseif args.what == "schema_type" or args.what == "schema_fragment" or args.what == "schema_query" then
        -- the type put into the file, by gqlls: its fields, a fragment, a query of it
        local name = gqlschema.type_of_row(schema_state.schema, args.id)
        -- the fields marked, all of one type: they and it, wherever the cursor is
        local fields = {}
        for _, id in ipairs(args.marked or {}) do
            local owner, field = id:match("^f:([^.]+)%.(.+)$")
            if owner ~= nil then
                name = owner
                fields[#fields + 1] = field
            end
        end
        local editor = schema_state.editor
        local text = name ~= nil and editor:text() or nil
        if text == nil then
            return
        end
        local sel = editor:selection()
        -- F3 on a field of a root type, or on a row under it: the operation is of that field
        local root, field
        if args.what == "schema_query" then
            root, field = (args.id or ""):match("^[fla]:([^.]+)%.([^.]+)")
            if root ~= nil and schema_row_of(root) ~= "r:" .. root then
                root, field = nil, nil
            end
        end
        local mode = ({ schema_type = "fields", schema_fragment = "fragment", schema_query = "query" })[args.what]
        local r = lsp:call("request", { path = schema_state.path, method = "gqlls/typeEdit", params = {
            text = text, offset = sel ~= nil and sel.cursor ~= nil and sel.cursor.offset or #text,
            type = name, mode = mode, fields = #fields > 0 and fields or nil,
            root = root, field = field,
        } })
        type_edit_asked = r ~= nil and r.id ~= 0 and r.id or nil
        if type_edit_asked == nil then
            mc.ui.status("GraphQL: no language server of GraphQL for the file")
        end
    end
end)

-- The edits of a type put into the file, as gqlls answers: applied, the last first, the file in front
lsp:on("response", function(args)
    if type_edit_asked == nil or args.id ~= type_edit_asked or schema_state == nil then
        return
    end
    type_edit_asked = nil
    if args.error ~= nil then
        graphql_message(args.error)
        return
    end
    local roots = jsonparse.parse(args.json or "null")
    local answer = roots ~= nil and roots[1] ~= nil and checks.value_of(roots[1]) or nil
    local edits = type(answer) == "table" and type(answer.edits) == "table" and answer.edits or {}
    local editor = schema_state.editor
    local first = nil
    for _, e in ipairs(edits) do
        if type(e) == "table" and tonumber(e.from) ~= nil then
            editor:replace(math.tointeger(e.from), math.tointeger(e.to), tostring(e.text))
            first = math.tointeger(e.from)
        end
    end
    -- the variables of a query made: into the file of variables
    if type(answer) == "table" and type(answer.variables) == "table"
        and type(answer.variables.operation) == "string" and type(answer.variables.text) == "string" then
        local ok, werr = write_vars(schema_state.path, gqlfile.parse(editor:text() or ""),
            answer.variables.operation, answer.variables.text)
        if not ok then
            graphql_message("The variables are not kept: " .. tostring(werr))
        end
        followed.key = nil
    end
    if first ~= nil then
        rest_ui:call("schema_unmark", {})
        local line = place_of(editor:text() or "", first + 1)
        rest_ui:call("show_file", { path = schema_state.path, line = line })
    end
end)

-- The window Schema follows the cursor of the file: gqlls tells the type of the selection there
mc.on("editor.cursor", function(ev)
    if schema_state == nil or ev.editor == nil or ev.path ~= schema_state.path then
        return
    end
    local text, sel = ev.editor:text(), ev.editor:selection()
    if text == nil or sel == nil or sel.cursor == nil then
        return
    end
    local r = lsp:call("request", { path = ev.path, method = "gqlls/typeAt",
                                    params = { text = text, offset = sel.cursor.offset } })
    type_at_asked = r ~= nil and r.id ~= 0 and r.id or nil
end)

lsp:on("response", function(args)
    if type_at_asked == nil or args.id ~= type_at_asked or schema_state == nil then
        return
    end
    type_at_asked = nil
    local roots = args.error == nil and jsonparse.parse(args.json or "null") or nil
    local answer = roots ~= nil and roots[1] ~= nil and checks.value_of(roots[1]) or nil
    local name = type(answer) == "table" and answer.type or nil
    if type(name) ~= "string" then
        return
    end
    rest_ui:call("schema_type", { id = schema_row_of(name) })
end)

------------------------------------------------------------------------
-- The menu GraphQL

-- The editor of a .graphql file of a command of the menu; nil, told, for another
local function graphql_command_editor(ev)
    local editor = graphql_editor(ev)
    if editor == nil then
        graphql_message("Not a .graphql or .gql file")
    end
    return editor
end

-- The variables of the operation of the cursor in the window of the variables;
-- an empty entry of it in the file of variables when it has none
local function edit_variables(editor)
    local text = editor:text()
    if text == nil then
        return
    end
    local parsed, perr = gqlfile.parse(text)
    if parsed == nil then
        graphql_message(string.format("Line %d: %s", perr.line, perr.message))
        return
    end
    local sel = editor:selection()
    local op, why = gqlfile.at(parsed, sel ~= nil and sel.cursor ~= nil and (sel.cursor.offset + 1) or 1)
    if op == nil then
        graphql_message(why)
        return
    end
    local path = editor:path()
    if variables_of(path, op) == nil then
        local ok, werr = write_vars(path, parsed, op.name or "", "{}")
        if not ok then
            graphql_message("The variables are not kept: " .. tostring(werr))
            return
        end
    end
    followed.key = nil
    followed.path = path
    rest_ui:call("variables", { operation = op.kind .. " " .. (op.name or "(anonymous)"),
                                text = variables_of(path, op) or "", show = true })
    followed.key = def_key(parsed, op)
    followed.shown = variables_of(path, op) or ""
    followed.unkept, followed.pending = false, false
end

-- The windows of GraphQL chosen in the menu Window, not open yet
rest_ui:on("event", function(args)
    if args.what ~= "graphql_window" then
        return
    end
    local editor = graphql_editor({})
    if editor == nil and followed.editor ~= nil and is_graphql_file(followed.editor:path()) then
        editor = followed.editor
    end
    if editor == nil then
        graphql_message("Open a .graphql or .gql file first")
        return
    end
    local path = editor:path()
    if args.id == "collections" then
        rest_ui:call("open", { dir = dir_of(path), request = false })
    elseif args.id == "variables" then
        followed.key = nil
        rest_ui:call("variables", { operation = "", text = "", show = true })
        follow_cursor(editor, path)
        fill_variables(editor, path)
    elseif args.id == "schema" then
        open_schema(editor)
    end
end)

mc.macro {
    id = "graphql-run",
    area = "editor",
    description = "Send the GraphQL operation under the cursor, or the one selected",
    menu = { path = "GraphQL", label = "Run operation", position = 917 },
    action = function(ev)
        local editor = graphql_command_editor(ev)
        if editor == nil then
            return mc.CONSUME
        end
        if close_live(editor) then
            return mc.CONSUME
        elseif current ~= nil then
            cancel_current()
        else
            send_graphql(editor)
        end
        return mc.CONSUME
    end,
}

mc.macro {
    id = "graphql-variables",
    area = "editor",
    description = "Show the variables of the GraphQL operation under the cursor, of <file>.var, made when it has none",
    action = function(ev)
        local editor = graphql_command_editor(ev)
        if editor ~= nil then
            edit_variables(editor)
        end
        return mc.CONSUME
    end,
}

-- The file being laid out by gqlls: { id, editor, path, revision, text, offset }
local format_asked = nil

-- The bytes of text up to offset that laying out does not touch: all but the
-- blanks and the commas
local function solid(text)
    return (text:gsub("[%s,]+", ""))
end

-- The offset in new of what stood at offset of old: after as many of those bytes
local function same_place(old, offset, new)
    local left = #solid(old:sub(1, offset))
    if left == 0 then
        return 0
    end
    for pos in new:gmatch("()[^%s,]") do
        left = left - 1
        if left == 0 then
            -- on the first byte of a word, not after the last of the one before
            local at = old:sub(offset, offset):match("[%s,]") and new:match("^[%s,]*()", pos + 1) or pos + 1
            return at - 1
        end
    end
    return #new
end

-- The edits of an answer of gqlls to a text, for editor:edit; the text with
-- them; the answer
local function edits_of(json, text)
    local roots = jsonparse.parse(json or "null")
    local answer = roots ~= nil and roots[1] ~= nil and checks.value_of(roots[1]) or nil
    local changes = {}
    for _, e in ipairs(type(answer) == "table" and type(answer.edits) == "table" and answer.edits or {}) do
        local from, to = math.tointeger(e.from), math.tointeger(e.to)
        changes[#changes + 1] = { from = from, to = to, text = e.text }
        text = text:sub(1, from) .. e.text .. text:sub(to + 1)
    end
    return changes, text, answer
end

-- The operations and the fragments of the file laid out by gqlls: one step to
-- undo, the cursor on the word it was on
local function format_file(editor)
    local path, text, info = editor:path(), editor:text(), editor:info()
    local sel = editor:selection()
    if text == nil or info == nil then
        return
    end
    local r = lsp:call("request", { path = path, method = "gqlls/format", params = { text = text } })
    format_asked = r ~= nil and r.id ~= 0 and {
        id = r.id, editor = editor, revision = info.revision, text = text,
        offset = sel ~= nil and sel.cursor ~= nil and sel.cursor.offset or 0,
    } or nil
    if format_asked == nil then
        graphql_message("The language server gqlls does not run")
    end
end

lsp:on("response", function(args)
    local asked = format_asked
    if asked == nil or args.id ~= asked.id then
        return
    end
    format_asked = nil
    if args.error ~= nil then
        graphql_message(args.error)
        return
    end
    local changes, new = edits_of(args.json, asked.text)
    if #changes == 0 then
        mc.ui.status("GraphQL: nothing to lay out")
        return
    end
    local done, err = asked.editor:edit {
        revision = asked.revision, changes = changes,
        cursor = { offset = same_place(asked.text, asked.offset, new) },
    }
    if done == nil and err ~= "stale_revision" then
        graphql_message("The file is not laid out: " .. tostring(err))
    end
end)

mc.macro {
    id = "graphql-format",
    area = "editor",
    key = "alt-p",
    priority = 60,
    description = "Lay out the operations and the fragments of the GraphQL file",
    menu = { path = "GraphQL", label = "Format", position = 918 },
    action = function(ev)
        -- the same key lays out a paragraph of any other text
        if ev.key ~= nil and graphql_editor(ev) == nil then
            return mc.PASS
        end
        local editor = graphql_command_editor(ev)
        if editor ~= nil then
            format_file(editor)
        end
        return mc.CONSUME
    end,
}

-- extract_asked: the operation whose values are being made variables: { id,
-- editor, path, revision, text, offset }

-- The values written in the operation of the cursor, or those selected, made
-- its variables by gqlls
local function extract_values(editor)
    local path, info = editor:path(), editor:info()
    if followed.unkept and followed.path == path then
        graphql_message("The variables are no JSON object: put them right first")
        return
    end
    local op, op_text, parsed, text = chosen_operation(editor)
    local sel = editor:selection()
    local range = nil
    if sel ~= nil and sel.kind == "linear" and sel.ranges ~= nil and sel.ranges[1] ~= nil then
        -- a value selected is no operation: that around it
        range = { from = sel.ranges[1].from, to = sel.ranges[1].to }
        text = editor:text()
        parsed, op_text = gqlfile.parse(text or "")
        op = parsed ~= nil and gqlfile.at(parsed, range.from + 1) or nil
        op_text = op == nil and "Select values of one operation" or op_text
    end
    if op == nil or info == nil then
        graphql_message(op_text or "No operation there")
        return
    end
    -- those of the window, where it may have some not in the file yet
    local key = def_key(parsed, op)
    local variables = followed.path == path and followed.key == key and followed.shown
        or variables_of(path, op) or ""
    local offset = sel ~= nil and sel.cursor ~= nil and sel.cursor.offset or 0
    local r = lsp:call("request", { path = path, method = "gqlls/extract", params = {
        text = text, offset = op.s - 1, range = range, variables = variables,
    } })
    extract_asked = r ~= nil and r.id ~= 0 and {
        id = r.id, editor = editor, path = path, revision = info.revision, text = text, offset = offset,
    } or nil
    if extract_asked == nil then
        graphql_message("The language server gqlls does not run")
    end
end

lsp:on("response", function(args)
    local asked = extract_asked
    if asked == nil or args.id ~= asked.id then
        return
    end
    extract_asked = nil
    if args.error ~= nil then
        graphql_message(args.error)
        return
    end
    local changes, new, answer = edits_of(args.json, asked.text)
    local made = type(answer) == "table" and answer.variables or nil
    if #changes == 0 or type(made) ~= "table" then
        return
    end
    -- the values first: they leave the text
    local ok, werr = write_vars(asked.path, gqlfile.parse(new), made.operation, made.text)
    if not ok then
        graphql_message("The variables are not kept, the file is as it was: " .. tostring(werr))
        return
    end
    -- the cursor goes along with what is before it; in a value, to the end of its variable
    local offset = asked.offset
    for _, c in ipairs(changes) do
        if c.to <= asked.offset then
            offset = offset + #c.text - (c.to - c.from)
        elseif c.from < asked.offset then
            offset = offset - (asked.offset - c.from) + #c.text
        end
    end
    local done, err = asked.editor:edit {
        revision = asked.revision, changes = changes, cursor = { offset = offset },
    }
    if done == nil and err ~= "stale_revision" then
        graphql_message("The file is not changed: " .. tostring(err))
    end
    -- the window reads them again
    followed.key = nil
    follow_cursor(asked.editor, asked.path)
end)

mc.macro {
    id = "graphql-extract",
    area = "editor",
    description = "Make variables of the values written in the GraphQL operation, or of those selected",
    menu = { path = "GraphQL", label = "Values to variables", position = 919 },
    action = function(ev)
        local editor = graphql_command_editor(ev)
        if editor ~= nil then
            extract_values(editor)
        end
        return mc.CONSUME
    end,
}

mc.macro {
    id = "graphql-environment",
    area = "editor",
    description = "Choose the environment of the GraphQL requests, of http-client.env.json",
    menu = { path = "GraphQL", label = "Environment...", position = 926 },
    action = function(ev)
        choose_environment(ev.editor or mc.editor.current())
        return mc.CONSUME
    end,
}

mc.macro {
    id = "graphql-schema",
    area = "editor",
    description = "Show the schema of the GraphQL server of the file, read when it is not kept yet",
    action = function(ev)
        local editor = graphql_command_editor(ev)
        if editor ~= nil then
            open_schema(editor)
        end
        return mc.CONSUME
    end,
}

mc.macro {
    id = "graphql-update-schema",
    area = "editor",
    description = "Read the schema of the GraphQL server of the file again, by its introspection",
    menu = { path = "GraphQL", label = "Update schema...", position = 925, separator = true },
    action = function(ev)
        local editor = graphql_command_editor(ev)
        if editor ~= nil then
            update_schema(editor)
        end
        return mc.CONSUME
    end,
}

mc.macro {
    id = "graphql-collections",
    area = "editor",
    description = "Show the operations of the .graphql files of the directory, and the response",
    action = function(ev)
        local editor = graphql_command_editor(ev)
        if editor ~= nil then
            rest_ui:call("open", { dir = dir_of(editor:path()), request = false })
        end
        return mc.CONSUME
    end,
}

-- The commands of the menu HTTP that are of GraphQL too: with bluerig -L that menu is not there

mc.macro {
    id = "graphql-response-view",
    area = "editor",
    description = "Show the response of GraphQL formatted, raw or its head only",
    menu = { path = "GraphQL", label = "Response view", position = 922, separator = true },
    action = function()
        next_view()
        return mc.CONSUME
    end,
}

mc.macro {
    id = "graphql-save-response",
    area = "editor",
    description = "Save the body of the response of GraphQL into a file",
    menu = { path = "GraphQL", label = "Save response...", position = 923 },
    action = function()
        save_response()
        return mc.CONSUME
    end,
}

mc.macro {
    id = "graphql-history",
    area = "editor",
    description = "Show the requests sent: no bodies, no queries, no secrets",
    menu = { path = "GraphQL", label = "History", position = 924 },
    action = function()
        show_history()
        return mc.CONSUME
    end,
}

mc.macro {
    id = "graphql-new-collection",
    area = "editor",
    description = "Make a new file of GraphQL among the collections: its name, the address of its server",
    menu = { path = "GraphQL", label = "New collection...", position = 929, separator = true },
    action = function(ev)
        if not ui.is_open() then
            local editor = ev.editor or mc.editor.current()
            local path = editor ~= nil and editor:path() or nil
            rest_ui:call("open", { dir = dir_of(path), request = false })
        end
        ui.new_collection()
        return mc.CONSUME
    end,
}

-- rename_asked: what is being renamed: { id, editor, path, revision, text, offset,
-- variables, new }; new nil: gqlls was asked what is there

-- gqlls asked for what is at the cursor, and with a name for the edits
local function ask_rename(asked)
    local r = lsp:call("request", { path = asked.path, method = "gqlls/rename", params = {
        uri = uri_of(asked.path), text = asked.text, offset = asked.offset, newName = asked.new,
        variables = asked.variables,
    } })
    asked.id = r ~= nil and r.id ~= 0 and r.id or nil
    rename_asked = asked.id ~= nil and asked or nil
    if rename_asked == nil then
        graphql_message("The language server gqlls does not run")
    end
end

local function rename_name(editor)
    local path, info, text = editor:path(), editor:info(), editor:text()
    local sel = editor:selection()
    if info == nil or text == nil or sel == nil or sel.cursor == nil then
        return
    end
    if followed.unkept and followed.path == path then
        graphql_message("The variables are no JSON object: put them right first")
        return
    end
    local parsed = gqlfile.parse(text)
    local op = parsed ~= nil and gqlfile.at(parsed, sel.cursor.offset + 1) or nil
    local variables = op ~= nil and (followed.path == path and followed.key == def_key(parsed, op)
        and followed.shown or variables_of(path, op)) or ""
    ask_rename { editor = editor, path = path, revision = info.revision, text = text,
                 offset = sel.cursor.offset, variables = variables, modified = info.modified }
end

-- The text with the edits of a file of the answer; nil when it is not the text
-- gqlls has seen
local function renamed_text(text, edits, old)
    for _, e in ipairs(edits) do
        local from, to = math.tointeger(e.from), math.tointeger(e.to)
        if text:sub(from + 1, to) ~= old then
            return nil
        end
        text = text:sub(1, from) .. e.text .. text:sub(to + 1)
    end
    return text
end

-- The variables of <file>.var after a rename, as a text; nil when they stay as
-- they are; false and why when they cannot be
local function renamed_vars(asked, answer, new_text)
    if answer.kind == "fragment" then
        return nil
    end
    local entries, err = read_vars(asked.path)
    if entries == nil then
        return false, var_path(asked.path) .. ": " .. err
    end
    if answer.kind == "variable" then
        if answer.variables == nil or answer.variables == asked.variables then
            return nil
        end
        gqlfile.var_set(entries, answer.operation, answer.variables)
    else
        local old, new = answer.name, asked.new:match("^%s*(.-)%s*$")
        if entries.values[old] == nil then
            return nil
        elseif entries.values[new] ~= nil then
            return false, string.format("%s has variables of %s already",
                var_path(asked.path):match("[^/]*$"), new)
        end
        gqlfile.var_set(entries, new, entries.values[old])
        gqlfile.var_set(entries, old, nil)
    end
    return gqlfile.var_format(entries, operation_names(gqlfile.parse(new_text)))
end

-- The name given in all the files, or in none: what may fail is looked at
-- before the first is written
local function apply_rename(asked, answer)
    local info = asked.editor:info()
    if info == nil or info.revision ~= asked.revision then
        return "The file has changed meanwhile"
    end
    local own, new_text = nil, asked.text
    local others = {}
    for _, f in ipairs(answer.files) do
        local name = f.path:match("[^/]*$")
        if f.path == asked.path then
            own = f.edits
            new_text = renamed_text(asked.text, f.edits, answer.name)
        else
            local editor = f.open and editors[f.path] or nil
            local i = editor ~= nil and editor:info() or nil
            if f.open and i == nil then
                return name .. " is open in the editor: close it first"
            elseif i ~= nil and i.modified then
                return name .. " has changes not saved: save it first"
            end
            local text = i ~= nil and editor:text() or read_text(f.path)
            local new = text ~= nil and renamed_text(text, f.edits, answer.name) or nil
            if new == nil then
                return name .. " has changed meanwhile"
            end
            others[#others + 1] = { path = f.path, name = name, edits = f.edits, editor = i ~= nil and editor or nil,
                                    revision = i ~= nil and i.revision or nil, text = text, new = new }
        end
    end
    if own == nil or new_text == nil then
        return "The file has changed meanwhile"
    end
    local vars, verr = renamed_vars(asked, answer, new_text)
    if vars == false then
        return verr
    end

    -- the files first: a disk that is full, or a file that may not be written, stops it all
    local written = {}
    for _, o in ipairs(others) do
        if o.editor == nil then
            local ok, werr = write_file(o.path, o.new)
            if not ok then
                write_file(o.path, o.text)
                for _, w in ipairs(written) do
                    write_file(w.path, w.text)
                end
                return "Cannot write " .. o.name .. ": " .. tostring(werr)
            end
            written[#written + 1] = o
        end
    end
    if vars ~= nil then
        local ok, werr = write_file(var_path(asked.path), vars)
        if not ok then
            for _, w in ipairs(written) do
                write_file(w.path, w.text)
            end
            return "The variables are not kept: " .. tostring(werr)
        end
    end
    local function edit(editor, revision, edits, offset)
        local changes = {}
        for i, e in ipairs(edits) do
            local from, to = math.tointeger(e.from), math.tointeger(e.to)
            changes[i] = { from = from, to = to, text = e.text }
            if to <= offset then
                offset = offset + #e.text - (to - from)
            elseif from < offset then
                offset = from + math.min(offset - from, #e.text)
            end
        end
        return editor:edit { revision = revision, changes = changes, cursor = { offset = offset } }
    end
    for _, o in ipairs(others) do
        if o.editor ~= nil then
            local sel = o.editor:selection()
            if edit(o.editor, o.revision, o.edits, sel ~= nil and sel.cursor ~= nil and sel.cursor.offset or 0) then
                o.editor:save()
            end
        end
    end
    edit(asked.editor, asked.revision, own, asked.offset)
    -- those written past the editor: gqlls looks at them again
    if #written > 0 then
        local changed = {}
        for i, w in ipairs(written) do
            changed[i] = { uri = uri_of(w.path), type = 2 }
        end
        lsp:call("notify", { path = asked.path, method = "workspace/didChangeWatchedFiles",
                             params = { changes = changed } })
    end
    -- the others, and the variables, have the new name on the disk already: so does this one, when
    -- it had nothing else to save
    if (#others > 0 or vars ~= nil) and not asked.modified then
        asked.editor:save()
    end
    followed.key = nil
    follow_cursor(asked.editor, asked.path)
    ui.reload()
    mc.ui.status(string.format("GraphQL: %s is %s%s", answer.name, asked.new,
        #others > 0 and string.format(", in %d files", #others + 1) or ""))
    return nil
end

lsp:on("response", function(args)
    local asked = rename_asked
    if asked == nil or args.id ~= asked.id then
        return
    end
    rename_asked = nil
    if args.error ~= nil then
        graphql_message(args.error)
        if asked.new == nil then
            return
        end
    end
    local roots = args.error == nil and jsonparse.parse(args.json or "null") or nil
    local answer = roots ~= nil and roots[1] ~= nil and checks.value_of(roots[1]) or nil
    if asked.new ~= nil and type(answer) == "table" then
        if type(answer.files) ~= "table" or #answer.files == 0 then
            return
        end
        local err = apply_rename(asked, answer)
        if err ~= nil then
            graphql_message(err .. ": nothing is renamed")
        end
        return
    end
    -- the name asked for; one that was refused is there to be put right
    if asked.new == nil and type(answer) ~= "table" then
        return
    end
    local kind, name = asked.kind or answer.kind, asked.new or answer.name
    local r = mc.ui.dialog {
        title = "Rename",
        width = 60,
        controls = {
            { type = "label", text = string.format("The new name of the %s %s:", kind,
                asked.name or name) },
            { id = "name", type = "input", value = name, expand_x = true },
            { type = "hbox", expand_x = true, controls = {
                { type = "spacer", expand_x = true },
                { id = "ok", type = "button", label = "&OK", default = true },
                { id = "cancel", type = "button", label = "&Cancel", cancel = true },
            } },
        },
    }
    if r == nil or r.button ~= "ok" or r.values.name == "" then
        return
    end
    asked.kind, asked.name, asked.new = kind, asked.name or name, r.values.name
    ask_rename(asked)
end)

mc.macro {
    id = "graphql-rename",
    area = "editor",
    description = "Rename the GraphQL fragment, variable or operation under the cursor, where it is used too",
    menu = { path = "GraphQL", label = "Rename...", position = 920 },
    action = function(ev)
        local editor = graphql_command_editor(ev)
        if editor ~= nil then
            rename_name(editor)
        end
        return mc.CONSUME
    end,
}

mc.macro {
    id = "graphql-trust-hooks",
    area = "editor",
    description = "Read the hooks of Lua beside the .graphql file, and trust them or not",
    menu = { path = "GraphQL", label = "Trust hooks...", position = 928 },
    action = function(ev)
        trust_hooks(ev.editor or mc.editor.current())
        return mc.CONSUME
    end,
}

------------------------------------------------------------------------
-- Commands of curl

-- A request as a command of curl in the clipboard
local function copy_curl(file, request, dir, path)
    request = graphql_request(request)
    -- a body that is a file is named in the command, not read into it
    local body_file = nil
    if request.parts ~= nil and #request.parts == 1 then
        local copy = {}
        for k, v in pairs(request) do
            copy[k] = v
        end
        -- its path is expanded as a body is
        copy.parts, copy.body = nil, request.parts[1].file
        request, body_file = copy, true
    end
    local function command(mask)
        local spec, err = prepare(file, request, dir, path, { raw_auth = true, mask = mask })
        if spec == nil then
            return nil, err
        end
        local path = nil
        if body_file then
            path = spec.body:gsub("^%./", "")
            path = path:sub(1, 1) == "/" and path or (dir .. "/" .. path)
            spec.body = nil
        end
        if mask then
            local api_key = (request.directives and request.directives["api-key"] or ""):lower()
            for _, h in ipairs(spec.headers) do
                local name = h.name:lower()
                if (name == "authorization" or name == "cookie" or name == api_key)
                    and h.value ~= "" and not h.value:find("{{", 1, true) then
                    local basic = name == "authorization" and h.value:match("^([Bb][Aa][Ss][Ii][Cc]%s+[^:]+:)")
                    local bearer = name == "authorization" and h.value:match("^([Bb][Ee][Aa][Rr][Ee][Rr]%s+)")
                    if basic or bearer then
                        h.value = (basic or bearer) .. "{{" .. ui.secret_name(spec.url, basic and "basic" or "bearer") .. "}}"
                    else
                        h.value = "{{" .. h.name:upper():gsub("[^%w]+", "_") .. "}}"
                    end
                end
            end
            if spec.auth ~= nil and not spec.auth.password:find("{{", 1, true) then
                spec.auth.password = "{{" .. ui.secret_name(spec.url, "digest") .. "}}"
            end
        end
        return curl.format(spec, path)
    end

    local text, err = command(false)
    local masked
    if text ~= nil then
        masked, err = command(true)
        if masked == nil then
            mc.ui.message(TITLE, err)
            return
        end
    end
    if text ~= nil and masked ~= text then
        local r = mc.ui.dialog {
            title = "Copy as cURL",
            controls = {
                { type = "label", text = "The command has secrets in it, or values you typed." },
                { type = "label", text = "Copy them too, or their {{names}} in their place?" },
                { type = "hbox", expand_x = true, controls = {
                    { type = "spacer", expand_x = true },
                    { id = "values", type = "button", label = "&Values" },
                    { id = "names", type = "button", label = "&Names", default = true },
                    { id = "cancel", type = "button", label = "&Cancel", cancel = true },
                } },
            },
        }
        if r == nil or (r.button ~= "values" and r.button ~= "names") then
            return
        end
        text = r.button == "values" and text or masked
    end
    if text == nil then
        if err ~= nil then
            mc.ui.message(TITLE, err)
        end
        return
    end
    local ok, cerr = rest_ui:call("copy", { text = text })
    if ok == nil then
        mc.ui.message(TITLE, tostring(cerr))
        return
    end
    mc.ui.status(TITLE .. ": the command of curl is in the clipboard")
end

-- A command of curl in the clipboard as a request at the end of a .http file
local function paste_curl_into(editor, text)
    local request, lost = curl.parse(text)
    if request == nil then
        mc.ui.message(TITLE, "The command of curl: " .. lost)
        return
    end
    local old = editor:text()
    if old == nil then
        return
    end
    local sep = (old == "" or old:match("\n\r?\n$")) and "" or (old:match("\n$") and "\n" or "\n\n")
    local location = request.url:gsub("^%a[%w+.-]*://", ""):gsub("^[^/@?#]*@", ""):gsub("[?#].*$", "")
    local name = request.method .. " " .. location
    local added = sep .. "### " .. name .. "\n" .. ui.curl_block(request)
    if old:find("\r\n", 1, true) then
        added = added:gsub("\r?\n", "\r\n")
    end
    local ok, err = editor:replace({ from = #old, to = #old }, added)
    if ok == nil then
        mc.ui.message(TITLE, tostring(err))
        return
    end
    if #lost > 0 then
        mc.ui.message(TITLE, "Not carried over from the command of curl:\n" .. table.concat(lost, "\n"))
    else
        mc.ui.status(TITLE .. ": the request is at the end of the file")
    end
end

mc.macro {
    id = "graphql-copy-curl",
    area = "editor",
    description = "Copy the GraphQL operation of the cursor to the clipboard as a command of curl",
    menu = { path = "GraphQL", label = "Copy as cURL", position = 921 },
    action = function(ev)
        local editor = graphql_command_editor(ev)
        if editor == nil then
            return mc.CONSUME
        end
        keep_pending(editor)
        local file, request = graphql_of(editor)
        if file == nil then
            mc.ui.message(TITLE, request)
        elseif request.live then
            mc.ui.message(TITLE, "A subscription is a conversation: no command of curl does it")
        else
            local path = editor:path()
            copy_curl(file, request, dir_of(path), path)
        end
        return mc.CONSUME
    end,
}

mc.macro {
    id = "copy-curl",
    area = "editor",
    description = "Copy the HTTP request to the clipboard as a command of curl",
    menu = { path = "HTTP", label = "Copy as cURL", position = 912 },
    action = function(ev)
        local editor = http_editor(ev)
        if editor ~= nil and not ui.focused() then
            local file = read_file_of(editor)
            if file == nil then
                return mc.CONSUME
            end
            local request, err = httpfile.at(file, (editor:cursor()))
            if request == nil then
                mc.ui.status(TITLE .. ": " .. err)
            else
                local path = editor:path()
                copy_curl(file, request, dir_of(path), path)
            end
            return mc.CONSUME
        end
        if not ui.is_open() then
            mc.ui.message(TITLE, "Not a .http file")
            return mc.CONSUME
        end
        local file, request, path = ui.request_now()
        if file ~= nil then
            copy_curl(file, request, dir_of(path), path)
        end
        return mc.CONSUME
    end,
}

mc.macro {
    id = "paste-curl",
    area = "editor",
    description = "Make an HTTP request of the command of curl in the clipboard",
    menu = { path = "HTTP", label = "Paste cURL", position = 913 },
    action = function(ev)
        local r = rest_ui:call("clipboard", {})
        local text = r ~= nil and r.text or ""
        if not curl.is_curl(text) then
            mc.ui.message(TITLE, "No command of curl in the clipboard")
            return mc.CONSUME
        end
        local editor = http_editor(ev)
        if editor ~= nil and not ui.focused() then
            paste_curl_into(editor, text)
        elseif not ui.paste_curl(text) then
            mc.ui.message(TITLE, "Not a .http file")
        end
        return mc.CONSUME
    end,
}

------------------------------------------------------------------------
-- The windows of the REST client (lib/ui.lua)

-- The history, the last first: the lines of its tab, and what each is of,
-- for Enter there.  An operation of GraphQL by its outcome, its name and its
-- variables: its method and its address say nothing
local function history_lines()
    local text = history_file ~= nil and read_text(history_file) or ""
    local lines, today = {}, os.date("%Y-%m-%d ")
    history_shown = {}
    for line in text:gmatch("[^\n]+") do
        local f = {}
        for part in (line .. "\t"):gmatch("(.-)\t") do
            f[#f + 1] = part
        end
        local shown_line = line:gsub("\t", "  ")
        if #f >= 10 then
            local when = f[1]:sub(1, #today) == today and f[1]:sub(#today + 1, -4) or f[1]:sub(6, -4)
            shown_line = string.format("%-11s  %-9s  %-24s  %8s  %s", when, f[7],
                f[9] ~= "" and f[9] or "(anonymous)", (f[3]:gsub("ms$", " ms")), f[10])
            history_shown[#lines + 1] = { path = f[6]:match("^(.*):%d+$"), kind = f[8], name = f[9],
                                          variables = f[10] }
        end
        lines[#lines + 1] = shown_line
    end
    local out, of = {}, {}
    for k = #lines, 1, -1 do
        out[#out + 1] = lines[k]
        of[#out] = history_shown[k]
    end
    history_shown = of
    return out
end

-- The scripts of a request as the code of a file of hooks: { name, key, text,
-- hash }, nil when it has none; nil and why when it cannot be told
function script_code(path, request, scripts)
    local pre, post = scripts.pre or "", scripts.post or ""
    if not pre:match("%S") and not post:match("%S") then
        return nil
    end
    local text = "return {\npre = function(req, ctx)\n" .. pre .. "\nend,\n"
        .. "post = function(res, ctx)\n" .. post .. "\nend,\n}\n"
    local sum, err = http:call("file_hash", { data = text })
    if sum == nil then
        return nil, tostring(err)
    end
    return { name = request.name, key = path .. "#" .. (request.name or tostring(request.line)),
             text = text, hash = sum.sha256 }
end

local MAX_NAMED = 8  -- the requests named in the question, at most

-- Whether the user trusts the scripts, a list of script_code(), as they are:
-- asked once for all that are new or changed; false and why when not
function trust_scripts(codes)
    local all = trusted()
    local new = {}
    for _, code in ipairs(codes) do
        if all[code.key] ~= code.hash then
            new[#new + 1] = code
        end
    end
    if #new == 0 then
        return true
    end
    local controls = {}
    local function line(text)
        controls[#controls + 1] = { type = "label", text = text }
    end
    if #new == 1 then
        line("The scripts of " .. (new[1].name or "the request") .. ",")
        line("in the tab Scripts, are code of Lua that runs with your rights.")
    else
        line("The scripts of " .. #new .. " requests are code of Lua that runs with your rights:")
        for i = 1, math.min(#new, MAX_NAMED) do
            line("  " .. (new[i].name or new[i].key:match("#([^#]*)$")))
        end
        if #new > MAX_NAMED then
            line("  and " .. (#new - MAX_NAMED) .. " more")
        end
    end
    line("Trust them, as they are now? A change of them asks again.")
    controls[#controls + 1] = { type = "hbox", expand_x = true, controls = {
        { type = "spacer", expand_x = true },
        { id = "trust", type = "button", label = "&Trust" },
        { id = "cancel", type = "button", label = "&Cancel", default = true, cancel = true },
    } }
    local r = mc.ui.dialog { title = "Trust the scripts", width = 70, controls = controls }
    if r == nil or r.button ~= "trust" then
        return false, "The scripts are not trusted: nothing was sent"
    end
    if trust_file == nil then
        return false, "No place to keep what is trusted"
    end
    for _, code in ipairs(new) do
        all[code.key] = code.hash
    end
    local ok, werr = write_file(trust_file, hooks.format_trust(all))
    if not ok then
        return false, tostring(werr)
    end
    return true
end

-- The hooks of scripts trusted; nil and why when they do not load
function load_scripts(code)
    if loaded_hooks[code.hash] == nil then
        local h, err = hooks.load(code.text, code.key)
        if h == nil then
            return nil, err
        end
        loaded_hooks[code.hash] = h
    end
    return loaded_hooks[code.hash]
end

-- The hooks of the scripts of a request, once the user trusts them as they
-- are: nil when there are none; nil and why when they may not run
function request_hooks(path, request, scripts)
    local code, err = script_code(path, request, scripts)
    if code == nil then
        return nil, err
    end
    local ok, why = trust_scripts({ code })
    if not ok then
        return nil, why
    end
    return load_scripts(code)
end

ui.attach {
    dir_of = dir_of,
    send = function(file, request, dir, path, scripts)
        local extra, herr = request_hooks(path, request, scripts or {})
        if herr ~= nil then
            return herr
        end
        local started, err = start(file, request, dir, path, extra)
        if started == nil then
            return err
        end
        started.ui = true
        current = started
        mc.ui.status(TITLE .. ": " .. started.label .. "    F5 cancels")
        return nil
    end,
    running = function() return current ~= nil end,
    cancel = function() cancel_current() end,
    response = function() return shown end,
    body_lines = function(result, body) return body_lines(result, body, true) end,
    disconnect = disconnect_all,
    clear_events = function()
        gqllive.clear(feed)
        ui.show_live(feed)
    end,
    environment = function() return environment end,
    -- the variables of the environment chosen in dir: { name, value, secret }, by name
    environment_values = function(dir)
        if environment == nil then
            return {}
        end
        local envs = environments_of(dir)
        local vars = envs ~= nil and envs[environment] or nil
        local out = {}
        for name, v in pairs(vars or {}) do
            out[#out + 1] = { name = name, value = tostring(v.value), secret = v.secret }
        end
        table.sort(out, function(a, b) return a.name < b.name end)
        return out
    end,
    choose_environment = function(dir) choose_environment(nil, dir) end,
    keep_secret = keep_secret,
    history = history_lines,
}
