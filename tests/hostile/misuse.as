// tests/HostileTests.cpp: misuse(n) gives the standard library arguments it cannot use. Each call may fail, none may
// take the host down. -1 once there are no more.
const array<uint> counts = {0, 1, 50, 300, 0x7FFFFFFF, 0x80000000, 0xFFFFFFE2, 0xFFFFFFCE, 0xFFFFFFFF};
const array<double> numbers = {0, -1, 1e300, -1e300, 1e-300, 0.1};
const array<string> options = {"", "l", "0", "+", " ", "h", "H", "e", "E", "l0+ hHeE", "%n%n%s"};

int misuse(int n) {
    if (n < 0) {
        return -1;
    }
    uint i = uint(n);
    uint total = counts.length() * counts.length() * options.length();
    if (i < total) {
        const string option = options[i % options.length()];
        i /= options.length();
        const uint width = counts[i % counts.length()];
        const uint precision = counts[i / counts.length()];
        for (uint k = 0; k < numbers.length(); ++k) {
            formatFloat(numbers[k], option, width, precision);
        }
        formatInt(-1, option, width);
        formatUInt(uint64(-1), option, width);
        return 1;
    }
    i -= total;
    if (i < counts.length() * 11) {
        const uint count = counts[i % counts.length()];
        string text = "text";
        array<int> list = {1, 2, 3};
        switch (i / counts.length()) {
            case 0: text.insert(count, "x"); break;
            case 1: text.erase(count, int(count)); break;
            case 2: text.substr(count, int(count)); break;
            case 3: text[count] = 1; break;
            case 4: list.removeAt(count); break;
            case 5: list.insertAt(count, 1); break;
            case 6: list.removeRange(count, count); list.removeRange(1, count); break;
            case 7: list[count] = 1; break;
            case 8: parseInt("12", count); parseUInt("zz", count); break;
            case 9: list.sortAsc(count, count); break;
            default: text.findLast("t", int(count)); text.findLastOf("t", int(count)); text.findFirst("t", count); break;
        }
        return 1;
    }
    i -= counts.length() * 11;
    switch (i) {
        case 0: format("{"); return 1;
        case 1: format("{} {}", 1); return 1;
        case 2: format("}"); return 1;
        case 3: parseFloat(""); parseFloat("1e99999"); parseInt("-"); parseInt(""); return 1;
        case 4: join("a,b".split(","), ""); return 1;
        case 5: { int a = 0; scan("x 1 2", a); return 1; }
        case 6: { array<int> negative(uint(-1)); return 1; }
        case 7: { array<array<int>> nested(3, array<int>(uint(-1))); return 1; }
        case 8: { array<int> grown; grown.resize(uint(-1)); return 1; }
        case 9: { array<int> grown; grown.reserve(uint(-1)); return 1; }
        case 10: { int zero = 0; return 1 / zero; }
        case 11: { int zero = 0; int64 lowest = int64(1) << 63; return int(lowest / (zero - 1)); }
        case 12: { int zero = 0; return 1 % zero; }
    }
    return -1;
}

int fine() {
    return 7;
}
