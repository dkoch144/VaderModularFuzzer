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

## Measurements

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
