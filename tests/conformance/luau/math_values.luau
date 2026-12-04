function write(b)
    b.position = vector.create(1, 2, 3)
    b.size = Vec2.new(5, 6)
    b.color = Vec4.new(0.25, 0.5, 0.75, 1)
    b.rotation = Quat.new(0, 0, 0.6, 0.8)
    b.world = DVec3.new(4e12 + 0.5, -2, 3)
    b.mode = Mode.Run
    b.tag = "hero"
end

function world(b)
    return b.world.x
end

function size(b)
    return b.size.x + b.size.y
end

function rotation(b)
    return b.rotation.w
end

function mode(b)
    return b.mode
end

function cycle(b)
    return b:cycle()
end

function offset(b)
    return b:offset(vector.create(1, 1, 1))
end

function tag(b)
    return b.tag
end
