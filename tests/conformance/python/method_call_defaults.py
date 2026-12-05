import cyngine


def main():
    c = cyngine.Counter()
    c.add(5)  # times defaults to 1
    return c.add(2, 3)
