-- tests/HostileTests.cpp: misuse(n) gives the standard library arguments it cannot use. Each call may fail, none may
-- take the host down. -1 once there are no more.
local calls = {}
local function add(fn, ...)
    local args = { ... }
    local count = select("#", ...)
    table.insert(calls, function()
        return fn(unpack(args, 1, count))
    end)
end

local numbers = { 0, -1, 1e10, 32535215999, 32535216000, 1e15, -1e15, 1e300, -1e300, 0 / 0, 1 / 0, -1 / 0, 2 ^ 63 }
for byte = 1, 255 do
    add(os.date, "%" .. string.char(byte), 0)
    add(string.format, "%" .. string.char(byte), 1)
end
for _, format in ipairs({ "%", "%%%", "!%", "!", "", "%E", "%Ey", "%O", "%#c", "%-d", "a\0b%", string.rep("%c", 1000), "*t", "!*t" }) do
    add(os.date, format)
    for _, when in ipairs(numbers) do
        add(os.date, format, when)
    end
end
for _, format in ipairs({ "%Y", "!%Y", "%x %X %p", "!%G %V %j" }) do
    for _, when in ipairs(numbers) do
        add(os.date, format, when)
    end
end
for _, n in ipairs(numbers) do
    add(os.time, { year = n, month = 1, day = 1 })
    add(os.time, { year = 2000, month = n, day = n, hour = n, min = n, sec = n })
    add(os.difftime, n, -n)
    add(string.rep, "x", n)
    add(string.rep, "", n)
    add(string.sub, "text", n, -n)
    add(string.byte, "text", n, n)
    add(string.char, n)
    add(string.format, "%d %x %c %g %s", n, n, n, n, n)
    add(string.format, "%.99f %99.99e", n, n)
    add(table.concat, { "a", "b" }, ",", n, n)
    add(unpack, { 1 }, n, n + 1)
    add(unpack, { 1 }, 1, n)
    add(table.insert, { 1 }, n, 1)
    add(table.remove, { 1 }, n)
    add(math.random, n)
    add(math.random, -n, n)
    add(math.randomseed, n)
    add(math.ldexp, 1, n)
    add(tostring, n)
    add(tonumber, "10", n)
    add(select, n, 1, 2)
    add(bit.lshift, 1, n)
end
for _, text in ipairs({ "%5000d", "%.5000f", "%-+ #0999d", "%1$d", "%*d", "%n", "%lls", "\0" }) do
    add(string.format, text, 1)
end
for _, text in ipairs({ "string.rep('x')", "return", "\27LJ", "\27Lua" }) do
    add(tonumber, text, 36)
end
for _, pattern in ipairs({ "%", "[", "[]", "[^", "(", ")", "%1", "%b", "%bx", "%f", "%f[", string.rep("(", 40), "[a-", "[%", "(()%2)" }) do
    add(string.find, "text", pattern)
    add(string.gsub, "text", pattern, "%9")
    add(string.gsub, "text", pattern, "%")
end
add(string.gsub, "text", "t", "%9")
add(string.gsub, "text", "t", "%")
add(table.sort, { 3, 1, "a", {} })
add(table.sort, { 5, 4, 3, 2, 1 }, function() return true end)
add(tonumber, string.rep("9", 100000))
add(tonumber, "0x" .. string.rep("f", 100000))

function misuse(n)
    local call = calls[n + 1]
    if call == nil then
        return -1
    end
    call()
    return 1
end

function fine()
    return 7
end
