# Measure managed harness process reuse

Configure a .NET-enabled Release build and run the opt-in benchmark target.
Use the same build and machine for all measurements.

```sh
git submodule update --init submodules/vmf-dotnet-instrumenter
cmake -S . -B build -DVMF_ENABLE_DOTNET=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --target vmf_managed_harness_benchmark
```

On Windows, run the commands from a Visual Studio developer shell. The
Windows GitHub Actions workflow also runs the benchmark and includes the
measurements in its log.

Each measurement uses the instrumented repository fixture, a single executor,
the default 3-second fixture timeout, and 64 successful testcases alternating
`42 00` and `51 00` in hexadecimal. It measures the complete executor call,
including process startup when applicable, input staging, and coverage
collection. Fixture setup and process cleanup after the last testcase are
outside the timed interval. Each configuration starts with a new executor.

The benchmark prints six lines in this CSV format:

```text
managed_harness_benchmark,input_mode,process_mode,testcases,total_us,first_testcase_us
```

The process modes are `fresh`, `reuse` (reused process with file coverage), and
`shared` (reused process with shared-memory coverage). Compare `reuse` and
`shared` within each input mode on the same machine. Repeat the runs to observe
variation. Report first-testcase latency separately and calculate steady-state
testcases per second as `(testcases - 1) * 1000000 / (total_us - first_testcase_us)`.
Each first-testcase measurement starts a new process, and the host's file cache
can carry over between runs.

## Shared coverage measurements

### Linux fixture

Fifteen Release repetitions alternated the order of the file and shared
coverage transports for each input mode. The process was pinned to CPUs 28,
30, 32, and 34 on Ubuntu 24.04.2 LTS with an Intel Xeon E5-2697 v4. The
build used GCC 13.3.0, Unix Makefiles, .NET SDK 10.0.115, and instrumenter
and coverage runtime revision `7e16036`.

Both testcase input modes also passed an A–B–A check on all 65,536 raw
coverage bytes produced by the fixture. The executor tests compared
classified bytes, coverage counts, novelty, and retained coverage separately.

| Testcase input | Coverage | Median first testcase (ms) | Median steady-state testcases/s | Range (testcases/s) |
| --- | --- | ---: | ---: | ---: |
| stdin | File | 101.8 | 1350 | 1304–1387 |
| stdin | Shared memory | 110.6 | 1544 | 1494–1591 |
| File path | File | 108.1 | 989 | 928–1007 |
| File path | Shared memory | 116.6 | 982 | 932–1004 |

For stdin, shared memory improved steady-state throughput in all 15 pairs.
The median paired improvement was 14.5%, and the throughput ranges were
disjoint. File-path input showed a median paired change of −0.4%, within
run-to-run variation.

### Windows fixture

