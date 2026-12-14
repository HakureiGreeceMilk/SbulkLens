#pragma once
#include "model.h"
#include <atomic>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <deque>
#include <memory>

namespace sr {

// 扫描状态机；Paused/Cancelling 是过渡态，最终会落到 Completed/Cancelled/Failed。
enum class ScanState {
    Idle = 0,
    Scanning = 1,
    Paused = 2,
    Cancelling = 3,
    Completed = 4,
    Cancelled = 5,
    Failed = 6
};

struct TopFile {
    std::wstring name;
    std::wstring path;
    u64 size;
    TopFile() : size(0) {}
};

// 进度快照；各字段来自不同原子计数，不保证严格属于同一时刻。
struct ScanProgress {
    ScanState state;
    u64 files;
    u64 dirs;
    u64 logicalBytes;
    u64 allocatedBytes;
    u64 errors;
    u64 accessErrors;
    u64 skippedReparse;
    u64 excludedDirs;
    u64 aggregatedFiles;
    u64 aggregatedBytes;
    double elapsedSeconds;
    std::wstring currentPath;
    std::vector<TopFile> topFiles;
    ScanProgress()
        : state(ScanState::Idle), files(0), dirs(0), logicalBytes(0), allocatedBytes(0),
          errors(0), accessErrors(0), skippedReparse(0), excludedDirs(0),
          aggregatedFiles(0), aggregatedBytes(0), elapsedSeconds(0) {}
};

struct ScanRequest {
    std::vector<RootSpec> roots;
    ScanOptions options;
    std::wstring virtualName;
    bool forceVirtualRoot;
    std::wstring logDirectory;
    ScanRequest() : virtualName(L"所有本地磁盘"), forceVirtualRoot(false) {}
};

// Start 立即返回，界面轮询 Progress()；状态变为 Completed 后再用 TakeResult() 取结果。
class Scanner {
public:
    Scanner();
    ~Scanner();

    bool Start(const ScanRequest& request, std::wstring* errorOut = NULL);
    void Pause();
    void Resume();
    void Cancel();
    void Wait();
    ScanState State() const;
    bool IsRunning() const;
    ScanProgress Progress() const;
    std::unique_ptr<ScanResult> TakeResult();
    std::wstring FailureMessage() const;

private:
    struct Impl;
    Impl* impl;
    Scanner(const Scanner&);
    Scanner& operator=(const Scanner&);
};

} // namespace sr
