// SPDX-License-Identifier: GPL-2.0-only
#include "ManagedStdinExecutor.hpp"
#include "ManagedHarnessProcess.hpp"
#include "Logging.hpp"
#include "ModuleFactory.hpp"
#include "VmfUtil.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <random>
#include <utility>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

using namespace vmf;
REGISTER_MODULE(ManagedStdinExecutor);

namespace
{
using Clock = std::chrono::steady_clock;

class ScratchDirectory
{
public:
    ScratchDirectory()
    {
        const auto root = std::filesystem::temp_directory_path();
#ifdef _WIN32
        std::random_device random;
        for (int attempt = 0; attempt < 16; ++attempt)
        {
            auto candidate = root / ("vmf-managed-" + std::to_string(random()) + "-" + std::to_string(random()));
            if (std::filesystem::create_directory(candidate))
            {
                directory = std::move(candidate);
                return;
            }
        }
#else
        auto pattern = (root / "vmf-managed-XXXXXX").string();
        if (mkdtemp(pattern.data()))
        {
            directory = std::move(pattern);
            return;
        }
#endif
        throw RuntimeException("Cannot create managed harness scratch directory", RuntimeException::UNEXPECTED_ERROR);
    }

    ~ScratchDirectory()
    {
        std::error_code ignored;
        std::filesystem::remove_all(directory, ignored);
    }

    std::filesystem::path path(const char* name) const { return directory / name; }

private:
    std::filesystem::path directory;
};

class SharedCoverageMap
{
public:
    explicit SharedCoverageMap(std::size_t bytes) : size(bytes)
    {
        const auto filePath = path();
#ifdef _WIN32
        const auto file = CreateFileW(filePath.c_str(), GENERIC_READ | GENERIC_WRITE,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE)
        {
            const auto mapping = CreateFileMappingW(file, nullptr, PAGE_READWRITE, 0, static_cast<DWORD>(size), nullptr);
            if (mapping)
            {
                data = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, size);
                CloseHandle(mapping);
            }
            CloseHandle(file);
        }
#else
        const int file = open(filePath.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (file >= 0)
        {
            if (ftruncate(file, size) == 0)
            {
                auto* view = mmap(nullptr, size, PROT_READ, MAP_SHARED, file, 0);
                if (view != MAP_FAILED)
                    data = view;
            }
            close(file);
        }
#endif
        if (!data)
            throw RuntimeException("Cannot create managed harness shared coverage mapping in the temporary directory",
                                   RuntimeException::CONFIGURATION_ERROR);
    }

    ~SharedCoverageMap()
    {
#ifdef _WIN32
        UnmapViewOfFile(data);
#else
        munmap(data, size);
#endif
    }

    SharedCoverageMap(const SharedCoverageMap&) = delete;
    SharedCoverageMap& operator=(const SharedCoverageMap&) = delete;

    std::filesystem::path path() const { return scratch.path("coverage-map"); }

