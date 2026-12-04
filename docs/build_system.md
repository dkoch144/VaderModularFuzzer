# VMF Build System Documentation

## Overview

## Debug build

On linux, in order to build the project in debug mode, execute the following from the project root directory.

```bash
$ cd build
$ cmake -DCMAKE_BUILD_TYPE=Debug ..
$ make install -j8
```

On windows, a different build type can be provided at the command line (or the debug target type can be selected from the drop-down box at the top of the Visual Studio GUI). 

```powershell
cd build
cmake --build . --target INSTALL --config Debug
```

## Alternate Compiler Support
VMF has been tested on linux to build with either g++ or clang++.  To specify the preferred compiler use the CMAKE_CXX_COMPILER compiler flag.

```bash
$ cmake -DCMAKE_CXX_COMPILER=g++ ..
```

```bash
$ cmake -DCMAKE_CXX_COMPILER=clang++ ..
```

On Windows, VMF has only been tested with the MSVC compilers.

## Generate Doxygen Documentation
 To generate class level Doxygen documentation, run the following commands.  (Doxygen must be installed first.)
 ```bash
 cd docs/doxygen
 doxygen Doxyfile.in
 ```
 Open [docs/doxygen/html/index.html] to browse the resulting html documentation.

 To rebuild the PDF version of the documentation, run the following additional commands:
  ```bash
 cd docs/doxygen/latex
 make
 ```

 Open [docs/doxygen/latex/refman.pdf](./docs/doxygen/latex/refman.pdf) to view the resulting PDF documentation.


## Adding New External Projects

Third party source libraries should be added to vmf/dependencies. There are three steps:

1. Modify or create a CMakeLists.txt file for the project. You may need to disable
   the project's install commands to avoid putting unwanted artifacts in our install.

2. Add the license information to vmf/dependencies/licences

3. Put the add_subdirectory() command in vmf/dependecies/CMakeLists.txt. In general,
   build the library as static where possible so it can be linked into a monolithic 
   VMFFramework.so/VMFFramework.dll.
## Optional .NET assembly instrumenter

Initialize the pinned instrumenter with `git submodule update --init submodules/vmf-dotnet-instrumenter`.
Install the .NET 10 SDK and configure VMF with `-DVMF_ENABLE_DOTNET=ON`. Build
the `vmf_dotnet_instrumenter` target to place the tool and coverage runtime
under `build_artifacts/dotnet` in the build directory. Run
`ctest -R ManagedCoverageInstrumenter --output-on-failure` from that build
directory to verify the tool on the managed fixture.

On Linux and Windows, the same option enables `ManagedStdinExecutor`. Set its `sutArgv`
to the .NET host and the staged harness DLL, for example
`[dotnet, /path/to/staged/Harness.dll]`. The executor starts one process per
testcase and delivers raw bytes on stdin. VMF appends two arguments to
`sutArgv`, first the coverage output path and then a readiness marker path.
After setup and immediately before invoking the synchronous testcase callback,
the harness creates an empty file at the readiness path. The harness handles
expected input rejections and writes its bitmap with `EdgeCoverage.WriteTo`
before exiting successfully. For other callback exceptions, report the
exception and return a nonzero exit code from the harness. This lets VMF
classify the failure without waiting for operating-system crash reporting.
Pair the executor with `AFLFeedback`.

A launch that fails before readiness stops the campaign with a setup error.
After readiness, VMF marks a nonzero exit or abnormal termination as `CRASHED`
and a timeout as `HUNG`. The optional `timeoutInMs` defaults to 5000 and applies
to startup and testcase execution together.

Run `ctest -R "ManagedStdinExecutorTest|ReusedManagedHarnessTest" --output-on-failure` to exercise this
through VMF using the repository-owned, staged .NET 10 fixture.
With the Visual Studio generator, add `-C Release` or the configuration you
built to the CTest commands.

### Reuse a managed harness process on Linux and Windows

