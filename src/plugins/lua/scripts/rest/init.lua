-- REST client: F5 in a .http file sends the request under the cursor, its
-- text as the window has it, saved or not; the response comes in a window of
-- the viewer at the right.  F5 while it runs cancels it, Shift-F5 shows the
-- response another way: formatted, raw, the head only.  The transfer is the
-- http plugin's, in a thread of its own: the editor goes on meanwhile.
--
-- A {{name}} without a variable in the file is asked for once and kept for
-- the session, never written anywhere; {{env:NAME}} is a variable of the
-- environment.  "Authorization: Basic user:password" goes as base64.

local httpfile = require("httpfile")

local http = mc.service("http")
local viewer = mc.service("viewer")

local json_ok, jsonparse = pcall(require, "jsonparse")
local jsonview_ok, jsonview = pcall(require, "jsonview")
local xml_ok, xmlparse = pcall(require, "xmlparse")
local xmlview_ok, xmlview = pcall(require, "xmlview")

local TITLE = "REST"
local MAX_BODY = 16 * 1024 * 1024
local CHUNK = 64 * 1024
local MAX_ASKED = 16   -- the values asked for one request, at most

-- The ways to show a response, in the order Shift-F5 goes through them.
local VIEWS = { "formatted", "raw", "head" }

local session = nil   -- the token of our session of the service
local current = nil   -- { id, label, dir }: the request that runs
local shown = nil     -- { id, label, dir, result, body }: the response in the window
local view = 1        -- the index in VIEWS
local window = nil    -- the id of the window of the viewer with the response
local values = {}     -- the values the user gave for {{name}}, for the session

------------------------------------------------------------------------

local function is_http_file(path)
    return path ~= nil and (path:match("%.http$") or path:match("%.rest$")) ~= nil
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
    for _, hop in ipairs(result.trace or {}) do
        lines[#lines + 1] = string.format("  %d  %s %s", hop.status, hop.method, hop.url)
    end
    if (result.redirects or 0) > 0 and result.url ~= nil then
        lines[#lines + 1] = "  ->  " .. result.url
    end
    lines[#lines + 1] = ""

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

http:on("finished", function(args)
    if current == nil or args.id ~= current.id then
        -- an old one of ours, replaced by a newer; or of another script
        release(args.id)
        return
    end
    local done = current
    current = nil

    local result, err = http:call("result", { session = session, id = done.id })
    if result == nil then
        mc.ui.status(TITLE .. ": " .. tostring(err))
        release(done.id)
        return
    end
    local body, body_err
    if result.state ~= "cancelled" and (result.status or 0) > 0 then
        body, body_err = read_body(done.id, result.body_size)
    end
    -- the response before goes: one is kept, for the window and to be saved
    if shown ~= nil then
        release(shown.id)
    end
    shown = { id = done.id, label = done.label, dir = done.dir, result = result,
              body = body, error = body_err }
    render()
    mc.ui.status("")
end)

viewer:on("closed", function(args)
    if args.id == window then
        window = nil
    end
end)

mc.on("shutdown", function()
    if session ~= nil then
        http:call("close_session", { session = session })
        session = nil
    end
end)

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

local function send(editor)
    local text, err = editor:text()
    if text == nil then
        mc.ui.message(TITLE, tostring(err))
        return
    end
    local line = editor:cursor()

    local file, perr = httpfile.parse(text)
    if file == nil then
        mc.ui.message(TITLE, string.format("Line %d: %s", perr.line, perr.message))
        return
    end
    local request, aerr = httpfile.at(file, line)
    if request == nil then
        mc.ui.status(TITLE .. ": " .. aerr)
        return
    end

    local spec, rerr
    for _ = 1, MAX_ASKED do
        spec, rerr = httpfile.resolve(file, request, { session = values, env = os.getenv })
        if spec ~= nil or rerr.missing == nil then
            break
        end
        local value = ask_value(rerr.missing, rerr.line)
        if value == nil then
            return
        end
        values[rerr.missing] = value
    end
    if spec == nil then
        mc.ui.message(TITLE, string.format("Line %d: %s", rerr.line, rerr.message))
        return
    end

    local token, serr = open_session()
    if token == nil then
        mc.ui.message(TITLE, "The http plugin: " .. tostring(serr))
        return
    end
    spec.session = token
    local r, start_err = http:call("start", spec)
    if r == nil then
        mc.ui.message(TITLE, tostring(start_err))
        return
    end
    local path = editor:path()
    current = {
        id = r.id, label = request.method .. " " .. spec.url,
        dir = path ~= nil and path:match("^(.*)/[^/]*$") or nil,
    }
    mc.ui.status(TITLE .. ": " .. current.label .. "    F5 cancels")
end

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

-- The editor of a .http file, or nil; a key elsewhere is the editor's own.
local function http_editor(ev)
    local editor = ev.editor or mc.editor.current()
    local path = editor ~= nil and editor:path() or nil
    if not is_http_file(path) then
        return nil
    end
    return editor
end

mc.macro {
    id = "send-request",
    area = "editor",
    key = "F5",
    priority = 60,
    description = "Send the HTTP request under the cursor; F5 again cancels it",
    menu = {
        path = "Command",
        label = "Send HTTP request",
        position = 900,
    },
    action = function(ev)
        local editor = http_editor(ev)
        if editor == nil then
            return mc.PASS
        end
        if current ~= nil then
            local r = http:call("cancel", { session = session, id = current.id })
            if r ~= nil and r.accepted then
                mc.ui.status(TITLE .. ": cancelling")
            end
            return mc.CONSUME
        end
        send(editor)
        return mc.CONSUME
    end,
}

mc.macro {
    id = "response-view",
    area = "editor",
    key = "F15",  -- Shift-F5, as the editor names it
    priority = 60,
    description = "Show the HTTP response formatted, raw or its head only",
    menu = {
        path = "Command",
        label = "HTTP response view",
        position = 901,
    },
    action = function(ev)
        if http_editor(ev) == nil and ev.key ~= nil then
            return mc.PASS
        end
        if shown == nil then
            mc.ui.status(TITLE .. ": no response yet")
            return mc.CONSUME
        end
        view = view % #VIEWS + 1
        render()
        mc.ui.status(TITLE .. ": " .. VIEWS[view])
        return mc.CONSUME
    end,
}

mc.macro {
    id = "save-response",
    area = "editor",
    description = "Save the body of the HTTP response into a file",
    menu = {
        path = "Command",
        label = "Save HTTP response...",
        position = 902,
    },
    action = function()
        save_response()
        return mc.CONSUME
    end,
}

mc.macro {
    id = "forget-values",
    area = "editor",
    description = "Forget the values typed for the {{variables}} of HTTP requests",
    menu = {
        path = "Command",
        label = "Forget HTTP values",
        position = 903,
    },
    action = function()
        values = {}
        mc.ui.status(TITLE .. ": the values typed are forgotten")
        return mc.CONSUME
    end,
}
