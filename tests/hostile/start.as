// tests/HostileTests.cpp: code that runs when the script is loaded, before the test lets it succeed or fail.
Counter@ counter;
int started = start();

int start() {
    Gate::keep(function(x) { return x + 100; });
    @counter = Counter();
    counter.changed.connect(function(value) { Gate::act(3); });
    Gate::act(7);
    return 1;
}

void bump() {
    counter.add(1);
}

int leave() {
    return 6;
}
