-- Each export only attempts the access; the host checks success or failure per profile.
function writeId(c)
    c.id = 1
end

function readSecret(c)
    return c.secret
end

function callHidden(c)
    return c:hiddenMethod()
end

function callAdmin(c)
    c:adminReset()
end

function useExtra()
    return Extra.ping()
end

function useUntagged()
    local u = Untagged.new()
    return u.x
end
