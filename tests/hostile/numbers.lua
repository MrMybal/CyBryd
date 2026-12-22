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