Five Release repetitions ran on the same GitHub-hosted `windows-2022` x64
runner (image `20261129.381.1`, MSVC `19.44.35230.0`). The runner's default
SDK was .NET 11.0.100 and the fixture targeted .NET 10. Each repetition ran
the benchmark cases in the same order.
[Windows CI run](https://github.com/dkoch144/VaderModularFuzzer/actions/runs/47179898848)

| Testcase input | Coverage | Median first testcase (ms) | Median steady-state testcases/s | Range (testcases/s) |
| --- | --- | ---: | ---: | ---: |
| stdin | File | 77.3 | 1270 | 1241–1288 |
| stdin | Shared memory | 79.0 | 7714 | 7449–7837 |
| File path | File | 80.0 | 531 | 495–537 |
| File path | Shared memory | 80.0 | 783 | 687–793 |

The throughput ranges were disjoint for both input modes. The median paired
improvement was 508% for stdin and 46% for file-path input.

### Instrumented StbImageSharp

The downstream stdin harness was built in Release from StbImageSharp revision
[`78cce71`](https://github.com/dkoch144/StbImageSharp/tree/78cce719949ec44b6d598ea9b1776218adea9789).
The staged `StbImageSharp.dll` was instrumented with VMF's managed instrumenter.
The local harness build accepted an optional `--vmf-shared-coverage` after
`--vmf-reuse-stdin` and passed that selection to
`ReusableStdinHarness.Run(..., sharedCoverage: ...)`. The original file
transport command line also worked with this build.

The downstream measurement drove the harness protocol directly on the Linux
fixture host. Each process received a fixed sequence starting with empty input,
then the existing fixtures listed below. Each input completed successfully and
produced a nonzero 65,536-byte managed coverage map. The tester compared the
maps byte-for-byte for each position in the sequence. Timing includes framing,
decoding, reset, acknowledgement, and coverage readback. The first-testcase
measurement also includes process launch and readiness.

| Target | Valid fixtures after empty input |
| --- | --- |
| `info`, `byte` | `IDockable.png`, `DockPanes.jpg`, `sample_1280×853.hdr`, `somersault.gif` |
| `float` | `IDockable.png`, `DockPanes.jpg`, `sample_1280×853.hdr` |
| `gif` | `somersault.gif` |

All maps matched between transports across five repetitions per target. The
repetitions alternated transport order. Throughput excludes the first testcase.

| Target | Cases per run | File first (ms) | Shared first (ms) | File cases/s, median [range] | Shared cases/s, median [range] |
| --- | ---: | ---: | ---: | ---: | ---: |
| `info` | 60 | 137.5 | 146.7 | 223.10 [218.68–225.13] | 230.72 [228.84–244.67] |
| `byte` | 10 | 110.5 | 118.5 | 1.97 [1.89–2.32] | 1.89 [1.71–2.36] |
| `float` | 8 | 49.6 | 51.6 | 2.50 [1.79–2.56] | 2.74 [2.69–2.75] |
| `gif` | 4 | 104.2 | 52.0 | 0.36 [0.35–0.41] | 0.38 [0.35–0.39] |

## Process reuse baseline

One Release run per platform from VMF revision `35d82f4` and instrumenter
revision `a9f8e9f`. Each row covers the same 64-testcase sequence.

| Platform | Input | Process | Total (ms) | First testcase (ms) |
| --- | --- | --- | ---: | ---: |
| Linux | stdin | Fresh | 5138.976 | 87.037 |
| Linux | stdin | Reuse | 105.976 | 66.966 |
| Linux | File path | Fresh | 4580.512 | 58.504 |
| Linux | File path | Reuse | 182.113 | 108.975 |
| Windows | stdin | Fresh | 4480.841 | 73.227 |
| Windows | stdin | Reuse | 105.524 | 67.395 |
| Windows | File path | Fresh | 4362.413 | 66.421 |
| Windows | File path | Reuse | 321.303 | 68.102 |

The Linux run used Ubuntu 24.04.2 LTS on x86-64, an Intel Xeon E5-2697 v4,
GCC 13.3.0, the Unix Makefiles generator, and .NET SDK 10.0.115.

The Windows run used the GitHub-hosted `windows-2022` x64 runner, image
`20261123.376.1`, with Visual Studio 2022 and .NET SDK 10.0.404.
[Windows CI run](https://github.com/dkoch144/VaderModularFuzzer/actions/runs/46449354147)

## Managed Haystack shared-memory trial

On Linux, build `VmfTest` and run the following from the build directory.

```sh
./build_artifacts/VmfTest --gtest_also_run_disabled_tests \
  --gtest_filter=ManagedStdinExecutorTest.DISABLED_HaystackSharedMemoryThroughput
```

Each invocation measures four batches in stdin, shared memory, shared memory,
stdin order. Each batch runs 1,000 identical 64 KiB Haystack testcases through
the executor after one warmup testcase. The timed interval includes coverage
collection and excludes harness startup and testcase preparation.

Across three local Release runs, reused stdin averaged 1,133 testcases/s and
shared memory averaged 1,221 testcases/s, a 7.8% increase on this workload.
These rates divide the total testcase count by total elapsed time per mode.
