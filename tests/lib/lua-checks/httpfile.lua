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

-- directives, files, checks and the values given on
f = parse(table.concat({
    "# @name upload",                                 -- 1
    "# @no-cookie-jar",                               -- 2
    "// @no-redirect",                                -- 3
    "POST http://h/up",                               -- 4
    "Content-Type: multipart/form-data; boundary=B",  -- 5
    "",                                               -- 6
    "--B",                                            -- 7
    "Content-Disposition: form-data; name=f",         -- 8
    "",                                               -- 9
    "< ./{{name}}.bin",                               -- 10
    "--B--",                                          -- 11
    "",                                               -- 12
    "?? status == 200",                               -- 13
    "",                                               -- 14
    ">> token = json $.token",                        -- 15
    "?? json $.ok == true",                           -- 16
}, "\n"))
r1 = f.requests[1]
assert(r1.name == "upload" and r1.directives["no-cookie-jar"] ~= nil)
assert(#r1.checks == 3, #r1.checks)
assert(r1.checks[1].kind == "check" and r1.checks[1].text == "status == 200" and r1.checks[1].line == 13)
assert(r1.checks[2].kind == "give" and r1.checks[2].name == "token" and r1.checks[2].text == "json $.token")
assert(r1.parts ~= nil and #r1.parts == 3, "parts")
assert(r1.parts[2].file == "./{{name}}.bin" and r1.parts[2].line == 10)
local asked
out = assert(hf.resolve(f, r1, {
    session = { name = "a" },
    read_file = function(path, line) asked = path .. ":" .. line; return "\0\1bin" end,
}))
assert(asked == "./a.bin:10", asked)
assert(out.body == "--B\nContent-Disposition: form-data; name=f\n\n\0\1bin\n--B--", out.body)
assert(out.cookies == false and out.redirect.follow == false)
-- a file that cannot be read: nothing goes
out, err = hf.resolve(f, r1, { session = { name = "a" }, read_file = function() return nil, "no" end })
assert(out == nil and err.line == 10 and err.message == "no")
-- a body that is a file, and nothing else
f = parse("POST http://h/\n\n< data.json\n")
out = assert(hf.resolve(f, f.requests[1], { read_file = function() return "{}" end }))
assert(out.body == "{}" and out.cookies == true, out.body)
fails("GET http://h/\n\n>> = x\n", 3, ">> name = what")
-- the checks right under the request line, or its headers: no empty line, no body
f = parse("GET http://h/\n?? status == 200\n### b\nGET http://h/\nA: 1\n>> t = json $.t\n")
assert(#f.requests[1].checks == 1 and f.requests[1].body == nil)
assert(#f.requests[2].headers == 1 and f.requests[2].checks[1].name == "t")
-- a header of Digest itself is sent as it is
f = parse('GET http://h/\nAuthorization: Digest username="bob", realm="r", nonce="n"\n')
out = assert(hf.resolve(f, f.requests[1], {}))
assert(out.auth == nil and #out.headers == 1, "a Digest header")

-- secrets: sent, never shown; Digest goes to libcurl
f = parse("GET http://h/?key={{secret:K}}&u={{user}}\nAuthorization: Digest {{user}} {{secret:P}}\n")
local display
out, display = hf.resolve(f, f.requests[1], {
    vars = { user = { value = "bob", secret = false } },
    secret = function(k) return ({ K = "s3cr3t", P = "pw" })[k] end,
})
assert(out.url == "http://h/?key=s3cr3t&u=bob", out.url)
assert(display.url == "http://h/?key={{secret:K}}&u=bob", display.url)
assert(#out.headers == 0 and out.auth.type == "digest" and out.auth.user == "bob" and out.auth.password == "pw")
-- a value of the private file of environments is shown as its name
f = parse("GET http://h/{{tok}}\n")
out, display = hf.resolve(f, f.requests[1], { vars = { tok = { value = "T", secret = true } } })
assert(out.url == "http://h/T" and display.url == "http://h/{{tok}}", display.url)
-- the file before the environment, the environment before the values typed
f = parse("@a = file\nGET http://h/{{a}}/{{b}}\n")
out = assert(hf.resolve(f, f.requests[1], {
    vars = { a = { value = "env" }, b = { value = "env" } }, session = { b = "typed" },
}))
assert(out.url == "http://h/file/env", out.url)
-- a value typed by the user is never saved: the url shown, of the history, has its {{name}}
do
    local typed = parse("GET http://h/{{key}}/items\n")
    local o, shown = hf.resolve(typed, typed.requests[1], { session = { key = "K1" } })
    assert(o.url == "http://h/K1/items" and shown.url == "http://h/{{key}}/items", shown.url)
end
-- a value given on by a request before wins over the file and the environment
out = assert(hf.resolve(f, f.requests[1], {
    vars = { b = { value = "env" } }, given = { a = "given", b = "given" },
}))
assert(out.url == "http://h/given/given", out.url)

-- the checks of a response
local ck = require("checks")
local resp = {
    status = 201, ms = 42.4,
    headers = { { name = "Content-Type", value = "application/json" } },
    body = '{"id": 7, "name": "Al\\u00e9", "items": [{"v": true}, {"v": null}], "s": "a\\"b"}',
}
local function holds(text)
    local ok, why = ck.check(resp, text)
    assert(ok, text .. ": " .. tostring(why))
end
local function fails_check(text, what)
    local ok, why = ck.check(resp, text)
    assert(not ok and tostring(why):find(what, 1, true), text .. ": " .. tostring(why))
end
holds("status == 201")
holds("status >= 200")
holds("status < 300")
holds("duration < 100")
holds("header content-type contains json")
holds("header Content-Type exists")
holds("json $.id == 7")
holds("json $.name == \"Al\195\169\"")
holds("json $.items[0].v == true")
holds("json $.items[1].v == null")
holds("json $.items exists")
holds("json $.s == a\"b")
holds("json $.name matches ^Al")
holds("body contains \"id\"")
fails_check("status == 200", "it is 201")
fails_check("header etag exists", "no header etag")
fails_check("json $.nothing == 1", "no nothing")
fails_check("json $.items[5] exists", "no [5]")
fails_check("status ~ 1", "no operator")
fails_check("json $.name < 3", "not numbers")
assert(ck.give(resp, "json $.id") == "7")
assert(ck.give(resp, "header content-type") == "application/json")
assert(select(2, ck.give({ body = "<x/>", headers = {} }, "json $.a")) == "the body is not JSON")

-- secrets.env and the environments
local env = assert(ck.parse_env(
    "# comment\nA=1\r\nB = two words \n\nC=x=y\nexport D=d\nE=\"q v\"\nF='s'\nexport=1\nG=\"$H\"\n"))
assert(env.A == "1" and env.B == "two words" and env.C == "x=y", env.B)
assert(env.D == "d" and env.E == "q v" and env.F == "s" and env.export == "1", env.E)
assert(env.G == "$H", "nothing is expanded")
assert(select(2, ck.parse_env("A=1\nnot a line\n")).line == 2)
local envs = assert(ck.parse_environments('{"dev": {"host": "h", "port": 80}, "prod": {"host": "p"}}'))
assert(envs.dev.host == "h" and envs.dev.port == "80" and envs.prod.host == "p")
assert(ck.parse_environments("{") == nil)
