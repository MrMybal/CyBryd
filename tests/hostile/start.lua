-- tests/HostileTests.cpp: code that runs when the script is loaded, before the test lets it succeed or fail.
Gate.keep(function(x)
    return x + 100
end)
local counter = Counter.new()
counter.changed:connect(function(value)
    Gate.act(3)
end)
Gate.act(7)

function bump()
    counter:add(1)
end

function leave()
    return 6
end
