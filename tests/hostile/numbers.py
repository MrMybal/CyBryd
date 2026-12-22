# tests/HostileTests.cpp: whole numbers of 64 bits come and go as they are.
from cyngine import Gate


def echo(x):
    return x


def fetch():
    return Gate.serial()


def known(id):
    seen = {Gate.serial(): "it"}
    return 1 if id == Gate.serial() and seen[id] == "it" and Gate.same(id) else 0
