-- REST client: F5 in a .http file sends the request under the cursor, its
-- text as the window has it, saved or not; the response comes in a window of
-- the viewer at the right.  F5 while it runs cancels it.  The transfer is the
-- http plugin's, in a thread of its own: the editor goes on meanwhile.

local httpfile = require("httpfile")

local http = mc.service("http")
local viewer = mc.service("viewer")

local json_ok, jsonparse = pcall(require, "jsonparse")
local view_ok, jsonview = pcall(require, "jsonview")

local TITLE = "REST"
local MAX_BODY = 16 * 1024 * 1024
local CHUNK = 64 * 1024

local session = nil   -- the token of our session of the service
local current = nil   -- { id, label, path }: the request whose response is wanted
local window = nil    -- the id of the window of the viewer with the response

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

-- The body as lines to show: JSON drawn by the view of the Preview, text as
-- it is, bytes only counted.
local function body_lines(result, body)
    local text = clean(body)
    if text == nil then
        return { string.format("(%d bytes, not text: not shown)", #body) }
    end
    local ctype = (header_of(result, "content-type") or ""):lower()
    local looks_json = ctype:find("json", 1, true) ~= nil or text:match("^%s*[%[{]") ~= nil
    if looks_json and json_ok and view_ok then
        local roots = jsonparse.parse(text)
        if roots ~= nil then
            local width = 80
            if window ~= nil then
                local info = viewer:call("info", { id = window })
                if info ~= nil and info.cols ~= nil then
                    width = info.cols
                end
            end
            return jsonview.view(roots, { width = width }).lines
        end
    end
    local lines = {}
    for line in (text .. "\n"):gmatch("(.-)\n") do
        lines[#lines + 1] = line
    end
    return lines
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

local function show_result(id, label)
    local result, err = http:call("result", { session = session, id = id })
    if result == nil then
        mc.ui.status(TITLE .. ": " .. tostring(err))
        return
    end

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
    lines[#lines + 1] = label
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
        lines[#lines + 1] = ""
        local body
        body, err = read_body(id, result.body_size)
        if body == nil then
            lines[#lines + 1] = "(the body cannot be read: " .. tostring(err) .. ")"
        else
            for _, line in ipairs(body_lines(result, body)) do
                lines[#lines + 1] = line
            end
            if result.body_size > MAX_BODY then
                lines[#lines + 1] = "(cut at " .. MAX_BODY .. " bytes)"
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
    mc.ui.status("")
end

------------------------------------------------------------------------

http:on("finished", function(args)
    if current == nil or args.id ~= current.id then
        -- an old one of ours, replaced by a newer; or of another script
        if session ~= nil then
            http:call("release", { session = session, id = args.id })
        end
        return
    end
    local done = current
    current = nil
    show_result(done.id, done.label)
    http:call("release", { session = session, id = done.id })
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
    local spec, rerr = httpfile.resolve(file, request)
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
    current = { id = r.id, label = request.method .. " " .. spec.url }
    mc.ui.status(TITLE .. ": " .. current.label .. "    F5 cancels")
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
        local editor = ev.editor or mc.editor.current()
        local path = editor ~= nil and editor:path() or nil
        if not is_http_file(path) then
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
