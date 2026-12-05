function main()
    local c = Counter.new()
    c:add(5) -- times defaults to 1
    return c:add(2, 3)
end
