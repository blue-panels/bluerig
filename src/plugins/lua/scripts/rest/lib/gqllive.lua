-- A subscription of GraphQL over a WebSocket, the protocol
-- graphql-transport-ws of the library graphql-ws: what goes to the server,
-- what came from it, and the lines of its events.  Nothing here touches the
-- network or a window: init.lua gives the texts that come, and sends those
-- it gets back.
--
--   ours                                  the server's
--   connection_init, the headers in it    connection_ack
--   subscribe, the query                  next, an event; error; complete
--   pong                                  ping

local jsonparse = require("jsonparse")
local jsonview = require("jsonview")
local checks = require("checks")
local gqlfile = require("gqlfile")

local M = {}

M.PROTOCOL = "graphql-transport-ws"
M.MAX_EVENTS = 500  -- the last events kept, of all the subscriptions together
M.ID = "1"          -- of the one subscription of a socket

local STAMP = 10    -- the columns of "01:31:02  "

------------------------------------------------------------------------

-- The URL of the socket for that of an endpoint: https is wss, http is ws
function M.url(url)
    return (url:gsub("^([hH][tT][tT][pP])([sS]?)://", function(_, secure)
        return secure ~= "" and "wss://" or "ws://"
    end))
end

-- The request of start () for a subscription, made of the one that would post
-- it, and the texts to say once the socket is open; nil and a message.  A
-- server reads the headers of the handshake, or the payload of
-- connection_init, by their names or in an object "headers": they go in all
-- of them
function M.handshake(spec)
    local out = {}
    for k, v in pairs(spec) do
        out[k] = v
    end
    out.url = M.url(spec.url)
    if not out.url:lower():match("^wss?://") then
        return nil, "A subscription goes to ws:// or wss://: # @subscriptions URL"
    end
    out.method, out.body, out.redirect, out.http_version = "GET", nil, nil, nil
    out.headers = {}
    local fields = {}
    local protocol = false
    for _, h in ipairs(spec.headers or {}) do
        local name = h.name:lower()
        if name ~= "content-type" then
            out.headers[#out.headers + 1] = h
            if name == "sec-websocket-protocol" then
                protocol = true
            else
                fields[#fields + 1] = gqlfile.json_string(h.name) .. ": "
                    .. gqlfile.json_string(h.value)
            end
        end
    end
    if not protocol then
        out.headers[#out.headers + 1] = { name = "Sec-WebSocket-Protocol", value = M.PROTOCOL }
    end
    local init = '{"type": "connection_init"}'
    if #fields > 0 then
        local all = table.concat(fields, ", ")
        init = '{"type": "connection_init", "payload": {' .. all .. ', "headers": {' .. all .. "}}}"
    end
    return out, {
        init = init,
        subscribe = '{"id": "' .. M.ID .. '", "type": "subscribe", "payload": ' .. spec.body .. "}",
    }
end

------------------------------------------------------------------------

-- The feed: what the subscriptions of the window have brought, as it came.
-- Its items: { head = name, variables }, an event { time, node, text, name },
-- the name when it is not plain whose it is, { time, name, note = why the
-- subscription has ended }
function M.feed()
    return {
        items = {}, events = 0, lost = 0,
        open = {},   -- the subscriptions not over, in the order they were made
        last = nil,  -- the one begun or ended last
        under = nil, -- the one of the last head
    }
end

-- The name of a subscription for its events: with another open, or under the head of another
local function name_in(live)
    local feed = live.feed
    return (#feed.open > 1 or feed.under ~= live) and live.name or nil
end

local function put(feed, item)
    local items = feed.items
    items[#items + 1] = item
    if item.node ~= nil then
        feed.events = feed.events + 1
    end
    -- the oldest go, the name of their subscription with the last of them
    while feed.events > M.MAX_EVENTS do
        local k = (items[1].head ~= nil and items[2].head == nil) and 2 or 1
        if table.remove(items, k).node ~= nil then
            feed.events, feed.lost = feed.events - 1, feed.lost + 1
        end
    end
end

-- Its events from now on go to feed, under its name; variables: its JSON
function M.begin(live, feed, variables)
    live.feed = feed
    live.variables = (variables or ""):gsub("%s+", " "):match("^ ?(.-) ?$")
    put(feed, { head = live.name, variables = live.variables })
    feed.open[#feed.open + 1] = live
    feed.last, feed.under = live, live
end

-- The feed emptied: the subscriptions open go on in it
function M.clear(feed)
    feed.items, feed.events, feed.lost = {}, 0, 0
    for _, live in ipairs(feed.open) do
        put(feed, { head = live.name, variables = live.variables })
        feed.under = live
    end
end

-- A subscription: says of handshake (), where the URL to show, name of the operation
function M.new(says, where, name)
    return {
        says = says, where = where, name = name,
        state = "CONNECTING",  -- then LIVE; then COMPLETED, CLOSED or ERROR
        count = 0,             -- the events that came
        feed = nil,            -- where they go: begin ()
        since = nil, till = nil,  -- os.time () of LIVE and of the end
    }
end

function M.over(live)
    return live.till ~= nil
end

-- The end: state COMPLETED, CLOSED or ERROR, and why.  The first one stays
function M.finish(live, state, why, now)
    if not M.over(live) then
        live.state, live.till = state, now or os.time()
        local feed = live.feed
        put(feed, { time = live.till, note = why, name = live.name })
        for i, other in ipairs(feed.open) do
            if other == live then
                table.remove(feed.open, i)
                break
            end
        end
        feed.last = live
    end
end

-- The value of name in the object node; nil when there is none
local function member(node, name)
    for _, m in ipairs(node ~= nil and node.t == "object" and node.members or {}) do
        if m.value.name == name then
            return m.value
        end
    end
    return nil
end

local function word(node)
    local value = node ~= nil and node.t == "string" and checks.value_of(node) or nil
    return type(value) == "string" and value or nil
end

-- JSON on one line, its values as they were written
local function one_line(node)
    local parts = {}
    if node.t == "object" then
        for i, m in ipairs(node.members) do
            parts[i] = m.key.raw .. ": " .. one_line(m.value)
        end
        return #parts == 0 and "{}" or "{ " .. table.concat(parts, ", ") .. " }"
    elseif node.t == "array" then
        for i, item in ipairs(node.items) do
            parts[i] = one_line(item)
        end
        return "[" .. table.concat(parts, ", ") .. "]"
    end
    return node.raw
end

-- A text of the server.  Returns the text to answer with, or nil; and what
-- it brought, or nil: { event = the JSON of the payload, errors = the value
-- of its errors }, an event or the errors that ended it
function M.received(live, text, now)
    now = now or os.time()
    if M.over(live) then
        return nil
    end
    local roots = jsonparse.parse(text)
    local root = roots ~= nil and roots[1] or nil
    local kind = word(member(root, "type"))
    local payload = member(root, "payload")
    if kind == "connection_ack" then
        if live.state ~= "CONNECTING" then
            return nil
        end
        live.state, live.since = "LIVE", now
        return live.says.subscribe
    elseif kind == "ping" then
        return '{"type": "pong"}'
    elseif kind == "pong" or kind == "ka" then
        return nil
    elseif kind == "next" and payload ~= nil then
        -- the data alone, as the user asked for it; with errors all of it
        local data, errors = member(payload, "data"), member(payload, "errors")
        local node = (data ~= nil and errors == nil) and data or payload
        live.count = live.count + 1
        put(live.feed, { time = now, node = node, text = one_line(node), name = name_in(live) })
        return nil, { event = one_line(payload),
                      errors = errors ~= nil and checks.value_of(errors) or nil }
    elseif kind == "error" then
        local errors = payload ~= nil and checks.value_of(payload) or nil
        errors = type(errors) == "table" and errors or {}
        local first = type(errors[1]) == "table" and errors[1].message or nil
        M.finish(live, "ERROR", "refused by the server"
            .. (type(first) == "string" and ": " .. first:gsub("%s+", " ") or ""), now)
        return nil, { errors = errors }
    elseif kind == "complete" then
        M.finish(live, "COMPLETED", "completed by the server", now)
        return nil
    end
    M.finish(live, "ERROR", "no message of " .. M.PROTOCOL .. ": " .. text:sub(1, 200), now)
    return nil
end

------------------------------------------------------------------------

-- "0:09", "12:40", "1:02:03"
local function duration(seconds)
    seconds = math.max(0, seconds)
    if seconds >= 3600 then
        return string.format("%d:%02d:%02d", seconds // 3600, seconds // 60 % 60, seconds % 60)
    end
    return string.format("%d:%02d", seconds // 60, seconds % 60)
end

-- "LIVE  Orders  2 events  0:09", for the frame
function M.status(live, now)
    if live.since == nil then
        return live.state .. "  " .. live.name
    end
    return string.format("%s  %s  %d %s  %s", live.state, live.name, live.count,
        live.count == 1 and "event" or "events",
        duration((live.till or now or os.time()) - live.since))
end

-- The state of all the feed: of the one that is open, or was last; of more
-- than one, "LIVE 2  Orders 2  Big 1", their events
function M.frame(feed, now)
    if #feed.open < 2 then
        local live = feed.open[1] or feed.last
        return live ~= nil and M.status(live, now) or ""
    end
    local parts, count = {}, 0
    for i, live in ipairs(feed.open) do
        count = count + (live.since ~= nil and 1 or 0)
        parts[i] = live.name .. " " .. (live.since ~= nil and live.count or "...")
    end
    return "LIVE " .. count .. "  " .. table.concat(parts, "  ")
end

-- The line between two subscriptions, across the window: the name and the variables
local function rule(item, width)
    local text = "── " .. item.head
    if item.variables ~= "" and item.variables ~= "{}" then
        text = text .. " " .. item.variables
    end
    local cols = utf8.len(text) or #text
    return text .. " " .. ("─"):rep(math.max(2, width - cols - 1))
end

-- The feed as lines for a window of width columns, the last at the end: an
-- event on a line when it fits, else drawn as a response is; then what those
-- with no event wait for
function M.lines(feed, width)
    local out = {}
    if feed.lost > 0 then
        out[1] = string.format("(%d events before are not kept)", feed.lost)
    end
    for _, e in ipairs(feed.items) do
        local stamp = e.time ~= nil and os.date("%H:%M:%S", e.time) .. "  " or ""
        if e.name ~= nil then
            stamp = stamp .. e.name .. "  "
        end
        local cols = utf8.len(stamp) or #stamp
        if e.head ~= nil then
            out[#out + 1] = rule(e, width)
        elseif e.note ~= nil then
            out[#out + 1] = stamp .. e.note
        elseif (utf8.len(e.text) or #e.text) + cols <= width then
            out[#out + 1] = stamp .. e.text
        else
            -- under the time, a long name takes no room from it
            local lines = jsonview.view({ e.node }, { width = width - STAMP }).lines
            if e.name ~= nil then
                out[#out + 1] = stamp
            end
            for i, line in ipairs(lines) do
                out[#out + 1] = (i == 1 and e.name == nil and stamp or (" "):rep(STAMP)) .. line
            end
        end
    end
    for _, live in ipairs(feed.open) do
        local name = name_in(live) ~= nil and live.name .. ": " or ""
        if live.since == nil then
            out[#out + 1] = name .. "Connecting to " .. live.where
        elseif live.count == 0 then
            out[#out + 1] = name .. "Connected to " .. live.where .. ", no events yet"
        end
    end
    return out
end

-- The events as a text to keep, a JSON on each line
function M.text(feed)
    local out = {}
    for _, e in ipairs(feed.items) do
        if e.node ~= nil then
            out[#out + 1] = e.text .. "\n"
        end
    end
    return table.concat(out)
end

return M
