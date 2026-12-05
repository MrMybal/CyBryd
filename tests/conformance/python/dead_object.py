kept = None


def keep(c):
    global kept
    kept = c


def poke():
    return kept.value
