Counter@ owned;

int make() {
    @owned = Counter();
    return 1;
}
