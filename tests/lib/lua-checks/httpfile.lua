-- The reading of .http files by the REST client: what each case gives, line
-- for line.  Run as the entry of a package with the lib/ of rest.

local hf = require("httpfile")

local function parse(text)
    local file, err = hf.parse(text)
    assert(file ~= nil, err and (err.line .. ": " .. err.message))
    return file
end

local function fails(text, line, what)
    local file, err = hf.parse(text)
    assert(file == nil, "read: " .. text)
    assert(err.line == line, "line " .. tostring(err.line) .. " for " .. text)
    assert(err.message:find(what, 1, true), err.message)
end

-- two requests, the first without ###, variables, comments, a version
local f = parse(table.concat({
    "@host = https://api.example.com",     -- 1
    "# a comment",                         -- 2
    "GET {{host}}/users HTTP/1.1",         -- 3
    "Accept: application/json",            -- 4
    "// another",                          -- 5
    "",                                    -- 6
    "### Create",                          -- 7
    "POST {{host}}/users",                 -- 8
    "Content-Type: application/json",      -- 9
    "",                                    -- 10
    '{"name": "Alex"}',                    -- 11
    "",                                    -- 12
    "",                                    -- 13
}, "\n"))
assert(#f.requests == 2)
local r1, r2 = f.requests[1], f.requests[2]
assert(r1.method == "GET" and r1.url == "{{host}}/users" and r1.version == "1.1")
assert(r1.line == 3 and r1.first == 1 and r1.last == 6)
assert(#r1.headers == 1 and r1.headers[1].name == "Accept" and r1.headers[1].line == 4)
assert(r1.body == nil)
assert(r2.name == "Create" and r2.line == 8 and r2.first == 8)
assert(r2.body == '{"name": "Alex"}' and r2.body_line == 11)
assert(f.vars.host.value == "https://api.example.com" and f.vars.host.line == 1)

-- the request at the cursor: the line of ### is that of the request it starts
assert(hf.at(f, 1) == r1 and hf.at(f, 6) == r1)
assert(hf.at(f, 7) == r2 and hf.at(f, 13) == r2)

-- BOM, CRLF; the body keeps its bytes, CR LF and all, but its last end
f = parse("\239\187\191POST http://h/x\r\nX-A: 1\r\n\r\nline1\r\nline2\r\n\r\n")
r1 = f.requests[1]
assert(r1.method == "POST" and r1.url == "http://h/x")
assert(r1.headers[1].value == "1")
assert(r1.body == "line1\r\nline2", r1.body)

-- empty: no request; only comments: none either
assert(#parse("").requests == 0)
assert(#parse("### a\n# nothing\n\n").requests == 0)
assert(select(2, hf.at(parse(""), 1)) == "no request at this line")

-- what does not read
fails("@a = 1\n@a = 2\nGET http://h/\n", 2, "declared twice")
fails("@1a = 1\n", 1, "@name = value")
fails("GET\n", 1, "METHOD URL")
fails("GET http://h/ FTP/1\n", 1, "only a version")
fails("GET http://h/\nnot a header\n", 2, "Name: value")

-- the values: the file first, then the session, the environment by env:
f = parse("@a = A\nGET http://h/{{a}}/{{b}}?k={{env:HOME}}\nX: {{ b }}\n\n{{a}}{{b}}\n")
r1 = f.requests[1]
local out, err = hf.resolve(f, r1, {})
assert(out == nil and err.missing == "b" and err.line == 2, err.message)
out, err = hf.resolve(f, r1, { session = { a = "no", b = "B" } })
assert(out == nil and err.message:find("HOME"), err and err.message)
out = assert(hf.resolve(f, r1, {
    session = { a = "no", b = "B" },
    env = function(name) return name == "HOME" and "/home/u" or nil end,
}))
assert(out.url == "http://h/A/B?k=/home/u", out.url)
assert(out.headers[1].value == "B")
assert(out.body == "AB")
-- once: a value that holds {{...}} is not looked into again
f = parse("@a = {{b}}\n@b = x\nGET http://h/{{a}}\n")
out = assert(hf.resolve(f, f.requests[1], {}))
assert(out.url == "http://h/{{b}}", out.url)
-- secrets are not read yet
f = parse("GET http://h/{{secret:k}}\n")
out, err = hf.resolve(f, f.requests[1], {})
assert(out == nil and err.missing == nil and err.message:find("secret"))

-- Basic: user:password and user password as base64; base64 stays
assert(hf.base64("") == "" and hf.base64("f") == "Zg==" and hf.base64("fo") == "Zm8=")
assert(hf.base64("foo") == "Zm9v" and hf.base64("user:pass") == "dXNlcjpwYXNz")
f = parse("GET http://h/\nAuthorization: Basic user:pass\n" ..
    "### b\nGET http://h/\nAuthorization: basic user pass\n" ..
    "### c\nGET http://h/\nAuthorization: Basic dXNlcjpwYXNz\n" ..
    "### d\nGET http://h/\nAuthorization: Bearer abc\n")
local auth = {}
for i, r in ipairs(f.requests) do
    auth[i] = assert(hf.resolve(f, r, {})).headers[1].value
end
assert(auth[1] == "Basic dXNlcjpwYXNz", auth[1])
assert(auth[2] == "Basic dXNlcjpwYXNz", auth[2])
assert(auth[3] == "Basic dXNlcjpwYXNz", auth[3])
assert(auth[4] == "Bearer abc")
