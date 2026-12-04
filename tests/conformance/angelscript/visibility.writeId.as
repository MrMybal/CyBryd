// Read-only field: no setter, so this does not compile under any profile.
void writeId(Counter@ c) {
    c.id = 1;
}
