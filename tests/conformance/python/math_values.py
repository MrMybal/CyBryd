from cyngine import DVec3, Quat, Vec2, Vec3, Vec4
import cyngine


def write(b):
    b.position = Vec3(1, 2, 3)
    b.size = Vec2(5, 6)
    b.color = Vec4(0.25, 0.5, 0.75, 1)
    b.rotation = Quat(0, 0, 0.6, 0.8)
    b.world = DVec3(4e12 + 0.5, -2, 3)
    b.mode = cyngine.Mode.Run
    b.tag = "hero"


def world(b):
    return b.world.x


def size(b):
    return b.size.x + b.size.y


def rotation(b):
    return b.rotation.w


def mode(b):
    return b.mode


def cycle(b):
    return b.cycle()


def offset(b):
    return b.offset(Vec3(1, 1, 1))


def tag(b):
    return b.tag