    void copyTo(uint8_t* destination) const { std::memcpy(destination, data, size); }

private:
    ScratchDirectory scratch;
    std::size_t size;
    void* data = nullptr;
};

constexpr std::size_t sharedInputCapacity = 1024 * 1024;

#ifdef __linux__
class SharedInput
{
public:
    SharedInput()
    {
        const int fd = mkostemp(path, O_CLOEXEC);
        if (fd < 0)
            throw RuntimeException("Cannot create managed testcase mapping in /dev/shm",
                                   RuntimeException::CONFIGURATION_ERROR);

        if (posix_fallocate(fd, 0, sharedInputCapacity) == 0)
            bytes = mmap(nullptr, sharedInputCapacity, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
        if (bytes == MAP_FAILED)
        {
            unlink(path);
            throw RuntimeException("Cannot map managed testcase shared memory",
                                   RuntimeException::CONFIGURATION_ERROR);
        }
    }

    ~SharedInput()
    {
        unlinkPath();
        munmap(bytes, sharedInputCapacity);
    }

    SharedInput(const SharedInput&) = delete;
    SharedInput& operator=(const SharedInput&) = delete;

    const char* filename() const { return path; }

    void unlinkPath() noexcept
    {
        if (path[0] && unlink(path) == 0)
            path[0] = '\0';
    }

    void publish(const char* input, std::size_t size)
    {
        if (size > 0)
            std::memcpy(bytes, input, size);
    }

private:
    char path[sizeof("/dev/shm/vmf-managed-XXXXXX")] = "/dev/shm/vmf-managed-XXXXXX";
    void* bytes = MAP_FAILED;
};
#endif

void stageInput(const std::filesystem::path& path, const char* data, std::streamsize size)
{
    std::ofstream input(path, std::ios::binary);
    if (size > 0)
        input.write(data, size);
    input.close();
    if (!input)
        throw RuntimeException("Cannot stage managed testcase input", RuntimeException::UNEXPECTED_ERROR);
}
}

struct ManagedStdinExecutor::ReusedHarness
{
    ScratchDirectory scratch;
    std::optional<SharedCoverageMap> sharedCoverage;

#ifdef __linux__
    std::unique_ptr<SharedInput> sharedInput;
#endif
    std::unique_ptr<ManagedHarnessSession> session;
};

ManagedStdinExecutor::ManagedStdinExecutor(std::string name) : ExecutorModule(std::move(name))
{
    cumulative.fill(255);
}

ManagedStdinExecutor::~ManagedStdinExecutor() = default;

Module* ManagedStdinExecutor::build(std::string name)
{
    return new ManagedStdinExecutor(std::move(name));
}

void ManagedStdinExecutor::init(ConfigInterface& config)
{
    arguments = config.getStringVectorParam(getModuleName(), "sutArgv");
    timeout = std::chrono::milliseconds(config.getIntParam(getModuleName(), "timeoutInMs", 5000));
    if (arguments.empty() || arguments.front().empty() || timeout.count() <= 0)
        throw RuntimeException("ManagedStdinExecutor requires sutArgv and a positive timeoutInMs",
                               RuntimeException::CONFIGURATION_ERROR);
    reusedHarness.reset();
    reuseProcess = config.getBoolParam(getModuleName(), "reuseProcess", false);
    const auto coverageTransport = config.getStringParam(getModuleName(), "coverageTransport", "file");
    if (coverageTransport != "file" && coverageTransport != "shared-memory")
        throw RuntimeException("ManagedStdinExecutor coverageTransport must be file or shared-memory",
                               RuntimeException::CONFIGURATION_ERROR);
    useSharedCoverage = coverageTransport == "shared-memory";
    if (useSharedCoverage && !reuseProcess)
        throw RuntimeException("ManagedStdinExecutor shared-memory coverageTransport requires reuseProcess",
                               RuntimeException::CONFIGURATION_ERROR);
    const auto inputMode = config.getStringParam(getModuleName(), "inputMode", "stdin");
    if (inputMode != "stdin" && inputMode != "file" && inputMode != "shmem")
        throw RuntimeException("ManagedStdinExecutor inputMode must be stdin, file, or shmem",
                               RuntimeException::CONFIGURATION_ERROR);
    useFilePath = inputMode == "file";
    useSharedMemory = inputMode == "shmem";
    if (useSharedMemory && useSharedCoverage)
        throw RuntimeException("Managed shared-memory coverage requires stdin or file testcase input",
                               RuntimeException::CONFIGURATION_ERROR);
#ifndef __linux__
    if (useSharedMemory)
        throw RuntimeException("Managed shared-memory input requires Linux",
                               RuntimeException::CONFIGURATION_ERROR);
#endif
    if (useSharedMemory && !reuseProcess)
        throw RuntimeException("Managed shared-memory input requires reuseProcess: true",
                               RuntimeException::CONFIGURATION_ERROR);
}

void ManagedStdinExecutor::registerStorageNeeds(StorageRegistry& registry)
{
    testcaseKey = registry.registerKey("TEST_CASE", StorageRegistry::BUFFER, StorageRegistry::READ_ONLY);
    timingKey = registry.registerKey("EXEC_TIME_US", StorageRegistry::UINT, StorageRegistry::WRITE_ONLY);
    traceKey = registry.registerKey("AFL_TRACE_BITS", StorageRegistry::BUFFER_TEMP, StorageRegistry::WRITE_ONLY);
    coverageCountKey = registry.registerKey("COVERAGE_COUNT", StorageRegistry::UINT, StorageRegistry::WRITE_ONLY);
    novelTag = registry.registerTag("HAS_NEW_COVERAGE", StorageRegistry::WRITE_ONLY);
    successTag = registry.registerTag("RAN_SUCCESSFULLY", StorageRegistry::WRITE_ONLY);
    crashedTag = registry.registerTag("CRASHED", StorageRegistry::WRITE_ONLY);
    hungTag = registry.registerTag("HUNG", StorageRegistry::WRITE_ONLY);
}

void ManagedStdinExecutor::registerMetadataNeeds(StorageRegistry& registry)
{
    totalCoverageKey = registry.registerUIntKey("TOTAL_BYTES_COVERED", StorageRegistry::WRITE_ONLY, 0);
}

void ManagedStdinExecutor::runTestCase(StorageModule& storage, StorageEntry* entry)
{
    std::optional<ScratchDirectory> scratch;
    std::filesystem::path outputPath;
    ManagedHarnessResult result;
    const auto size = std::max(entry->getBufferSize(testcaseKey), 0);
    const char* input = size > 0 ? entry->getBufferPointer(testcaseKey) : nullptr;
    if (useSharedMemory && static_cast<std::size_t>(size) > sharedInputCapacity)
        throw RuntimeException("Managed shared-memory testcase exceeds 1 MiB",
                               RuntimeException::UNEXPECTED_ERROR);
    std::filesystem::path testcasePath;
    if (useFilePath)
    {
        scratch.emplace();
        testcasePath = scratch->path("testcase");
        stageInput(testcasePath, input, size);
    }
    auto start = Clock::now();
    if (reuseProcess)
    {
        if (!reusedHarness)
            reusedHarness = std::make_unique<ReusedHarness>();
        auto& harness = *reusedHarness;
        outputPath = harness.scratch.path("coverage");
        if (!harness.session || !harness.session->isRunning())
        {
            harness.session.reset();
            harness.sharedCoverage.reset();
            if (useSharedCoverage)
                harness.sharedCoverage.emplace(coverageMapSize);
            auto command = arguments;
            command.push_back((useSharedCoverage ? harness.sharedCoverage->path() : outputPath).u8string());
            command.push_back(harness.scratch.path("ready").u8string());
#ifdef __linux__
            std::unique_ptr<SharedInput> mapping;
            if (useSharedMemory)
            {
                harness.sharedInput.reset();
                mapping = std::make_unique<SharedInput>();
                command.push_back("--vmf-reuse-shmem");
                command.push_back(mapping->filename());
            }
            else
#endif
            {
                command.push_back(useFilePath ? "--vmf-reuse-file" : "--vmf-reuse-stdin");
            }
            if (useSharedCoverage)
                command.push_back("--vmf-shared-coverage");
            try
            {
                harness.session = std::make_unique<ManagedHarnessSession>(command, timeout, useSharedCoverage);
            }
            catch (...)
            {
                harness.sharedCoverage.reset();
                throw;
            }
#ifdef __linux__
            if (mapping)
            {
                mapping->unlinkPath();
                harness.sharedInput = std::move(mapping);
            }
#endif
        }
        if (!useSharedCoverage)
            std::filesystem::remove(outputPath);
        try
        {
#ifdef __linux__
            if (useSharedMemory)
            {
                harness.sharedInput->publish(input, static_cast<std::size_t>(size));
                result = harness.session->run(nullptr, static_cast<std::uint32_t>(size), timeout);
            }
            else
#endif
            if (useFilePath)
            {
                const auto path = testcasePath.u8string();
                result = harness.session->run(path.data(), static_cast<std::uint32_t>(path.size()), timeout);
            }
            else
            {
                result = harness.session->run(input, static_cast<std::uint32_t>(size), timeout);
            }
        }
        catch (...)
        {
            // A partial request cannot be retried on the same stream.
            harness.session.reset();
            harness.sharedCoverage.reset();

#ifdef __linux__
            harness.sharedInput.reset();
#endif
            throw;
        }
        if (result != ManagedHarnessResult::Success && useSharedCoverage)
        {
            harness.session.reset();
            harness.sharedCoverage.reset();
        }
    }
    else
    {
        if (!scratch)
            scratch.emplace();
        const auto inputPath = scratch->path("stdin");
        outputPath = scratch->path("coverage");
        const auto readyPath = scratch->path("ready");
        auto command = arguments;
        command.push_back(outputPath.u8string());
        command.push_back(readyPath.u8string());

        if (useFilePath)
        {
            command.push_back("--vmf-file");
            command.push_back(testcasePath.u8string());
            stageInput(inputPath, nullptr, 0);
        }
        else
        {
            stageInput(inputPath, input, size);
        }

        start = Clock::now();
        result = runManagedHarness(command, inputPath, timeout);
        if (!std::filesystem::is_regular_file(readyPath))
        {
            throw RuntimeException(
                result == ManagedHarnessResult::TimedOut ?
                    "Managed harness startup timed out before signaling readiness" :
                    "Managed harness startup failed before signaling readiness; check sutArgv and the harness arguments",
                RuntimeException::CONFIGURATION_ERROR);
        }
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start);
    entry->setValue(timingKey, static_cast<unsigned int>(std::clamp<decltype(elapsed)::rep>(
        elapsed.count(), 1, std::numeric_limits<unsigned int>::max())));
    entry->setValue(coverageCountKey, 0u);
#ifdef __linux__
    if (useSharedMemory && result != ManagedHarnessResult::Success)
        reusedHarness->sharedInput.reset();
#endif
    if (result == ManagedHarnessResult::ResetFailed)
    {
        LOG_ERROR << "Managed harness failed to reset testcase state. VMF will start a replacement harness.";
        return;
    }
    if (result != ManagedHarnessResult::Success)
    {
        entry->addTag(result == ManagedHarnessResult::TimedOut ? hungTag : crashedTag);
        return;
    }

    alignas(uint64_t) std::array<uint8_t, coverageMapSize> trace{};
    if (useSharedCoverage)
    {
        reusedHarness->sharedCoverage->copyTo(trace.data());
    }
    else
    {
        std::ifstream map(outputPath, std::ios::binary);
        if (!map.read(reinterpret_cast<char*>(trace.data()), trace.size()) || map.peek() != EOF)
            throw RuntimeException("Managed harness must write a 65536-byte coverage map",
                                   RuntimeException::CONFIGURATION_ERROR);
    }

    coverage.classifyCounts(trace.data(), coverageMapSize);
    entry->allocateAndCopyBuffer(traceKey, coverageMapSize, reinterpret_cast<char*>(trace.data()));
    entry->setValue(coverageCountKey, coverage.countBytes(trace.data(), coverageMapSize));
    if (coverage.hasNewBits(trace.data(), cumulative.data(), coverageMapSize))
    {
        entry->addTag(novelTag);
        storage.getMetadata().setValue(totalCoverageKey,
            coverage.countNon255Bytes(cumulative.data(), coverageMapSize));
    }
    entry->addTag(successTag);
}
