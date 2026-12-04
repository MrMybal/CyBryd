Counter@ kept;

void keep(Counter@ c) {
    @kept = c;
}

int poke() {
    return kept.value;
}
