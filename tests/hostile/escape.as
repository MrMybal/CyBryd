// tests/HostileTests.cpp: each of these would run for hours, or for ever, if the limits did not stop it.
void forever() {
    while (true) {
    }
}

string zeros(uint n) {
    string s;
    s.resize(n);
    return s;
}

int attack(const string &in name) {
    if (name == "loop") {
        forever();
    } else if (name == "caught") {
        while (true) {
            try {
                forever();
            } catch {
            }
        }
    } else if (name == "insertFront" || name == "removeFront" || name == "sortBig" || name == "findInTable" ||
               name == "copyArray" || name == "reverseArray") {
        array<int> a(4194304), b;
        while (true) {
            if (name == "insertFront") {
                a.insertAt(0, 1);
                a.removeLast();
            } else if (name == "removeFront") {
                a.removeAt(0);
                a.insertLast(1);
            } else if (name == "sortBig") {
                a.sortAsc();
            } else if (name == "findInTable") {
                a.find(1);
            } else if (name == "copyArray") {
                b = a;
            } else {
                a.reverse();
            }
        }
    } else if (name == "copyString" || name == "joinString") {
        string a = zeros(16777216), b;
        while (true) {
            b = name == "copyString" ? a : a + "x";
        }
    } else if (name == "plainFind") {
        zeros(4194304).findFirst(zeros(2097152) + "b");
    } else if (name == "plainFindLast") {
        zeros(4194304).findLast(zeros(2097152) + "b");
    } else if (name == "findOf") {
        zeros(4194304).findFirstOf(long("c", 2097152));
    } else if (name == "findNotOf") {
        zeros(4194304).findFirstNotOf(long("c", 2097152) + zeros(1));
    } else if (name == "findLastOf") {
        zeros(4194304).findLastOf(long("c", 2097152));
    } else if (name == "findLastNotOf") {
        zeros(4194304).findLastNotOf(long("c", 2097152) + zeros(1));
    } else if (name == "splitEmpty") {
        string s = "abc";
        s.split("");
    } else if (name == "splitLong") {
        zeros(4194304).split(zeros(2097152) + "b");
    } else if (name == "splitMany") {
        long(",", 1048576).split(",");
    } else if (name == "sort") {
        array<int> list = {3, 2, 1};
        list.sort(function(a, b) { forever(); return a < b; });
    } else {
        return -1;
    }
    return 0;
}

string long(const string &in c, uint n) {
    string s = c;
    while (s.length() < n) {
        s += s;
    }
    return s;
}

int fine() {
    return 7;
}

int search(int how, const string &in s, const string &in word, int from) {
    switch (how) {
    case 0: return s.findFirst(word, from);
    case 1: return s.findLast(word, from);
    case 2: return s.findFirstOf(word, from);
    case 3: return s.findFirstNotOf(word, from);
    case 4: return s.findLastOf(word, from);
    case 5: return s.findLastNotOf(word, from);
    }
    return int(s.split(word).length());
}

int prepare() {
    return 1;
}
