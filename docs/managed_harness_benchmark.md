# Measure managed harness process reuse

Configure a .NET-enabled Release build and run the opt-in benchmark target.
Use the same build and machine for all four measurements.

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

The benchmark prints four lines in this CSV format:

```text
managed_harness_benchmark,input_mode,process_mode,testcases,total_us,first_testcase_us
```

Compare fresh and reuse measurements within the same platform and input mode.
Fresh runs precede reuse runs. Each first-testcase measurement starts a new
process, and the host's file cache can carry over between runs. Treat small
latency differences as inconclusive with this run order.
