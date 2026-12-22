// tests/HostileTests.cpp: attack(n) changes an array from the methods that the array itself calls, or while one of its
// elements is in use. The call may fail; the array must stay whole. -1 once there are no more attacks.
array<Item> items;
array<Item@> handles;
array<string> texts;
string word = "word";
int now = -1;   // the operation the methods of Item change the array from, -1 for none
int change = 0; // what they do then
int turn = 0;

enum From { Compare, Equal, Destroy, Create, Copy }

void meddle(int from) {
    if (now != from) {
        return;
    }
    now = -1;
    try {
        switch (change) {
            case 0: items.resize(0); handles.resize(0); break;
            case 1: items.resize(5000); handles.resize(5000); break;
            case 2: items.removeAt(0); handles.removeAt(0); break;
            case 3: { array<Item> none; items = none; array<Item@> nobody; handles = nobody; break; }
            case 4: items.reserve(9000); handles.reserve(9000); break;
            default:
                for (uint i = 0; i < handles.length(); ++i) {
                    @handles[i] = null;
                }
                break;
        }
    } catch {
    }
    now = from;
}

class Item {
    int value = ++turn;
    string text = "some text that is too long to be held in the string itself";
    Item() { meddle(From::Create); }
    ~Item() { meddle(From::Destroy); }
    int opCmp(const Item &in other) const { meddle(From::Compare); return ++turn % 3 - 1; }
    bool opEquals(const Item &in other) const { meddle(From::Equal); return ++turn % 5 != 0; }
    Item &opAssign(const Item &in other) { meddle(From::Copy); value = other.value; return this; }
}

string shrink() {
    texts.resize(0);
    texts.resize(3);
    items.resize(0);
    word = "a new word, longer than what a string holds without memory of its own";
    return "x";
}

int number() {
    shrink();
    return 1;
}

void fill() {
    now = -1;
    items.resize(0);
    handles.resize(0);
    items.resize(40);
    for (uint i = 0; i < 40; ++i) {
        handles.insertLast(Item());
    }
    texts.resize(3);
    texts[0] = "a text that is too long to be held in the string itself";
}

int attack(int n) {
    const int operations = 20, changes = 6;
    if (n >= operations * changes) {
        return -1;
    }
    fill();
    change = n % changes;
    array<Item> other = items;
    Item one;
    switch (n / changes) {
        case 0: now = From::Compare; items.sortAsc(); break;
        case 1: now = From::Compare; items.sortDesc(3, 20); break;
        case 2: now = From::Compare; handles.sortAsc(); break;
        case 3: now = From::Compare;
                items.sort(function(const Item &in a, const Item &in b) { meddle(From::Compare); return true; }); break;
        case 4: now = From::Equal; items.find(one); break;
        case 5: now = From::Equal; handles.find(one); break;
        case 6: now = From::Equal; if (items == other) { return 1; } break;
        case 7: now = From::Equal; if (other == items) { return 1; } break;
        case 8: now = From::Copy; items = other; break;
        case 9: now = From::Copy; other = items; break;
        case 10: now = From::Copy; items.insertAt(1, other); break;
        case 11: now = From::Copy; items.insertAt(1, items); break;
        case 12: now = From::Copy; items.insertLast(one); break;
        case 13: now = From::Create; items.resize(100); break;
        case 14: now = From::Destroy; items.resize(10); break;
        case 15: now = From::Destroy; items.removeRange(2, 30); break;
        case 16: now = From::Destroy; handles.resize(1); break;
        case 17: now = From::Destroy; { array<Item> last = items; last.resize(2); } break;
        case 18: now = From::Create; { array<Item> more(50); } break;
        default:
            switch (change) {
                case 0: texts[0] += shrink(); break;
                case 1: texts[0].insert(0, shrink()); break;
                case 2: word += shrink(); break;
                case 3: texts[0].substr(number(), 3); break;
                case 4: texts[0] = shrink() + texts[0]; break;
                default: items[0].value += number(); break;
            }
            break;
    }
    return 1;
}

// Every element of the array is there and can be used.
int whole() {
    now = -1;
    int sum = 0;
    for (uint i = 0; i < items.length(); ++i) {
        sum += items[i].value + int(items[i].text.length());
    }
    for (uint i = 0; i < handles.length(); ++i) {
        if (handles[i] !is null) {
            sum += handles[i].value + int(handles[i].text.length());
        }
    }
    for (uint i = 0; i < texts.length(); ++i) {
        sum += texts[i].length();
    }
    return sum < 0 ? 0 : 1;
}

// A sort still sorts, whatever the size and the type, and ties keep their order.
class Ranked {
    int rank;
    int place;
    int opCmp(const Ranked &in other) const { return rank - other.rank; }
}

int sorts() {
    now = -1;
    for (uint size = 0; size < 70000; size = size * 3 + 1) {
        array<int> ints(size);
        array<uint8> bytes(size);
        array<double> doubles(size);
        uint seed = 12345 + size;
        for (uint i = 0; i < size; ++i) {
            seed = seed * 1103515245 + 12345;
            ints[i] = int(seed) >> 8;
            bytes[i] = uint8(seed >> 16);
            doubles[i] = i % 100 == 7 ? notANumber() : double(int(seed)) / 3;
        }
        ints.sortAsc();
        bytes.sortDesc();
        doubles.sortAsc();
        bool numbers = true;
        for (uint i = 1; i < size; ++i) {
            if (ints[i - 1] > ints[i] || bytes[i - 1] < bytes[i]) {
                return 0;
            }
            if (doubles[i] != doubles[i]) {
                numbers = false; // not-a-numbers are last
            } else if (!numbers || doubles[i - 1] > doubles[i]) {
                return 0;
            }
        }
        if (size > 5000) {
            continue;
        }
        array<Ranked> ranked(size);
        for (uint i = 0; i < size; ++i) {
            ranked[i].rank = ints[(i * 7) % size] % 10;
            ranked[i].place = i;
        }
        ranked.sortAsc();
        for (uint i = 1; i < size; ++i) {
            if (ranked[i - 1].rank > ranked[i].rank ||
                (ranked[i - 1].rank == ranked[i].rank && ranked[i - 1].place > ranked[i].place)) {
                return 0;
            }
        }
    }
    return 1;
}

double notANumber() {
    double large = 1e308;
    large *= 10;
    return large - large;
}
