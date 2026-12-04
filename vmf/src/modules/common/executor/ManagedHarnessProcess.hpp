// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "RuntimeException.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace vmf
{
enum class ManagedHarnessResult
{
    Success,
    Failed,
    TimedOut,
    ResetFailed
};

ManagedHarnessResult runManagedHarness(const std::vector<std::string>& arguments, const std::filesystem::path& stdinPath,
                       std::chrono::milliseconds timeout);

class ManagedHarnessSession
{
public:
    ManagedHarnessSession(const std::vector<std::string>& arguments, std::chrono::milliseconds timeout,
                          bool sharedCoverage);
    ~ManagedHarnessSession();
    ManagedHarnessSession(const ManagedHarnessSession&) = delete;
    ManagedHarnessSession& operator=(const ManagedHarnessSession&) = delete;

    bool isRunning() const;
    // On Linux, a null input sends only the length header for shared-memory delivery.
    ManagedHarnessResult run(const char* input, std::uint32_t size, std::chrono::milliseconds timeout);

private:
    static void requireReadiness(ManagedHarnessResult result, char response, bool sharedCoverage)
    {
        constexpr char fileReady = 'R';
        constexpr char sharedReady = 'M';
        if (result == ManagedHarnessResult::Success)
        {
            if (response == (sharedCoverage ? sharedReady : fileReady))
                return;
            if (sharedCoverage && response == fileReady)
                throw RuntimeException(
                    "Managed harness startup signaled file coverage readiness instead of shared-memory coverage readiness. "
                    "Use coverageTransport: file or update the harness to support --vmf-shared-coverage",
                    RuntimeException::CONFIGURATION_ERROR);
        }

        throw RuntimeException(
            sharedCoverage ?
                "Managed harness startup did not signal shared-memory coverage readiness. "
                "Check the mapping and harness support for --vmf-shared-coverage" :
                "Managed harness startup failed or timed out before signaling readiness",
            RuntimeException::CONFIGURATION_ERROR);
    }

    void stop() noexcept;
#ifdef _WIN32
    struct Process;
    std::unique_ptr<Process> process;
#else
    int channel = -1;
    int child = -1;
#endif
};
}
