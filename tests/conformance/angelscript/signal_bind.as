int seen = -1;

void bind(Counter@ c) {
    c.changed.connect(function(value) { seen = value; });
}

int last() {
    return seen;
}
