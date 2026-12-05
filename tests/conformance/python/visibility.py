# Each export only attempts the access; the host checks success or failure per profile.
import cyngine


def writeId(c):
    c.id = 1


def readSecret(c):
    return c.secret


def callHidden(c):
    return c.hiddenMethod()


def callAdmin(c):
    c.adminReset()


def useExtra():
    return cyngine.Extra.ping()


def useUntagged():
    u = cyngine.Untagged()
    return u.x
