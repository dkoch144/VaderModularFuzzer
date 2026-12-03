using Vmf.ManagedCoverage;

bool fileOnlyCoverage = args.Length > 0 && args[0] == "--fixture-file-only-coverage";
if (fileOnlyCoverage)
    args = args[1..];

bool sharedCoverage = args.Length == 4 && args[3] == ReusableStdinHarness.SharedCoverageArgument;
bool reuseRequested = args.Length == 3 || sharedCoverage;
bool reuseFile = reuseRequested && args[2] == "--vmf-reuse-file";
if (reuseFile || (reuseRequested && args[2] == ReusableStdinHarness.Argument))
{
    if (File.Exists(args[1]))
    {
        if (File.ReadAllText(args[1]) == "wait")
            Thread.Sleep(Timeout.Infinite);
        return 1;
    }
    int executions = 0;
    bool failReset = false;
    string testcasePath = "";
    try
    {
        return ReusableStdinHarness.Run(args[0], stream =>
        {
            if (reuseFile)
            {
                using var pathReader = new StreamReader(stream);
                testcasePath = pathReader.ReadToEnd();
            }
            byte[] data = reuseFile ? File.ReadAllBytes(testcasePath) : ReadTestcase(stream);
            executions++;
            if (data.AsSpan().SequenceEqual(new byte[] { (byte)'P', 0 }) && executions != 2)
                throw new InvalidOperationException("Expected an already running harness");
            if (data.AsSpan().SequenceEqual(new byte[] { (byte)'F', 0 }) && executions != 1)
                throw new InvalidOperationException("Expected a replacement harness");
            if (data.Length == 2 && data[1] == 0 && (data[0] == (byte)'N' || data[0] == (byte)'W'))
            {
                File.WriteAllText(args[1], data[0] == (byte)'W' ? "wait" : "exit");
                Environment.Exit(2);
            }
            failReset = data.AsSpan().SequenceEqual(new byte[] { (byte)'S', 0 });
            RunTestCase(data, reuseFile);
        }, () =>
        {
            if (reuseFile && !File.Exists(testcasePath))
                throw new InvalidOperationException("Testcase file disappeared before reset");
            if (failReset)
                throw new InvalidOperationException("Testcase reset failed");
        }, sharedCoverage && !fileOnlyCoverage);
    }
    catch (Exception error)
    {
        Console.Error.WriteLine(error);
        return 1;
    }
}

try
{
    bool useFilePath = args.Length == 4 && args[2] == "--vmf-file";
    using var stdin = Console.OpenStandardInput();
    if (useFilePath && stdin.ReadByte() != -1)
        throw new InvalidOperationException("File-path delivery must leave stdin empty");
    File.WriteAllBytes(args[1], []);
    byte[] bytes = useFilePath ? File.ReadAllBytes(args[3]) : ReadTestcase(stdin);
    if (bytes.AsSpan().SequenceEqual(new byte[] { (byte)'P', 0 }))
        return 1;
    RunTestCase(bytes, useFilePath);
}
catch (Exception error)
{
    Console.Error.WriteLine(error);
    return 1;
}
EdgeCoverage.WriteTo(args[0]);
return 0;

static byte[] ReadTestcase(Stream stream)
{
    using var bytes = new MemoryStream();
    stream.CopyTo(bytes);
    return bytes.ToArray();
}

static void RunTestCase(ReadOnlySpan<byte> input, bool fromFile)
{
    try
    {
        TestCase(input, fromFile);
    }
    catch (FormatException)
    {
        // This fixture treats malformed input as an expected rejection.
    }
}

static void TestCase(ReadOnlySpan<byte> input, bool fromFile)
{
    // The benchmark alternates two valid inputs without console output.
    if (input.SequenceEqual(new byte[] { (byte)'B', 0 }))
        return;
    if (input.SequenceEqual(new byte[] { (byte)'Q', 0 }))
        return;
    if (input.SequenceEqual(new byte[] { (byte)'L', 0 }))
    {
        if (!fromFile)
            throw new InvalidOperationException("Expected a testcase file");
        return;
    }
    if (input.SequenceEqual(new byte[] { (byte)'R', 0 }))
        throw new FormatException("Expected input rejection");
    if (input.SequenceEqual(new byte[] { (byte)'E', 0 }))
        throw new InvalidOperationException("Unexpected testcase exception");
    if (input.SequenceEqual(new byte[] { (byte)'T', 0 }))
        Thread.Sleep(Timeout.Infinite);
    if (input.SequenceEqual(new byte[] { (byte)'D', 0 }))
        Environment.Exit(2);
    if (input.SequenceEqual(new byte[] { 0, 255 }))
        Console.WriteLine("first");
    else
        Console.WriteLine("second");
}
