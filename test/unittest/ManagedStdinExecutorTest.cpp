// SPDX-License-Identifier: GPL-2.0-only
#include "ExecutorModule.hpp"
#include "AFLFeedback.hpp"
#include "ModuleFactory.hpp"
#include "ModuleTestHelper.hpp"
#include <gtest/gtest.h>
#include <array>
#include <chrono>
#include <cstring>
#include <iostream>
#include <vector>

using namespace vmf;

class ManagedStdinExecutorTest : public testing::Test
{
protected:
    enum class InputMode { Stdin, File };

    void configure(const std::string& assembly = VMF_TEST_MANAGED_HARNESS, bool reuseProcess = false,
                   InputMode inputMode = InputMode::Stdin, bool sharedCoverage = false,
                   const std::string& harnessOption = {})
    {
        auto& factory = ModuleFactory::getInstance();
        executor = ExecutorModule::castTo(factory.buildModule("ManagedStdinExecutor", "ManagedStdinExecutor"));
        feedback = FeedbackModule::castTo(factory.buildModule("AFLFeedback", "AFLFeedback"));
        helper.addModule(executor);
        helper.addModule(feedback);
        std::vector<std::string> arguments{VMF_TEST_DOTNET, assembly};
        if (!harnessOption.empty())
            arguments.push_back(harnessOption);
        helper.getConfig()->setStringVectorParam("ManagedStdinExecutor", "sutArgv", arguments);
        helper.getConfig()->setIntParam("ManagedStdinExecutor", "timeoutInMs", 3000);
        if (reuseProcess)
            helper.getConfig()->setBoolParam("ManagedStdinExecutor", "reuseProcess", true);
        if (sharedCoverage)
            helper.getConfig()->setStringParam("ManagedStdinExecutor", "coverageTransport", "shared-memory");
        if (inputMode == InputMode::File)
            helper.getConfig()->setStringParam("ManagedStdinExecutor", "inputMode", "file");
        auto* registry = helper.getRegistry();
        testcase = registry->registerKey("TEST_CASE", StorageRegistry::BUFFER, StorageRegistry::WRITE_ONLY);
        trace = registry->registerKey("AFL_TRACE_BITS", StorageRegistry::BUFFER_TEMP, StorageRegistry::READ_ONLY);
        coverageCount = registry->registerKey("COVERAGE_COUNT", StorageRegistry::UINT, StorageRegistry::READ_ONLY);
        novel = registry->registerTag("HAS_NEW_COVERAGE", StorageRegistry::READ_ONLY);
        success = registry->registerTag("RAN_SUCCESSFULLY", StorageRegistry::READ_ONLY);
        crashed = registry->registerTag("CRASHED", StorageRegistry::READ_ONLY);
        hung = registry->registerTag("HUNG", StorageRegistry::READ_ONLY);
        helper.initializeModulesAndStorage();
    }

    StorageEntry* addTestcase(char first, char second)
    {
        char bytes[] = {first, second};
        auto* entry = helper.getStorage()->createNewEntry();
        entry->allocateAndCopyBuffer(testcase, sizeof(bytes), bytes);
        return entry;
    }

    void expectReplacementStartupFailure(char input, bool sharedCoverage)
    {
        configure(VMF_TEST_MANAGED_HARNESS, true, InputMode::Stdin, sharedCoverage);
        auto& storage = *helper.getStorage();
        auto* stopped = addTestcase(input, 0);
        auto* next = addTestcase('F', 0);

        executor->runTestCase(storage, stopped);
        EXPECT_TRUE(stopped->hasTag(crashed));
        try
        {
            executor->runTestCase(storage, next);
            FAIL() << "Expected replacement harness startup to fail";
        }
        catch (RuntimeException& error)
        {
            EXPECT_EQ(error.getErrorCode(), RuntimeException::CONFIGURATION_ERROR);
            EXPECT_NE(std::string(error.getReason()).find("startup"), std::string::npos);
        }
        EXPECT_FALSE(next->hasTag(crashed));
        EXPECT_FALSE(next->hasTag(hung));
    }

    ModuleTestHelper helper;
    ExecutorModule* executor{};
    FeedbackModule* feedback{};
    int testcase{};
    int trace{};
    int coverageCount{};
    int novel{};
    int success{};
    int crashed{};
    int hung{};
};

