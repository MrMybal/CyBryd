local kept

function keep(c)
    kept = c
end

function poke()
    return kept.value
end
