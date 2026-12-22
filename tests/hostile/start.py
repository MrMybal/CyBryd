# tests/HostileTests.cpp: code that runs when the script is loaded, before the test lets it succeed or fail.
from cyngine import Counter, Gate

Gate.keep(lambda x: x + 100)
counter = Counter.new()
counter.changed.connect(lambda value: Gate.act(3))
Gate.act(7)


def bump():
    counter.add(1)


def leave():
    return 6
