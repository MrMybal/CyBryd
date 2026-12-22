-- tests/HostileTests.cpp: Gate.act(n) runs what the test decided (unload this script, reload it, ...).
function leave()
    Gate.act(1)
    Gate.act(2)
    return 5
end

function leaveAndFail()
    Gate.act(1)
    Gate.act(9) -- refused
    return 5
end

function cling(c)
    Gate.act(1)
    c.changed:connect(function(value)
        Gate.act(3)
    end)
    c:store(function(x)
        return x + 1
    end)
    return c:fire()
end

function listen(c)
    c.changed:connect(function(value)
        Gate.act(1)
        Gate.act(2)
    end)
end

function lend(c)
    c:store(function(x)
        Gate.act(1)
        Gate.act(2)
        return x + 1
    end)
end

function tie(c)
    return c.changed:connect(function(value)
        Gate.act(3)
    end)
end

function cut(c, id)
    c.changed:disconnect(id)
    return 1
end

-- Catches an error of C++ (or a recursion that is too deep), then fails for a reason of its own, or passes it on.
local function deep(n)
    return deep(n + 1) + 1
end

function swallow(how)
    local ok, e = pcall(how == 2 and deep or Gate.act, 9)
    if ok then
        return 0
    elseif how == 1 then
        error(e)
    end
    local nothing = nil
    return nothing.field
end
