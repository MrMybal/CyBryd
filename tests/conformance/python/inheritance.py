import cyngine


def main():
    d = cyngine.DerivedCounter()
    d.add(4)
    return d.doubleValue()