TEST_F(ManagedStdinExecutorTest, RejectsSharedCoverageWithoutProcessReuse)
{
    EXPECT_THROW(configure(VMF_TEST_MANAGED_HARNESS, false, InputMode::Stdin, true), RuntimeException);
}

TEST_F(ManagedStdinExecutorTest, ReportsFileOnlyHarnessAsSharedCoverageSetupError)
{
    configure(VMF_TEST_MANAGED_HARNESS, true, InputMode::Stdin, true, "--fixture-file-only-coverage");
    auto* entry = addTestcase('B', 0);

    try
    {
        executor->runTestCase(*helper.getStorage(), entry);
        FAIL() << "Expected startup to reject file coverage readiness";
    }
    catch (RuntimeException& error)
    {
        EXPECT_EQ(error.getErrorCode(), RuntimeException::CONFIGURATION_ERROR);
        const std::string reason = error.getReason();
        EXPECT_NE(reason.find("signaled file coverage readiness"), std::string::npos);
        EXPECT_NE(reason.find("shared-memory coverage readiness"), std::string::npos);
        EXPECT_NE(reason.find("--vmf-shared-coverage"), std::string::npos);
        EXPECT_NE(reason.find("coverageTransport: file"), std::string::npos);
    }
    EXPECT_FALSE(entry->hasTag(success));
    EXPECT_FALSE(entry->hasTag(crashed));
    EXPECT_FALSE(entry->hasTag(hung));
}

class DISABLED_ManagedHarnessBenchmark : public ManagedStdinExecutorTest
{
protected:
    void measure(InputMode inputMode, bool reuseProcess, bool sharedCoverage = false)
    {
        configure(VMF_TEST_MANAGED_HARNESS, reuseProcess, inputMode, sharedCoverage);
        auto& storage = *helper.getStorage();
        std::array<StorageEntry*, 64> entries{};
        for (std::size_t index = 0; index < entries.size(); ++index)
            entries[index] = addTestcase(index % 2 == 0 ? 'B' : 'Q', 0);

        using Clock = std::chrono::steady_clock;
        const auto start = Clock::now();
        executor->runTestCase(storage, entries.front());
        const auto first = Clock::now();
        for (std::size_t index = 1; index < entries.size(); ++index)
            executor->runTestCase(storage, entries[index]);
        const auto end = Clock::now();

        for (auto* entry : entries)
            ASSERT_TRUE(entry->hasTag(success));

        using Microseconds = std::chrono::microseconds;
        std::cout << "managed_harness_benchmark,"
                  << (inputMode == InputMode::Stdin ? "stdin" : "file") << ','
                  << (sharedCoverage ? "shared" : (reuseProcess ? "reuse" : "fresh")) << ',' << entries.size() << ','
                  << std::chrono::duration_cast<Microseconds>(end - start).count() << ','
                  << std::chrono::duration_cast<Microseconds>(first - start).count() << '\n';
    }
};

TEST_F(DISABLED_ManagedHarnessBenchmark, StdinFresh)
{
    measure(InputMode::Stdin, false);
}

TEST_F(DISABLED_ManagedHarnessBenchmark, StdinReuse)
{
    measure(InputMode::Stdin, true);
}

TEST_F(DISABLED_ManagedHarnessBenchmark, FileFresh)
{
    measure(InputMode::File, false);
}

TEST_F(DISABLED_ManagedHarnessBenchmark, FileReuse)
{
    measure(InputMode::File, true);
}

