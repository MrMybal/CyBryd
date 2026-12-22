# tests/HostileTests.cpp: Gate.act(n) runs what the test decided (unload this script, reload it, ...).
from cyngine import Gate


def leave():
    Gate.act(1)
    Gate.act(2)
    return 5


def leaveAndFail():
    Gate.act(1)
    Gate.act(9)  # refused
    return 5


def cling(c):
    Gate.act(1)
    c.changed.connect(lambda value: Gate.act(3))
    c.store(lambda x: x + 1)
    return c.fire()


def listen(c):
    def on_changed(value):
        Gate.act(1)
        Gate.act(2)

    c.changed.connect(on_changed)


def lend(c):
    def stored(x):
        Gate.act(1)
        Gate.act(2)
        return x + 1

    c.store(stored)


def tie(c):
    return c.changed.connect(lambda value: Gate.act(3))


def cut(c, id):
    c.changed.disconnect(id)
    return 1


# Catches an error of C++, then fails for a reason of its own, or passes it on.
def swallow(how):
    try:
        Gate.act(9)
        return 0
    except Exception:
        if how == 1:
            raise
        return None.field
