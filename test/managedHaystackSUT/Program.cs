using Vmf.ManagedCoverage;

try
{
    bool sharedCoverage = args.Length == 4 && args[3] == ReusableStdinHarness.SharedCoverageArgument;
    if ((args.Length == 3 || sharedCoverage) && args[2] == ReusableStdinHarness.Argument)
        return ReusableStdinHarness.Run(args[0], RunTestcase, () => { }, sharedCoverage);

    if (args.Length == 4 && args[2] == ReusableStdinHarness.SharedMemoryArgument)
        return ReusableStdinHarness.RunSharedMemory(args[0], args[3], RunTestcase, () => { });

    using var stdin = Console.OpenStandardInput();
    using var input = new MemoryStream();
    stdin.CopyTo(input);
    File.WriteAllBytes(args[1], []);
    CheckForNeedle(input.ToArray());
    EdgeCoverage.WriteTo(args[0]);
    return 0;
}
catch (Exception error)
{
    Console.Error.WriteLine(error.Message);
    return 1;
}

static void RunTestcase(Stream testcase)
{
    using var input = new MemoryStream();
    testcase.CopyTo(input);
    CheckForNeedle(input.ToArray());
}

static void CheckForNeedle(ReadOnlySpan<byte> testcase)
{
    if (testcase.Length < 1 || testcase[0] != (byte)'n')
        return;
    if (testcase.Length < 2 || testcase[1] != (byte)'e')
        return;
    if (testcase.Length < 3 || testcase[2] != (byte)'e')
        return;
    if (testcase.Length < 4 || testcase[3] != (byte)'d')
        return;
    if (testcase.Length < 5 || testcase[4] != (byte)'l')
        return;
    if (testcase.Length < 6 || testcase[5] != (byte)'e')
        return;

    throw new InvalidOperationException("Synthetic failure: found the needle");
}