#ifdef VMF_TEST_MANAGED_HAYSTACK
TEST_F(ManagedStdinExecutorTest, HaystackSharedMemoryMatchesReusedStdin)
{
    configure(VMF_TEST_MANAGED_HAYSTACK, true);
    auto& storage = *helper.getStorage();
    std::string longTestcase(1024 * 1024, 'x');
    longTestcase.replace(0, 6, "xeedle");
    std::array<std::string, 6> sequence{longTestcase, "n", "", "needl", "needle", "needl"};
    std::array<std::vector<char>, sequence.size()> stdinCoverage;

    for (const bool useSharedMemory : {false, true})
    {
        if (useSharedMemory)
        {
            helper.getConfig()->setStringParam("ManagedStdinExecutor", "inputMode", "shmem");
            executor->init(*helper.getConfig());
        }

        for (std::size_t index = 0; index < sequence.size(); ++index)
        {
            auto& input = sequence[index];
            auto* entry = storage.createNewEntry();
            if (!input.empty())
                entry->allocateAndCopyBuffer(testcase, input.size(), input.data());
            executor->runTestCase(storage, entry);

            const bool deliberateFailure = input == "needle";
            EXPECT_EQ(entry->hasTag(crashed), deliberateFailure);
            EXPECT_FALSE(entry->hasTag(hung));
            ASSERT_EQ(entry->hasTag(success), !deliberateFailure);
            if (deliberateFailure)
                continue;

            ASSERT_EQ(entry->getBufferSize(trace), 65536);
            const auto* bits = entry->getBufferPointer(trace);
            if (useSharedMemory)
                EXPECT_EQ(std::memcmp(bits, stdinCoverage[index].data(), stdinCoverage[index].size()), 0)
                    << "Testcase " << index;
            else
                stdinCoverage[index].assign(bits, bits + 65536);
        }
    }

    auto* oversized = storage.createNewEntry();
    std::string input(longTestcase.size() + 1, 'x');
    oversized->allocateAndCopyBuffer(testcase, input.size(), input.data());
    EXPECT_THROW(executor->runTestCase(storage, oversized), RuntimeException);
}

TEST_F(ManagedStdinExecutorTest, DISABLED_HaystackSharedMemoryThroughput)
{
    configure(VMF_TEST_MANAGED_HAYSTACK, true);
    auto& storage = *helper.getStorage();
    using Clock = std::chrono::steady_clock;
    for (const char* mode : {"stdin", "shmem", "shmem", "stdin"})
    {
        helper.getConfig()->setStringParam("ManagedStdinExecutor", "inputMode", mode);
        executor->init(*helper.getConfig());

        std::string input(64 * 1024, 'x');
        auto* warmup = storage.createNewEntry();
        warmup->allocateAndCopyBuffer(testcase, input.size(), input.data());
        executor->runTestCase(storage, warmup);
        ASSERT_TRUE(warmup->hasTag(success));

        std::array<StorageEntry*, 1000> entries{};
        for (auto*& entry : entries)
        {
            entry = storage.createNewEntry();
            entry->allocateAndCopyBuffer(testcase, input.size(), input.data());
        }
        const auto start = Clock::now();
        for (auto* entry : entries)
            executor->runTestCase(storage, entry);
        const auto seconds = std::chrono::duration<double>(Clock::now() - start).count();

        for (auto* entry : entries)
            ASSERT_TRUE(entry->hasTag(success));
        std::cout << "managed_haystack," << mode << ',' << entries.size() << ','
                  << entries.size() / seconds << " testcases/s\n";
        storage.clearNewAndLocalEntries();
    }
}
#endif

TEST_F(DISABLED_ManagedHarnessBenchmark, StdinShared)
{
    measure(InputMode::Stdin, true, true);
}

TEST_F(DISABLED_ManagedHarnessBenchmark, FileShared)
{
    measure(InputMode::File, true, true);
}

class ReusedManagedHarnessTest : public ManagedStdinExecutorTest, public testing::WithParamInterface<bool>
{
};

INSTANTIATE_TEST_SUITE_P(CoverageTransports, ReusedManagedHarnessTest, testing::Bool());

class ManagedCoverageProbe : public ManagedStdinExecutorTest
{
public:
    struct Snapshot
    {
        std::vector<char> bytes;
        unsigned int count;
        bool novel;

        bool operator==(const Snapshot& other) const
        {
            return bytes == other.bytes && count == other.count && novel == other.novel;
        }
    };

