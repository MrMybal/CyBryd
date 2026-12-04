// Conformance: context_limits. Spins forever (skipped: the C# runtime has no instruction quotas).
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
