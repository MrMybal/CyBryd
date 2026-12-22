-- tests/HostileTests.cpp: whole numbers of 64 bits come and go as they are.
function echo(x)
    return x
end

function fetch()
    return Gate.serial()
end

function known(id)
    local seen = { [Gate.serial()] = "it" }
    return id == Gate.serial() and seen[id] == "it" and Gate.same(id) and 1 or 0
end

-- What a script may do with a number too large to be one: the number of the first check that fails, else 0.
function large()
    local big, bigger = Int64.parse("9007199254740993"), Int64.parse("18446744073709551615")
    local least = Int64.parse("-9223372036854775808")
    local checks = {
        type(big) == "userdata" and tostring(big) == "9007199254740993" and tostring(least) == "-9223372036854775808",
        big ~= bigger and big == Int64.parse("9007199254740993") and rawequal(big, Int64.parse("9007199254740993")),
        big < bigger and least < big and big <= big and not (bigger < big) and not (big <= least),
        big:toNumber() == 9007199254740992 and least:toNumber() == -2 ^ 63,
        Int64.parse("9007199254740992") == 2 ^ 53 and Int64.parse("-5") == -5,
        not pcall(function() return big + 1 end) and not pcall(function() return big < 1 end),
        not pcall(Int64.parse, "18446744073709551616") and not pcall(Int64.parse, "-9223372036854775809"),
        not pcall(Int64.parse, "12x") and not pcall(Int64.parse, "") and not pcall(Int64.parse, "-") and not pcall(Int64.parse, {}),
        getmetatable(big) == "locked" and big.nothing == nil and not pcall(function() big.x = 1 end),
        not pcall(function() return big.toNumber(5) end) and not pcall(function() return big.toNumber() end),
    }
    for i, ok in ipairs(checks) do
        if not ok then
            return i
        end
    end
    return 0
end

-- Whatever the decimal point of the process: the number of the first check that fails, else 0.
function half()
    local checks = {
        1.5 * 2 == 3 and 2.5e-1 * 4 == 1,
        tostring(1.5) == "1.5" and ("" .. 1.5) == "1.5",
        tonumber("1.5") == 1.5 and "1.5" * 2 == 3 and tonumber(" -2.5e1 ") == -25 and tonumber("1,5") == nil,
        string.format("%.2f %g %5.1f %s", 1.5, 2.5, 3.5, 4.5) == "1.50 2.5   3.5 4.5",
        tostring(Vec2.new(1.5, 2)):find("1.5", 1, true) ~= nil,
        tostring(DVec3.new(0.5, 2, 3)):find("0.5", 1, true) ~= nil,
    }
    for i, ok in ipairs(checks) do
        if not ok then
            return i
        end
    end
    return 0
end

-- The same at each run of the game: what it draws, and the order of a table.
function draw()
    local parts, keys = {}, {}
    for i = 1, 8 do
        parts[i] = tostring(math.random(1000000))
    end
    for i = 1, 40 do
        keys["key" .. i] = i
    end
    for key in pairs(keys) do
        parts[#parts + 1] = key
    end
    return table.concat(parts, " ")
end
