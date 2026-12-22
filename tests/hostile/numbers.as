// tests/HostileTests.cpp: whole numbers of 64 bits come and go as they are, and none is cut to fit.
int64 echo(int64 x) { return x; }
uint64 fetch() { return Gate::serial(); }
int known(uint64 id) { return id == Gate::serial() && Gate::same(id) ? 1 : 0; }

int tiny(int8 x) { return x; }
int small(uint16 x) { return x; }
int whole(int x) { return x; }
uint64 natural(uint64 x) { return x; }
float real(float x) { return x; }

// Whatever the decimal point of the process: the number of the first check that fails, else 0.
int half() {
    if (1.5 * 2 != 3) return 1;
    if ("" + 1.5 != "1.5") return 2;
    if (parseFloat("1.5") != 1.5) return 3;
    if (formatFloat(1.5, "", 0, 2) != "1.50") return 4;
    return 0;
}
