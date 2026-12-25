-- The reading of .graphql files by the REST client: what each case gives.
-- Run as the entry of a package with the lib/ of rest.

local gq = require("gqlfile")

local function parse(text, base)
    local p, err = gq.parse(text, base)
    assert(p ~= nil, err and (err.line .. ": " .. err.message))
    return p
end

local function fails(text, line, what)
    local p, err = gq.parse(text)
    assert(p == nil, "read: " .. text)
    assert(err.line == line, "line " .. tostring(err.line) .. " for " .. text .. ": " .. err.message)
    assert(err.message:find(what, 1, true), err.message)
end

local function offset_of(text, needle, nth)
    local pos = 0
    for _ = 1, nth or 1 do
        pos = assert(text:find(needle, pos + 1, true), needle)
    end
    return pos
end

local function lines(t)
    return table.concat(t, "\n")
end

------------------------------------------------------------------------
-- The tokens

do
    local t = assert(gq.tokens('a "b \\" #c" """d \\""" e"""  # f\n -1.5e3 ...'))
    assert(#t == 5, #t)
    assert(t[1].kind == "name" and t[1].text == "a")
    assert(t[2].kind == "string" and t[2].text == '"b \\" #c"')
    assert(t[3].kind == "string" and t[3].text == '"""d \\""" e"""')
    assert(t[4].kind == "number" and t[4].text == "-1.5e3" and t[4].line == 2 and t[4].col == 2)
    assert(t[5].kind == "punct" and t[5].text == "...")
    -- a BOM, and a block string over lines keeps the lines after it right
    t = assert(gq.tokens('\239\187\191"""x\ny"""\nz'))
    assert(t[1].line == 1 and t[1].col == 4)
    assert(t[2].text == "z" and t[2].line == 3 and t[2].col == 1)
    local _, err = gq.tokens('a "b\n')
    assert(err.line == 1 and err.message:find("not closed", 1, true))
    _, err = gq.tokens('\n\n"""x')
    assert(err.line == 3 and err.message:find("block string", 1, true))
    _, err = gq.tokens("a ; b")
    assert(err.message:find("not of GraphQL", 1, true))
end

------------------------------------------------------------------------
-- The definitions

-- a value in braces among the variables is inside the operation
do
    local text = "query Q($f: Filter = {limit: 5}) { a(f: $f) { b } }\n"
    local p = parse(text)
    assert(#p.defs == 1, #p.defs)
    local d = p.defs[1]
    assert(d.kind == "query" and d.name == "Q" and d.s == 1 and d.e == #text - 1)
    assert(d.line == 1 and d.last == 1)
end

-- an operation without a name, inline fragments, spreads
do
    local p = parse("{ viewer { id ... on User { name } ... @include(if: true) { x } ...F } }\n"
        .. "fragment F on Viewer { ...G }\nfragment G on Viewer { id }\n")
    assert(#p.defs == 3)
    assert(p.defs[1].kind == "query" and p.defs[1].anonymous and p.defs[1].name == nil)
    assert(#p.defs[1].spreads == 1 and p.defs[1].spreads[1] == "F")
    assert(p.defs[2].kind == "fragment" and p.defs[2].name == "F" and p.defs[2].type == "Viewer")
    assert(p.defs[2].spreads[1] == "G")
    -- "query { a }" has no name either
    p = parse("query { a }")
    assert(p.defs[1].anonymous and p.defs[1].name == nil)
end

-- several definitions on one line: the cursor tells them apart by bytes
do
    local text = "query A { a } query B { b } fragment F on T { f }"
    local p = parse(text)
    assert(#p.defs == 3)
    assert(p.defs[1].line == 1 and p.defs[2].line == 1 and p.defs[3].line == 1)
    assert(gq.at(p, offset_of(text, "a }")).name == "A")
    assert(gq.at(p, offset_of(text, "b }")).name == "B")
    assert(gq.at(p, offset_of(text, "query B")).name == "B")
    local d, err = gq.at(p, offset_of(text, "f }"))
    assert(d == nil and err:find("Not an operation", 1, true))
end

-- the schema language is read over, and told
do
    local p = parse(lines({
        '"""',
        "An order",
        '"""',
        "type Order implements Node & Entity { id: ID! query: String }",
        "union U = A | B",
        "scalar Date",
        "extend type Order { x: Int }",
        "query Q { a }",
    }))
    local schema_text = p.text
    local kinds = {}
    for _, d in ipairs(p.defs) do
        kinds[#kinds + 1] = d.kind
    end
    assert(table.concat(kinds, " ") == "schema schema schema schema query", table.concat(kinds, " "))
    local d, err = gq.at(p, offset_of(schema_text, "implements"))
    assert(d == nil and err:find("schema language", 1, true), err)
end

-- what does not read
fails("query Q { a ", 1, "not closed")
fails("query Q { a )", 1, ") closes {")
fails("\n}", 2, "closes nothing")
fails("fragment on T { a }", 1, "fragment Name on Type")
fails("foo { a }", 1, "a definition starts with")

------------------------------------------------------------------------
-- The head and the blocks

local file = lines({
    "# @endpoint {{base}}/graphql",                   -- 1
    "# @header Authorization: Bearer {{token}}",      -- 2
    "# @header X-Trace: 1",                           -- 3
    "# @env dev",                                     -- 4
    "# @timeout 30",                                  -- 5
    "# a comment",                                    -- 6
    "",                                               -- 7
    "query Orders($first: Int = 10) {",               -- 8
    "  orders(first: $first) { ...OrderFields }",     -- 9
    "}",                                              -- 10
    "# @post {%",                                     -- 11
    "# {",                                            -- 12
    '#   "first": 5',                                 -- 13
    "# }",                                            -- 14
    "# %}",                                           -- 15
    "",                                               -- 16
    "# @pre {%",                                      -- 17
    "# req.url = req.url .. '?x=1'",                  -- 18
    "# %}",                                           -- 19
    "",                                               -- 20
    "mutation Cancel($id: ID!) { cancel(id: $id) { id } }", -- 21
    "",                                               -- 22
    "fragment OrderFields on Order { id ...Money }",  -- 23
    "fragment Money on Order { total }",              -- 24
    "",
})

local p = parse(file)
assert(p.head.endpoint == "{{base}}/graphql" and p.head.endpoint_line == 1)
assert(#p.head.headers == 2 and p.head.headers[1].name == "Authorization"
    and p.head.headers[1].value == "Bearer {{token}}" and p.head.headers[1].line == 2)
assert(p.head.env == "dev" and p.head.directives.timeout == "30")
local orders = p.defs[1]
assert(orders.name == "Orders" and orders.line == 8 and orders.last == 10)
assert(orders.post == '{\n  "first": 5\n}', orders.post)
-- those are of the file of variables, given by who sends it
orders.variables = '{\n  "first": 5\n}'
assert(orders.pre == "req.url = req.url .. '?x=1'")
assert(orders.tail_line == 19)

-- F5: in the operation, in its blocks; in a fragment; in the head and between
assert(gq.at(p, offset_of(file, "orders(")) == orders)
assert(gq.at(p, offset_of(file, '"first": 5')) == orders)
assert(gq.at(p, offset_of(file, "req.url")) == orders)
assert(gq.at(p, offset_of(file, "cancel(")).name == "Cancel")
local none, why = gq.at(p, offset_of(file, "total"))
assert(none == nil and why:find("Not an operation", 1, true))
none, why = gq.at(p, offset_of(file, "@env"))
assert(none == nil and why == "No operation under the cursor")
none, why = gq.at(p, offset_of(file, "\n\nmutation") + 1)
assert(none == nil and why == "No operation under the cursor")
-- the only operation of a file goes from anywhere
local one = parse("# @endpoint http://h\n\nquery Q { a }\n\nfragment F on T { b }\n")
assert(gq.at(one, 5).name == "Q")
assert(gq.at(one, #"# @endpoint http://h\n\n").name == "Q")

-- the blocks
fails("query Q { a }\n# @post {%\n{ \"a\": 1 }\n# %}\n", 3, "a line of the block @post is a comment")
fails("query Q { a }\n# @post {%\n# {}\n", 2, "has no end")
fails("# @post {%\n# {}\n# %}\nquery Q { a }\n", 1, "right after an operation")
fails("query Q { a }\nquery R { b }\n# @post {%\n# {}\n# %}\nfragment F on T { c }\n"
    .. "# @post {%\n# {}\n# %}\n", 7, "right after an operation")
fails("query Q { a }\n# x\n# @post {%\n# {}\n# %}\n", 3, "right after an operation")
fails("query Q { a }\n# @post {%\n# {}\n# %}\n# @post {%\n# {}\n# %}\n", 5, "already")
fails("query Q { a }\n# @headers {%\n# {}\n# %}\n", 2, "@pre or @post")

------------------------------------------------------------------------
-- The checks and the fragments

do
    local frags = assert(gq.fragments({ { path = "a.graphql", parsed = p } }))
    assert(frags.OrderFields ~= nil and frags.Money ~= nil)
    local order = assert(gq.closure(orders, frags))
    assert(#order == 2 and order[1].def.name == "Money" and order[2].def.name == "OrderFields")

    -- a fragment of another file, then one in two files
    local other = parse("fragment Extra on T { x }\n")
    local q = parse("query Q { ...Extra ...OrderFields }")
    frags = assert(gq.fragments({ { path = "q.graphql", parsed = q }, { path = "a.graphql", parsed = p },
                                  { path = "b.graphql", parsed = other } }))
    order = assert(gq.closure(q.defs[1], frags))
    assert(#order == 3 and order[1].file.path == "b.graphql")
    local _, err = gq.fragments({ { path = "a.graphql", parsed = p },
                                  { path = "c.graphql", parsed = parse("fragment Money on T { y }") } })
    assert(err == "The fragment Money is twice: a.graphql:24 and c.graphql:1", err)

    -- missing, round
    local _, merr = gq.closure(parse("query Q { ...Nope }").defs[1], {})
    assert(merr == "No fragment Nope (of Q)", merr)
    local round = parse("query Q { ...A }\nfragment A on T { ...B }\nfragment B on T { ...A }")
    local _, rerr = gq.closure(round.defs[1], assert(gq.fragments({ { parsed = round } })))
    assert(rerr == "The fragments go round: Q -> A -> B -> A", rerr)

    -- names twice, an operation without a name among others
    local _, derr = gq.fragments({ { path = "d", parsed = parse("query Q { a }\nquery Q { b }") } })
    assert(derr == "The operation Q is twice: lines 1 and 2", derr)
    local _, aerr = gq.fragments({ { path = "e", parsed = parse("{ a }\nquery Q { b }") } })
    assert(aerr:find("without a name is alone", 1, true), aerr)
end

------------------------------------------------------------------------
-- The query that goes, and the places of its errors

do
    local frags = assert(gq.fragments({ { path = "/w/a.graphql", parsed = p } }))
    local sent = gq.query(orders, file, "/w/a.graphql", assert(gq.closure(orders, frags)))
    assert(sent.query == lines({
        "query Orders($first: Int = 10) {",
        "  orders(first: $first) { ...OrderFields }",
        "}",
        "fragment Money on Order { total }",
        "fragment OrderFields on Order { id ...Money }",
    }), sent.query)
    -- line 2, column 3 of the query: line 9 of the file
    local at = assert(gq.locate(sent, 2, 3))
    assert(at.path == "/w/a.graphql" and at.line == 9 and at.column == 3)
    -- the fragments come from their own lines
    at = assert(gq.locate(sent, 5, 33))
    assert(at.line == 23 and at.column == 33)
    assert(gq.locate(sent, 9, 1) == nil)

    -- a definition in the middle of its line keeps its column
    -- an e with an acute accent, two bytes of UTF-8 and one character
    local text = 'query A { a } query B { c(x: "\195\169") b }'
    local two = parse(text)
    local sb = gq.query(two.defs[2], text, "x", {})
    assert(sb.query == 'query B { c(x: "\195\169") b }')
    at = assert(gq.locate(sb, 1, 21))  -- characters: the b after the e is the 21st
    assert(at.line == 1 and text:sub(at.column, at.column) == "b", at.column)
end

-- a selection read by itself: its places are those of the file
do
    local text = "# @endpoint x\n\n  query S { a }\n"
    local start = offset_of(text, "query S")
    local sel = parse(text:sub(start), { line = 3, col = 3 })
    local op = assert(gq.selected(sel))
    assert(op.name == "S" and op.line == 3 and op.col == 3)
    local sent = gq.query(op, sel.text, "x", {})
    local at = assert(gq.locate(sent, 1, 11))
    assert(at.line == 3 and at.column == 13)
    assert(select(2, gq.selected(parse("query A { a } query B { b }"))) == "Select one operation")
    assert(select(2, gq.selected(parse("fragment F on T { a }"))) == "No operation in the selection")
end

------------------------------------------------------------------------
-- The request

do
    local frags = assert(gq.fragments({ { parsed = p } }))
    local sent = gq.query(orders, file, nil, assert(gq.closure(orders, frags)))
    local f, req = assert(gq.request(p.head, orders, sent))
    assert(#f.requests == 1 and f.requests[1] == req)
    assert(req.method == "POST" and req.url == "{{base}}/graphql" and req.line == 8)
    assert(req.name == "Orders" and req.directives.timeout == "30")
    assert(#req.headers == 3 and req.headers[3].name == "Content-Type"
        and req.headers[3].value == "application/json")
    assert(req.body:find('^{"query": "query Orders%(%$first: Int = 10%) {\\n  orders'), req.body)
    assert(req.body:find(', "operationName": "Orders", "variables": {\n  "first": 5\n}}$'), req.body)

    -- no name, no variables; no endpoint
    local anon = parse("# @endpoint http://h\n{ a }")
    local _, r2 = assert(gq.request(anon.head, anon.defs[1], gq.query(anon.defs[1], anon.text, nil, {})))
    assert(r2.body == '{"query": "{ a }"}' and r2.name == "(anonymous)", r2.body)
    local bare = parse("{ a }")
    local nf, nerr = gq.request(bare.head, bare.defs[1], gq.query(bare.defs[1], bare.text, nil, {}))
    assert(nf == nil and nerr:find("No endpoint", 1, true))
    assert(gq.json_string('a"\\\n\1') == '"a\\"\\\\\\n\\u0001"')
end

-- the errors of a response
do
    local errs = gq.errors({ data = { a = 1 }, errors = {
        { message = "Cannot query field \"cus\"", locations = { { line = 2, column = 9 } },
          path = { "orders", 0, "cus" } },
        { message = "no place" },
    } })
    assert(#errs == 2)
    assert(errs[1].message == 'Cannot query field "cus"' and errs[1].path == "orders.0.cus")
    assert(errs[1].locations[1].line == 2 and errs[1].locations[1].column == 9)
    assert(#errs[2].locations == 0)
    assert(gq.errors({ data = {} }) == nil)
end

------------------------------------------------------------------------
-- Writing back

-- an operation taken out with its blocks and the empty line after it
do
    local out = gq.remove(file, orders)
    assert(out:find("^# @endpoint") and not out:find("Orders", 1, true) and not out:find("@pre", 1, true))
    assert(out:find("# a comment\n\nmutation Cancel", 1, true), out)
end

return true
