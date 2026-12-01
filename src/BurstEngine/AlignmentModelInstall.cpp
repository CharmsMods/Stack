#include "AlignmentModelInstall.h"
#include "App/AppPaths.h"
#include "Async/TaskSystem.h"
#include "Raw/Bracketing/LearnedAlignment/PackagePath.h"
#include "ThirdParty/json.hpp"
#include <atomic>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <windows.h>

namespace Stack::BurstEngine::AlignmentModelInstall {
namespace {
namespace fs = std::filesystem;
using OnlineDenoise::DownloadState;
using OnlineDenoise::OnlineModelDownloadStatus;

struct State {
    std::mutex mutex;
    OnlineModelDownloadStatus status{DownloadState::Unchecked, 0, STACK_SEA_DOWNLOAD_BYTES, {}};
    std::atomic<bool> canceled{false};
};
State& Shared() { static State state; return state; }

void Set(DownloadState state, std::string detail, std::uint64_t downloaded = 0) {
    auto& shared = Shared();
    std::lock_guard lock(shared.mutex);
    shared.status = {state, downloaded, STACK_SEA_DOWNLOAD_BYTES, std::move(detail)};
}

struct TemporaryDirectory {
    fs::path path;
    TemporaryDirectory() {
        for (unsigned i = 0; i < 100; ++i) {
            auto name = L"StackBurstModel-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(i);
            auto candidate = fs::temp_directory_path() / name;
            if (fs::create_directory(candidate)) {
                path = std::move(candidate);
                return;
            }
        }
        throw std::runtime_error("Could not open a model progress folder.");
    }
    ~TemporaryDirectory() {
        std::error_code ec;
        for (const auto* name : {L"cancel", L"status.json", L"status.new"}) fs::remove(path / name, ec);
        fs::remove(path, ec);
    }
};

struct Handle {
    HANDLE value = nullptr;
    ~Handle() { if (value) CloseHandle(value); }
};

void ReadStatus(const fs::path& file, bool finished) {
    std::ifstream input(file, std::ios::binary);
    if (!input) return;
    auto data = nlohmann::json::parse(input, nullptr, false);
    if (!data.is_object()) return;
    const auto state = data.value("state", std::string{});
    const auto detail = data.value("detail", std::string{});
    const auto bytes = data.value("downloaded", std::uint64_t{0});
    if (state == "downloading") Set(DownloadState::Downloading, detail, bytes);
    else if (state == "verifying") Set(DownloadState::Verifying, detail, bytes);
    else if (!finished) return;
    else if (state == "failed") Set(DownloadState::Failed, detail, bytes);
    else if (state == "missing") Set(DownloadState::Missing, detail);
    else if (state == "installed") Set(DownloadState::Installed, detail, bytes);
    else if (state == "canceled") Set(DownloadState::Canceled, detail);
}

void Run(bool install) {
    const auto root = Raw::Bracketing::LearnedAlignment::UserModelDirectory();
    if (root.empty()) throw std::runtime_error("The per-user Burst model folder is unavailable.");
    if (!install && !fs::is_regular_file(root / "runtime.json")) {
        Set(DownloadState::Missing, "Ready to download.");
        return;
    }
    const auto tools = AppPaths::GetToolsDirectory() / "AlignmentInstaller";
    const auto python = tools / "python" / "python.exe";
    if (!fs::is_regular_file(python))
        throw std::runtime_error("The SEA-RAFT installer requires the Windows x64 Burst package.");
    TemporaryDirectory temporary;
    const auto quote = [](const fs::path& path) { return L"\"" + path.wstring() + L"\""; };
    std::wstring args = quote(python) + L" -I -B " + quote(tools / "user_install.py") +
        (install ? L" download " : L" check ") + quote(root) + L" " + quote(temporary.path);
    Handle job{CreateJobObjectW(nullptr, nullptr)};
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job.value || !SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        throw std::runtime_error("Could not initialize the alignment installer.");
    STARTUPINFOW startup{sizeof(STARTUPINFOW)};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(python.c_str(), args.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED,
                        nullptr, tools.c_str(), &startup, &process))
        throw std::runtime_error("Could not open the alignment model installer.");
    Handle child{process.hProcess}, thread{process.hThread};
    if (!AssignProcessToJobObject(job.value, child.value) || ResumeThread(thread.value) == DWORD(-1)) {
        TerminateProcess(child.value, 1);
        throw std::runtime_error("Could not start a managed alignment installation.");
    }
    const auto status = temporary.path / "status.json";
    bool signaled = false;
    for (;;) {
        const auto wait = WaitForSingleObject(child.value, 250);
        if (wait == WAIT_OBJECT_0) break;
        if (wait != WAIT_TIMEOUT) throw std::runtime_error("Could not wait for the model installer.");
        if (!signaled && Shared().canceled.load()) {
            std::ofstream(temporary.path / "cancel").put('\n');
            signaled = true;
        }
        ReadStatus(status, false);
    }
    ReadStatus(status, true);
    const auto final = GetStatus().state;
    if (final != DownloadState::Installed && final != DownloadState::Missing &&
        final != DownloadState::Failed && final != DownloadState::Canceled)
        throw std::runtime_error("The alignment installer exited before publishing its result.");
}

bool Start(bool install, bool force) {
    auto& shared = Shared();
    {
        std::lock_guard lock(shared.mutex);
        auto state = shared.status.state;
        if (state == DownloadState::Checking || state == DownloadState::Downloading || state == DownloadState::Verifying ||
            (install && state == DownloadState::Installed) ||
            (!install && !force && state != DownloadState::Unchecked)) return false;
        shared.canceled = false;
        shared.status = {install ? DownloadState::Downloading : DownloadState::Checking, 0, STACK_SEA_DOWNLOAD_BYTES, {}};
    }
    const bool queued = Async::TaskSystem::Get().Submit("SEA-RAFT model files", [install] {
        try { Run(install); }
        catch (const std::exception& e) { Set(DownloadState::Failed, e.what()); }
    });
    if (!queued) Set(DownloadState::Failed, "The model worker is unavailable.");
    return queued;
}
}

OnlineModelDownloadStatus GetStatus() {
    auto& shared = Shared();
    std::lock_guard lock(shared.mutex);
    return shared.status;
}
void Inspect(bool force) { Start(false, force); }
bool Download() { return Start(true, false); }
void Cancel() { Shared().canceled = true; }
}
