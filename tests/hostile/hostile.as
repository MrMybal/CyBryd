// tests/HostileTests.cpp: Gate::act(n) runs what the test decided (unload this script, reload it, ...).
int leave() {
    Gate::act(1);
    Gate::act(2);
    return 5;
}

int leaveAndFail() {
    Gate::act(1);
    Gate::act(9); // refused
    return 5;
}

int cling(Counter@ c) {
    Gate::act(1);
    c.changed.connect(function(value) { Gate::act(3); });
    c.store(function(x) { return x + 1; });
    return c.fire();
}

void listen(Counter@ c) {
    c.changed.connect(function(value) { Gate::act(1); Gate::act(2); });
}

void lend(Counter@ c) {
    c.store(function(x) { Gate::act(1); Gate::act(2); return x + 1; });
}

uint64 tie(Counter@ c) {
    return c.changed.connect(function(value) { Gate::act(3); });
}

int cut(Counter@ c, uint64 id) {
    c.changed.disconnect(id);
    return 1;
}

// Catches an error of C++, then fails for a reason of its own, or for the same.
int swallow(int how) {
    try {
        Gate::act(9);
        return 0;
    } catch {
        if (how == 1) {
            Gate::act(9);
        }
    }
    Counter@ nothing;
    return nothing.value;
}
