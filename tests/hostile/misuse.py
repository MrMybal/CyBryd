# tests/HostileTests.cpp: misuse(n) gives the standard library arguments it cannot use. Each call may fail, none may
# take the host down. -1 once there are no more.
import math
import struct
import time

calls = []


def add(fn, *args):
    calls.append(lambda: fn(*args))


numbers = [0, -1, 1e10, 32535216000, 1e15, -1e15, 1e300, math.nan, math.inf, -math.inf, 2**63, -(2**63)]
for code in range(1, 256):
    add(time.strftime, "%" + chr(code))
for text in ["%", "%%%", "", "%E", "%Ey", "%#", "%#c", "a\0b%", "\ud800", "%c" * 1000]:
    add(time.strftime, text)
for number in numbers:
    add(time.gmtime, number)
    add(time.localtime, number)
    add(time.ctime, number)
    add(lambda n: time.strftime("%Y", (n, 1, 1, 0, 0, 0, 0, 1, 0)), number)
    add(chr, number)
    add(lambda n: format(1.5, f"{n}.{n}f"), number)
add(lambda: "x" * -1)
add(lambda: "x" * 2**63)
add(struct.unpack, "Q", b"")
add(struct.pack, "99999999999999999999s", b"")
add(lambda: "%*d" % (2**64, 1))


def misuse(n):
    if n >= len(calls):
        return -1
    calls[n]()
    return 1


def fine():
    return 7
