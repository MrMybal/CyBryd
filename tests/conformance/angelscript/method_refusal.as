int take(Counter@ c, int n) {
    return c.take(n);
}

int check(Counter@ c, int n) {
    c.check(n);
    return 1;
}