Set `reuseProcess: true` on `ManagedStdinExecutor` to opt in. VMF appends
`--vmf-reuse-stdin` after the coverage and readiness paths. When the harness
receives this flag, finish setup and call `ReusableStdinHarness.Run` from
`Vmf.ManagedCoverage` with the coverage path, the synchronous callback, and
a state reset action. It supplies a separate stream ending at EOF for each
testcase and sends readiness and completion messages over the standard
streams. Read testcase bytes from the callback stream and keep raw stdout
available for the protocol. The helper redirects `Console.Out` to stderr.

The callback handles expected input rejection. The reset action restores
state, including stopping any background work that can affect subsequent
testcases. VMF restarts the process after a crash, timeout, or reset failure.
A reset failure is logged as a harness error and VMF discards that testcase's
coverage. The `timeoutInMs` limit applies separately to readiness and to
each testcase, including reset.

### Deliver managed coverage through shared memory

Set `coverageTransport: shared-memory` alongside `reuseProcess: true` on
`ManagedStdinExecutor`. This works with both `inputMode: stdin` and
`inputMode: file`. Existing configurations use `coverageTransport: file`.

VMF appends `--vmf-shared-coverage` after the reuse mode argument and supplies
the session mapping path in the coverage path argument. For harnesses that
accept this flag, call the updated `ReusableStdinHarness.Run` overload with
`sharedCoverage: true`. The helper maps coverage before signaling readiness.
VMF publishes a snapshot only after the testcase callback and reset complete
successfully. A replacement process gets a new mapping. A missing shared
coverage readiness signal is a configuration error.

### Deliver managed testcases through shared memory on Linux

Set `inputMode: shmem` and `reuseProcess: true` on `ManagedStdinExecutor`.
VMF appends `--vmf-reuse-shmem` and the mapping path after the coverage and
readiness paths. Use `ReusableStdinHarness.RunSharedMemory` with the coverage
path, mapping path, synchronous testcase callback, and reset action. The
callback receives a read-only stream that ends at the testcase length. VMF
reports an error for inputs larger than 1 MiB.

Run the managed Haystack example from the build directory:

```sh
./vader -c dotnet/managed-haystack/haystack_shmem.yaml
```

Run `ctest -R HaystackSharedMemoryMatchesReusedStdin --output-on-failure` to
compare coverage and outcomes and verify recovery after the deliberate failure.

### Deliver managed testcases by file path

Set `inputMode: file` on `ManagedStdinExecutor`. VMF stages a separate binary
file for each testcase and keeps it available through callback completion
and reset. The default input mode is `stdin`.

With process reuse enabled, VMF appends `--vmf-reuse-file` after the coverage
and readiness paths. Use `ReusableStdinHarness.Run` with a callback that
reads the supplied stream as a UTF-8 path, opens that file, and calls the
same synchronous testcase handler. The managed test fixture demonstrates
the adapter.

With fresh-process execution, VMF appends `--vmf-file` and the testcase path
after the coverage and readiness paths. Stdin is empty. Signal readiness
before reading the testcase file and running the handler.

The synthetic C# haystack example mutates the supplied seeds and runs
continuously until stopped with Ctrl+C. From the CMake build directory, run:

```bash
./vader -c dotnet/managed-haystack/haystack_stdin.yaml
```

The full build stages the instrumented .NET 10 harness, YAML config, and
inputs. The `hay` and partial `need` inputs exit normally. The `needle`
input triggers a deliberate testcase failure. Use `haystack_stdin_reuse.yaml`
in the same directory to test with process reuse enabled.

### Test managed fuzzing in Docker

Build the image from the repository root:

```bash
git submodule update --init submodules/vmf-dotnet-instrumenter
docker build -f dockerfiles/Dockerfile.dotnet -t vmf-dotnet .
```

The image defaults to Bash. Open an interactive shell with
`docker run --rm -it vmf-dotnet`, or pass CTest explicitly to run the
instrumenter and managed executor checks:

```bash
docker run --rm vmf-dotnet ctest --test-dir build --output-on-failure \
  --no-tests=error -R '^(ManagedCoverageInstrumenter$|ManagedStdinExecutorTest[.]|CoverageTransports/ReusedManagedHarnessTest[.])'
```

To run the synthetic C# haystack from the image:

```bash
docker run --rm -it -w /usr/local/src/vmf/build vmf-dotnet \
  ./vader -c dotnet/managed-haystack/haystack_stdin.yaml
```