    std::vector<Snapshot> collect(InputMode mode, bool shared)
    {
        configure(VMF_TEST_MANAGED_HARNESS, true, mode, shared);
        auto& storage = *helper.getStorage();
        std::vector<Snapshot> snapshots;
        std::vector<StorageEntry*> entries;
        for (char input : {'B', 'Q', 'B'})
        {
            auto* entry = addTestcase(input, 0);
            entries.push_back(entry);
            executor->runTestCase(storage, entry);
            EXPECT_TRUE(entry->hasTag(success));
            EXPECT_EQ(entry->getBufferSize(trace), 65536);
            if (!entry->hasTag(success) || entry->getBufferSize(trace) != 65536)
                return {};
            auto* bytes = entry->getBufferPointer(trace);
            snapshots.push_back({{bytes, bytes + 65536}, entry->getUIntValue(coverageCount), entry->hasTag(novel)});
        }
        EXPECT_NE(snapshots[0].bytes, snapshots[1].bytes);
        EXPECT_EQ(snapshots[0].bytes, snapshots[2].bytes);
        EXPECT_TRUE(snapshots[0].novel);
        EXPECT_TRUE(snapshots[1].novel);
        EXPECT_FALSE(snapshots[2].novel);
        for (std::size_t index = 0; index < entries.size(); ++index)
            EXPECT_EQ(std::memcmp(entries[index]->getBufferPointer(trace), snapshots[index].bytes.data(), 65536), 0);
        return snapshots;
    }

private:
    void TestBody() override {}
};

TEST_F(ManagedStdinExecutorTest, SharedCoverageMatchesFileTransportForBothInputModes)
{
    for (auto mode : {InputMode::Stdin, InputMode::File})
    {
        const auto baseline = ManagedCoverageProbe().collect(mode, false);
        const auto shared = ManagedCoverageProbe().collect(mode, true);
        EXPECT_EQ(baseline, shared);
    }
}

TEST_P(ReusedManagedHarnessTest, ReusedHarnessDeliversEmptyStdinForAnUnallocatedTestcase)
{
    configure(VMF_TEST_MANAGED_HARNESS, true, InputMode::Stdin, GetParam());
    auto& storage = *helper.getStorage();
    auto* entry = storage.createNewEntry();

    executor->runTestCase(storage, entry);

    EXPECT_TRUE(entry->hasTag(success));
}

TEST_P(ReusedManagedHarnessTest, ReusesHarnessAndPublishesRepeatableCoverage)
{
    configure(VMF_TEST_MANAGED_HARNESS, true, InputMode::Stdin, GetParam());
    auto& storage = *helper.getStorage();
    auto* first = addTestcase(0, static_cast<char>(255));
    auto* requiresPriorTestcase = addTestcase('P', 0);
    auto* repeated = addTestcase(0, static_cast<char>(255));

    auto entries = storage.getNewEntries();
    executor->runTestCases(storage, entries);

    ASSERT_TRUE(first->hasTag(success));
    EXPECT_TRUE(requiresPriorTestcase->hasTag(success));
    ASSERT_TRUE(repeated->hasTag(success));
    ASSERT_EQ(first->getBufferSize(trace), 65536);
    ASSERT_EQ(requiresPriorTestcase->getBufferSize(trace), 65536);
    ASSERT_EQ(repeated->getBufferSize(trace), 65536);
    EXPECT_NE(std::memcmp(first->getBufferPointer(trace), requiresPriorTestcase->getBufferPointer(trace), 65536), 0);
    EXPECT_EQ(std::memcmp(first->getBufferPointer(trace), repeated->getBufferPointer(trace), 65536), 0);
}

TEST_P(ReusedManagedHarnessTest, ReusesHarnessAcrossFilePathTestcases)
{
    configure(VMF_TEST_MANAGED_HARNESS, true, InputMode::File, GetParam());
    auto& storage = *helper.getStorage();
    auto* first = addTestcase('L', 0);
    auto* second = addTestcase('P', 0);
    auto* repeated = addTestcase('L', 0);
    auto* failing = addTestcase('E', 0);
    auto* afterFailure = addTestcase('F', 0);
    auto* timedOut = addTestcase('T', 0);
    auto* afterTimeout = addTestcase('F', 0);
    auto entries = storage.getNewEntries();
    executor->runTestCases(storage, entries);

    for (auto* entry : {first, second, repeated, afterFailure, afterTimeout})
    {
        ASSERT_TRUE(entry->hasTag(success));
        ASSERT_EQ(entry->getBufferSize(trace), 65536);
    }
    EXPECT_NE(std::memcmp(first->getBufferPointer(trace), second->getBufferPointer(trace), 65536), 0);
    EXPECT_EQ(std::memcmp(first->getBufferPointer(trace), repeated->getBufferPointer(trace), 65536), 0);
    EXPECT_TRUE(failing->hasTag(crashed));
    EXPECT_FALSE(failing->hasTag(hung));
    EXPECT_TRUE(timedOut->hasTag(hung));
    EXPECT_FALSE(timedOut->hasTag(crashed));
}

