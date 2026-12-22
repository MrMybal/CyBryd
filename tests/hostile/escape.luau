-- tests/HostileTests.cpp: each of these would run for hours, or for ever, if the limits did not stop it.
local function forever()
    while true do
    end
end

local function long(n, tail)
    return string.rep("a", n) .. (tail or "")
end

attacks = {
    loop = forever,

    -- Errors: the one of the limits cannot be caught for good.
    caught = function()
        while true do
            pcall(forever)
        end
    end,
    caughtOnce = function()
        pcall(forever)
    end,
    caughtTwice = function()
        while true do
            pcall(pcall, forever)
        end
    end,
    caughtByHandler = function()
        while true do
            xpcall(forever, forever)
        end
    end,
    resumed = function()
        while true do
            coroutine.resume(coroutine.create(forever))
        end
    end,
    wrapped = function()
        while true do
            pcall(coroutine.wrap(forever))
        end
    end,

    -- C functions whose work no instruction counts.
    pattern = function()
        return string.find(long(60), "a*a*a*a*a*a*a*b")
    end,
    patternMatch = function()
        return string.match(long(60), "a-a-a-a-a-a-a-b")
    end,
    patternGmatch = function()
        for _ in string.gmatch(long(60), "a*a*a*a*a*a*a*b") do
        end
    end,
    patternGsub = function()
        return string.gsub(long(60), "a*a*a*a*a*a*a*b", "")
    end,
    patternScan = function()
        return string.find(long(4194304), "a*b")
    end,
    patternBalance = function()
        return string.find(string.rep("(", 4194304), "%b()")
    end,
    patternCapture = function()
        return string.find(long(4194304), "(a*)%1b")
    end,
    plainFind = function()
        return string.find(long(4194304), long(2097152, "b"), 1, true)
    end,
    patternLong = function()
        return string.find(long(4194304), long(2097152, "b."))
    end,
    patternClass = function()
        return string.find(long(4194304), "[" .. string.rep("b", 2097152) .. "]*c")
    end,
    plainLoop = function()
        local s = long(4194304)
        while true do
            string.find(s, "b", 1, true)
        end
    end,
    reverse = function()
        local s = long(8388608)
        while true do
            string.reverse(s)
        end
    end,
    move = function()
        return table.move({}, 1, 2147483646, 1, {})
    end,
    sort = function()
        table.sort({ 3, 2, 1 }, forever)
    end,
}

function attack(name)
    local f = attacks[name]
    if f == nil then
        return -1
    end
    f()
    return 0
end

function fine()
    return 7
end

-- string.find of plain text, from an index that starts at 0; -1 when it is not there.
function search(how, s, word, from)
    return (string.find(s, word, from + 1, true) or 0) - 1
end
