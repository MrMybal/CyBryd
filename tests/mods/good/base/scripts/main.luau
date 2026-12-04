-- Base mod: onLoad returns a value the test checks.
local loaded = 0

function onLoad()
    loaded += 1
    return 10
end

function count()
    return loaded
end
