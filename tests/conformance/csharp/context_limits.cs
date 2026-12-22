// Conformance: context_limits. Spins forever.
public static class Script
{
    public static void spin()
    {
        long n = 0;
        while (true)
        {
            n++;
        }
    }
}
