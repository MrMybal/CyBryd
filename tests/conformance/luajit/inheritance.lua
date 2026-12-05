function main()
    local d = DerivedCounter.new()
    d:add(4)
    return d:doubleValue()
end
