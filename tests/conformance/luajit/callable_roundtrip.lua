function main(c)
    return c:apply(function(x)
        return x + 1
    end)
end
