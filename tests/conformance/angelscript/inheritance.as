int main() {
    DerivedCounter@ d = DerivedCounter();
    d.add(4);
    return d.doubleValue();
}
