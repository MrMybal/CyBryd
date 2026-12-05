local seen = -1

function bind(c)
    c.changed:connect(function(value)
        seen = value
    end)
end

function last()
    return seen
end
