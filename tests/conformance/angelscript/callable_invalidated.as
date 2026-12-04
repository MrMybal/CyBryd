void arm(Counter@ c) {
    c.store(function(x) { return x * 2; });
}
