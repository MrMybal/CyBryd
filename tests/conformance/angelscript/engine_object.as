int main(Counter@ c) {
    c.value = c.value + 1;
    c.add(10);
    return c.id;
}