TEST_F(ManagedStdinExecutorTest, DeliversFilePathWithFreshProcessByDefault)
{
    configure(VMF_TEST_MANAGED_HARNESS, false, InputMode::File);
    auto& storage = *helper.getStorage();
    auto* entry = addTestcase('L', 0);
    executor->runTestCase(storage, entry);
    EXPECT_TRUE(entry->hasTag(success));
    auto* requiresPriorTestcase = addTestcase('P', 0);
    executor->runTestCase(storage, requiresPriorTestcase);
    EXPECT_TRUE(requiresPriorTestcase->hasTag(crashed));
}

TEST_P(ReusedManagedHarnessTest, DeliversTestcasesLargerThanThePipeBuffer)
{
    configure(VMF_TEST_MANAGED_HARNESS, true, InputMode::Stdin, GetParam());
    auto& storage = *helper.getStorage();
    auto* entry = storage.createNewEntry();
    std::vector<char> bytes(128 * 1024, static_cast<char>(0xff));
    entry->allocateAndCopyBuffer(testcase, static_cast<int>(bytes.size()), bytes.data());

    executor->runTestCase(storage, entry);

    ASSERT_TRUE(entry->hasTag(success));
    EXPECT_EQ(entry->getBufferSize(trace), 65536);
}

TEST_P(ReusedManagedHarnessTest, ReplacesReusedHarnessAfterTestcaseFailures)
{
    configure(VMF_TEST_MANAGED_HARNESS, true, InputMode::Stdin, GetParam());
    auto& storage = *helper.getStorage();
    auto* rejected = addTestcase('R', 0);
    auto* unexpected = addTestcase('E', 0);
    auto* afterException = addTestcase('F', 0);
    auto* timedOut = addTestcase('T', 0);
    auto* afterTimeout = addTestcase('F', 0);
    auto* exited = addTestcase('D', 0);
    auto* afterExit = addTestcase('F', 0);
    auto entries = storage.getNewEntries();

    executor->runTestCases(storage, entries);

    for (auto* entry : {rejected, afterException, afterTimeout, afterExit})
        EXPECT_TRUE(entry->hasTag(success));
    EXPECT_TRUE(unexpected->hasTag(crashed));
    EXPECT_TRUE(exited->hasTag(crashed));
    EXPECT_TRUE(timedOut->hasTag(hung));
    for (auto* entry : {unexpected, timedOut, exited})
    {
        EXPECT_FALSE(entry->hasTag(success));
        EXPECT_FALSE(entry->hasTag(novel));
        EXPECT_LE(entry->getBufferSize(trace), 0);
        EXPECT_EQ(entry->getUIntValue(coverageCount), 0u);
    }
    for (auto* entry : {afterException, afterTimeout, afterExit})
        ASSERT_EQ(entry->getBufferSize(trace), 65536);
    EXPECT_EQ(std::memcmp(afterException->getBufferPointer(trace), afterTimeout->getBufferPointer(trace), 65536), 0);
    EXPECT_EQ(std::memcmp(afterException->getBufferPointer(trace), afterExit->getBufferPointer(trace), 65536), 0);
}

TEST_P(ReusedManagedHarnessTest, ReportsResetFailureAndReplacesHarness)
{
    configure(VMF_TEST_MANAGED_HARNESS, true, InputMode::Stdin, GetParam());
    auto& storage = *helper.getStorage();
    auto* resetFailure = addTestcase('S', 0);
    auto* afterReset = addTestcase('F', 0);
    auto entries = storage.getNewEntries();
    executor->runTestCases(storage, entries);

    EXPECT_FALSE(resetFailure->hasTag(success));
    EXPECT_FALSE(resetFailure->hasTag(crashed));
    EXPECT_FALSE(resetFailure->hasTag(hung));
    EXPECT_FALSE(resetFailure->hasTag(novel));
    EXPECT_LE(resetFailure->getBufferSize(trace), 0);
    EXPECT_EQ(resetFailure->getUIntValue(coverageCount), 0u);
    EXPECT_TRUE(afterReset->hasTag(success));
    EXPECT_EQ(afterReset->getBufferSize(trace), 65536);
}

