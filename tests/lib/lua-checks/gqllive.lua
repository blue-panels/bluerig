-- The subscriptions of GraphQL of the REST client: what each case gives.
-- Run as the entry of a package with the lib/ of rest.

local live = require("gqllive")
local gq = require("gqlfile")

local function is(got, want)
    assert(got == want, tostring(got) .. "\nis not\n" .. tostring(want))
end

------------------------------------------------------------------------
-- The request

is(live.url("https://h/graphql"), "wss://h/graphql")
is(live.url("HTTP://h/graphql"), "ws://h/graphql")
is(live.url("wss://h/ws"), "wss://h/ws")
is(live.url("{{base}}/graphql"), "{{base}}/graphql")

do
    local text = "# @endpoint https://h/graphql\n# @subscriptions wss://s/ws\n"
        .. "query Q { a }\nsubscription S { b }\n"
    local p = assert(gq.parse(text))
    local function request(k)
        local op = p.defs[k]
        return select(2, assert(gq.request(p.head, op, gq.query(op, text, "f", {}))))
    end
    is(request(1).url, "https://h/graphql")
    is(request(1).method, "POST")
    assert(not request(1).live)
    is(request(2).url, "wss://s/ws")
    assert(request(2).live)
    p.head.directives.subscriptions = nil
    is(request(2).url, "https://h/graphql")
end

