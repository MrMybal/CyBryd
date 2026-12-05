seen = -1


def bind(c):
    def on_changed(value):
        global seen
        seen = value

    c.changed.connect(on_changed)


def last():
    return seen