TEST_P(ReusedManagedHarnessTest, ReportsReplacementStartupFailureAsCampaignError)
{
    expectReplacementStartupFailure('N', GetParam());
}

TEST_P(ReusedManagedHarnessTest, ReportsReplacementReadinessTimeoutAsCampaignError)
{
    expectReplacementStartupFailure('W', GetParam());
}

TEST_F(ManagedStdinExecutorTest, StartsFreshProcessesByDefault)
{
    configure();
    auto& storage = *helper.getStorage();
    auto* first = addTestcase('F', 0);
    auto* second = addTestcase('F', 0);
    auto entries = storage.getNewEntries();

    executor->runTestCases(storage, entries);

    EXPECT_TRUE(first->hasTag(success));
    EXPECT_TRUE(second->hasTag(success));
}

TEST_F(ManagedStdinExecutorTest, PublishesRepeatableCoverageForBinaryStdin)
{
    configure();
    auto& storage = *helper.getStorage();
    auto* first = addTestcase(0, static_cast<char>(255));
    auto* second = addTestcase(0, static_cast<char>(254));
    auto* repeated = addTestcase(0, static_cast<char>(255));
    auto entries = storage.getNewEntries();
    executor->runTestCases(storage, entries);
    for (auto* entry : {first, second, repeated})
    {
        ASSERT_TRUE(entry->hasTag(success));
        ASSERT_EQ(entry->getBufferSize(trace), 65536);
    }
    EXPECT_NE(std::memcmp(first->getBufferPointer(trace), second->getBufferPointer(trace), 65536), 0);
    EXPECT_EQ(std::memcmp(first->getBufferPointer(trace), repeated->getBufferPointer(trace), 65536), 0);
    EXPECT_TRUE(first->hasTag(novel));
    EXPECT_TRUE(second->hasTag(novel));
    EXPECT_FALSE(repeated->hasTag(novel));

    entries->resetIndex();
    feedback->evaluateTestCaseResults(storage, entries);
    auto saved = storage.getSavedEntries();
    std::size_t savedCount = 0;
    while (saved->hasNext())
    {
        auto* entry = saved->getNext();
        EXPECT_TRUE(entry == first || entry == second);
        ++savedCount;
    }
    EXPECT_EQ(savedCount, 2u);
}

TEST_F(ManagedStdinExecutorTest, ClassifiesTestcaseOutcomesAndContinues)
{
    configure();
    auto& storage = *helper.getStorage();
    auto* rejected = addTestcase('R', 0);
    auto* unexpected = addTestcase('E', 0);
    auto* timedOut = addTestcase('T', 0);
    auto* valid = addTestcase(0, static_cast<char>(255));
    auto entries = storage.getNewEntries();

    executor->runTestCases(storage, entries);

    EXPECT_TRUE(rejected->hasTag(success));
    EXPECT_TRUE(unexpected->hasTag(crashed));
    EXPECT_TRUE(timedOut->hasTag(hung));
    EXPECT_TRUE(valid->hasTag(success));
    for (auto* entry : {rejected, valid})
    {
        EXPECT_FALSE(entry->hasTag(crashed));
        EXPECT_FALSE(entry->hasTag(hung));
    }
    EXPECT_FALSE(unexpected->hasTag(hung));
    EXPECT_FALSE(timedOut->hasTag(crashed));
    EXPECT_FALSE(unexpected->hasTag(success));
    EXPECT_FALSE(timedOut->hasTag(success));
    EXPECT_FALSE(unexpected->hasTag(novel));
    EXPECT_FALSE(timedOut->hasTag(novel));
}

TEST_F(ManagedStdinExecutorTest, ReportsMissingHarnessAsSetupError)
{
    configure(std::string(VMF_TEST_MANAGED_HARNESS) + ".missing.dll");
    auto* entry = addTestcase(0, static_cast<char>(255));
    try
    {
        executor->runTestCase(*helper.getStorage(), entry);
        FAIL() << "Expected harness setup to fail";
    }
    catch (RuntimeException& error)
    {
        EXPECT_EQ(error.getErrorCode(), RuntimeException::CONFIGURATION_ERROR);
        EXPECT_NE(std::string(error.getReason()).find("startup"), std::string::npos);
    }
    EXPECT_FALSE(entry->hasTag(crashed));
    EXPECT_FALSE(entry->hasTag(hung));
}
