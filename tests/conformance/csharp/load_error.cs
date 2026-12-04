// Conformance: load_error. Does not compile: the load fails with an error diagnostic.
public static class Script
{
    public static int main() => this is not C#;
}