do
    local spec, says = live.handshake({
        method = "GET", url = "https://h/graphql", body = '{"query": "q"}', timeout_ms = 5,
        headers = { { name = "Authorization", value = 'Bearer "a"' },
                    { name = "Content-Type", value = "application/json" } },
    })
    is(spec.url, "wss://h/graphql")
    is(spec.body, nil)
    is(spec.timeout_ms, 5)
    is(#spec.headers, 2)
    is(spec.headers[1].name, "Authorization")
    is(spec.headers[2].name .. ": " .. spec.headers[2].value,
       "Sec-WebSocket-Protocol: graphql-transport-ws")
    is(says.init, '{"type": "connection_init", "payload": {"Authorization": "Bearer \\"a\\"", '
        .. '"headers": {"Authorization": "Bearer \\"a\\""}}}')
    is(says.subscribe, '{"id": "1", "type": "subscribe", "payload": {"query": "q"}}')

    spec, says = live.handshake({ url = "ws://h/", body = "{}", headers = {} })
    is(says.init, '{"type": "connection_init"}')
    spec, says = live.handshake({ url = "ftp://h/", body = "{}", headers = {} })
    is(spec, nil)
    assert(says:find("ws://", 1, true))
end

------------------------------------------------------------------------
-- The conversation

local AT = os.time({ year = 2026, month = 12, day = 24, hour = 1, min = 31, sec = 2 })
local says = { init = "I", subscribe = "S" }

local function rule(text, width)
    return text .. " " .. ("─"):rep(width - utf8.len(text) - 1)
end

local function begun(feed, name, variables)
    local l = live.new(says, "wss://h/", name)
    live.begin(l, feed, variables)
    return l
end

do
    local f = live.feed()
    local l = begun(f, "Orders", "{\n  \"min\": 5\n}\n")
    is(live.status(l), "CONNECTING  Orders")
    is(live.lines(f, 80)[1], rule('── Orders { "min": 5 }', 80))
    is(live.lines(f, 80)[2], "Connecting to wss://h/")
    is(live.received(l, '{"type":"connection_ack"}', AT), "S")
    is(live.received(l, '{"type":"connection_ack"}', AT), nil)
    is(live.status(l, AT + 9), "LIVE  Orders  0 events  0:09")
    is(live.lines(f, 80)[2], "Connected to wss://h/, no events yet")
    is(live.received(l, '{"type":"ping"}', AT), '{"type": "pong"}')

    local answer, brought = live.received(l,
        '{"id":"1","type":"next","payload":{"data":{"orderCreated":{"id":17,"total":1.20}}}}', AT)
    is(answer, nil)
    is(brought.errors, nil)
    is(brought.event, '{ "data": { "orderCreated": { "id": 17, "total": 1.20 } } }')
    is(live.status(l, AT + 61), "LIVE  Orders  1 event  1:01")
    is(table.concat(live.lines(f, 80), "\n", 2),
       '01:31:02  { "orderCreated": { "id": 17, "total": 1.20 } }')
    -- too wide: drawn as a response, under its time
    is(table.concat(live.lines(f, 55), "\n", 2),
       '01:31:02  {\n            "orderCreated": { "id": 17, "total": 1.20 }\n          }')

    -- an event with errors shows all of it
    _, brought = live.received(l,
        '{"type":"next","payload":{"data":null,"errors":[{"message":"no"}]}}', AT + 1)
    is(brought.errors[1].message, "no")
    is(live.lines(f, 80)[3], '01:31:03  { "data": null, "errors": [{ "message": "no" }] }')

    live.received(l, '{"id":"1","type":"complete"}', AT + 3700)
    is(live.status(l, AT + 9999), "COMPLETED  Orders  2 events  1:01:40")
    is(live.lines(f, 80)[4], "02:32:42  Orders  completed by the server")
    -- the first end stays, and nothing comes after it
    live.finish(l, "CLOSED", "disconnected", AT + 4000)
    is(live.received(l, '{"type":"next","payload":{"data":{}}}', AT), nil)
    is(live.status(l), "COMPLETED  Orders  2 events  1:01:40")

    -- the next one goes on under it, counted by itself
    local n = begun(f, "Big", "{}")
    live.received(n, '{"type":"connection_ack"}', AT)
    live.received(n, '{"type":"next","payload":{"data":{"a":1}}}', AT)
    is(live.status(n, AT), "LIVE  Big  1 event  0:00")
    is(#live.lines(f, 80), 6)
    is(live.lines(f, 80)[5], rule("── Big", 80))
    is(live.text(f), '{ "orderCreated": { "id": 17, "total": 1.20 } }\n'
        .. '{ "data": null, "errors": [{ "message": "no" }] }\n{ "a": 1 }\n')

    -- emptied: the one that is open keeps its name
    live.clear(f)
    is(#live.lines(f, 80), 1)
    is(live.text(f), "")
    live.finish(n, "CLOSED", "disconnected", AT)
    live.clear(f)
    is(#live.lines(f, 80), 0)
end

do
    local f = live.feed()
    local l = begun(f, "Q")
    live.received(l, '{"type":"connection_ack"}', AT)
    local _, brought = live.received(l, '{"type":"error","payload":[{"message":"bad"}]}', AT)
    is(brought.errors[1].message, "bad")
    is(l.state, "ERROR")
    is(live.lines(f, 80)[2], "01:31:02  Q  refused by the server: bad")
end

-- what is no message of the protocol ends it
for _, text in ipairs({ "", "hello", "[1]", '{"type":"data"}', '{"type":5}' }) do
    local f = live.feed()
    local l = begun(f, "Q")
    is(live.received(l, text, AT), nil)
    is(l.state, "ERROR")
    assert(live.lines(f, 80)[2]:find("graphql-transport-ws", 1, true))
end

-- the last events are kept, all are counted; a subscription with none kept goes whole
do
    local f = live.feed()
    local function some(name, count)
        local l = begun(f, name)
        live.received(l, '{"type":"connection_ack"}', AT)
        for i = 1, count do
            live.received(l, '{"type":"next","payload":{"data":{"n":' .. i .. "}}}", AT)
        end
        return l
    end
    local a = some("A", 2)
    live.finish(a, "CLOSED", "disconnected", AT)
    local l = some("B", live.MAX_EVENTS + 1)
    local lines = live.lines(f, 80)
    is(#lines, live.MAX_EVENTS + 2)
    is(lines[1], "(3 events before are not kept)")
    is(lines[2], rule("── B", 80))
    is(lines[3], '01:31:02  { "n": 2 }')
    is(live.status(l, AT), "LIVE  B  501 events  0:00")
end

-- two at once: whose an event is, and the frame of both
do
    local f = live.feed()
    local function event(l, n)
        live.received(l, '{"type":"next","payload":{"data":{"n":' .. n .. "}}}", AT)
    end
    local a, b = begun(f, "A"), begun(f, "B")
    is(live.frame(f, AT), "LIVE 0  A ...  B ...")
    is(live.lines(f, 80)[3], "A: Connecting to wss://h/")
    live.received(a, '{"type":"connection_ack"}', AT)
    is(live.frame(f, AT), "LIVE 1  A 0  B ...")
    live.received(b, '{"type":"connection_ack"}', AT)
    event(a, 1)
    event(b, 2)
    event(a, 3)
    is(live.frame(f, AT), "LIVE 2  A 2  B 1")
    is(table.concat(live.lines(f, 80), "\n", 3), '01:31:02  A  { "n": 1 }\n01:31:02  B  { "n": 2 }\n'
        .. '01:31:02  A  { "n": 3 }')
    -- too wide: the name on a line of its own
    is(live.lines(f, 21)[3], "01:31:02  A  ")
    is(live.lines(f, 21)[4], '          { "n": 1 }')
    live.finish(b, "CLOSED", "disconnected", AT)
    is(live.frame(f, AT + 5), "LIVE  A  2 events  0:05")
    -- the one left is under the head of the other: named still, till the feed is emptied
    event(a, 4)
    is(table.concat(live.lines(f, 80), "\n", 6),
       '01:31:02  B  disconnected\n01:31:02  A  { "n": 4 }')
    live.clear(f)
    event(a, 5)
    is(table.concat(live.lines(f, 80), "\n", 2), '01:31:02  { "n": 5 }')
    live.finish(a, "CLOSED", "disconnected", AT)
    is(live.frame(f), "CLOSED  A  4 events  0:00")
end
