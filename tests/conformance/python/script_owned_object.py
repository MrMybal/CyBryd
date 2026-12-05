import cyngine

owned = None


def make():
    global owned
    owned = cyngine.Counter.new()
    return 1
